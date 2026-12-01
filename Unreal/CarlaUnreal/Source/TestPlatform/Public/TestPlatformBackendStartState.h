// Copyright (c) 2025 Computer Vision Center (CVC) at the Universitat Autonoma de Barcelona (UAB).
// This work is licensed under the terms of the MIT license.
// For a copy, see <https://opensource.org/licenses/MIT>.

#pragma once

/**
 *  The state machine behind the 后端启动门 (``backend gate``), kept free of
 *  engine types on purpose: the panel's refresh loop only needs to ask "is the
 *  gate up, what does it say, did anything change this tick", and a pure
 *  function is something a plain console test can drive
 *  (Tests/TestPlatform/BackendStartState.test.cpp) without an editor.
 *
 *  The gate exists because the config page is a view of the backend's catalog
 *  (maps, routes, vehicles, algorithms all come from it): shown before the
 *  catalog is there it is an empty, lying page. So the gate replaces the whole
 *  config area from the moment the panel appears until ``/health`` answers
 *  *and* the catalog has been read.
 *
 *  Four states, and the difference between the last two is the thing the old
 *  single-flag version got wrong:
 *
 *    waiting, process not up yet   -> "正在启动后端进程…"
 *    waiting, process up           -> "正在加载地图与车辆清单…"
 *    failed, nothing answering     -> "后端进程已退出" when the port is closed, or
 *                                     "后端在，但…没有应答" when it is still listening
 *                                     (a timeout is not an exit; the port decides)
 *    failed, process up            -> "起来了，但配置没拉到"
 *
 *  Waiting and failing are separate facts (``bPending`` / ``bFailed``), and a
 *  failure is re-derived from reachability every tick, because a process that
 *  comes up after the deadline turns the first failure into the second one --
 *  and that change of reason is exactly what tells the user what to do next.
 *
 *  A third fact rides along: ``bProcessGone``. "Waiting for an answer" and "the
 *  process is not there any more" used to be the same screen, so an outage read
 *  as a slow start for as long as the wait lasted. The port says which it is
 *  (``bPortClosed``), and the panel words it, without shortening the deadline.
 */
namespace TestPlatformBackendStart
{
	/** What the gate is waiting for. */
	enum class EPhase
	{
		/** not waiting: either released, or the failure text is showing */
		None,
		/** the launch request is in flight (a terminal window is being opened) */
		Launching,
		/** nothing requested yet / nothing in flight: waiting for an answer */
		Probing,
		/** the process answers, the catalog is being read */
		Catalog,
	};

	/** Why the gate is red. Derived from reachability, never stored. */
	enum class EFailure
	{
		None,
		/**
		 * Nothing answers on /health within the deadline. Deliberately not called
		 * "process not up": a reached deadline says an *answer* is missing, and
		 * the process may be gone or merely silent -- the two readings are told
		 * apart by bPortClosed and the wording, not by this enum.
		 */
		NoAnswer,
		/** /health answers but the catalog never loaded: the configuration is missing */
		CatalogNotLoaded,
	};

	/** Everything the gate needs to know before it can draw itself. */
	struct FGateInput
	{
		/** the gate is allowed to show at all (panel visible, not in a run) */
		bool bInGate = false;
		/** GET /health answers right now */
		bool bReachable = false;
		/** the catalog has been loaded: maps are in, IsBackendReady() */
		bool bReady = false;
		/** a launch request is in flight */
		bool bPending = false;
		/** the failure state is showing */
		bool bFailed = false;
		/** seconds since the gate opened (or since 重试 was pressed) */
		double ElapsedSeconds = 0.0;
		/** how long to wait before calling it a failure */
		double TimeoutSeconds = 45.0;
		/**
		 * Nothing is listening on the backend's port any more (the OS socket
		 * table says so -- see FTestPlatformApi::RefreshBackendPortState).
		 *
		 * A port with no listener cannot be answered by anybody, which is a
		 * different fact from "the answer has not arrived yet": the first is a
		 * dead process, the second is a slow one. The gate names the difference
		 * instead of printing 「等待后端应答」 for both. It does *not* shorten the
		 * deadline: a process that is gone may still be restarted inside it.
		 */
		bool bPortClosed = false;
	};

	/** What the panel should do with the gate this tick. */
	struct FGateTick
	{
		/** the gate occupies the config area right now */
		bool bGateVisible = false;
		EPhase Phase = EPhase::None;
		EFailure Failure = EFailure::None;
		bool bPending = false;
		bool bFailed = false;
		/** raise the failure: show the error text and warn once */
		bool bRaiseFailure = false;
		/** take the failure down: the gate is released */
		bool bClearFailure = false;
		/**
		 * The backend process is gone: nothing listens on its port and nothing
		 * answers. Only meaningful while the gate is up; the panel turns it into
		 * 「后端进程已退出」 (see GateProgress/GateTitle).
		 */
		bool bProcessGone = false;
	};

	/** A short name for logs. */
	inline const char* PhaseName(const EPhase Phase)
	{
		switch (Phase)
		{
		case EPhase::Launching: return "launching";
		case EPhase::Probing: return "probing";
		case EPhase::Catalog: return "catalog";
		case EPhase::None: break;
		}
		return "none";
	}

	/** A short name for logs. */
	inline const char* FailureName(const EFailure Failure)
	{
		switch (Failure)
		{
		case EFailure::NoAnswer: return "no-answer";
		case EFailure::CatalogNotLoaded: return "catalog-not-loaded";
		case EFailure::None: break;
		}
		return "none";
	}

	/** Which failure the current facts add up to. */
	inline EFailure ClassifyFailure(const FGateInput& In)
	{
		return In.bReachable ? EFailure::CatalogNotLoaded : EFailure::NoAnswer;
	}

	/**
	 *  Advance the gate one tick.
	 *
	 *  Order matters: release first (an answer plus a catalog is the truth,
	 *  whatever happened before), then keep a failure up while the reason is
	 *  re-derived, then wait and finally give up on the deadline.
	 */
	inline FGateTick Advance(const FGateInput& In)
	{
		FGateTick Out;

		// 1. Nothing to gate: either the panel may not show it, or the backend is
		//    actually usable. Every flag the gate owns ends here.
		if (!In.bInGate || (In.bReachable && In.bReady))
		{
			Out.bGateVisible = false;
			Out.bPending = false;
			Out.bFailed = false;
			Out.bClearFailure = In.bFailed;
			return Out;
		}

		Out.bGateVisible = true;
		Out.bPending = In.bPending;
		Out.bFailed = In.bFailed;
		Out.bProcessGone = In.bPortClosed && !In.bReachable;

		// 2. A failure that is already showing stays up while the backend is
		//    unusable, but its *reason* is re-derived every tick: a process that
		//    comes up after the deadline has to turn "后端没有就绪" into
		//    "配置没拉到" without anyone pressing a button.
		if (In.bFailed)
		{
			Out.Failure = ClassifyFailure(In);
			return Out;
		}

		// 3. Waiting: name the phase, and give up when the deadline passes. The
		//    deadline always runs -- there is no "waiting without a deadline"
		//    variant, because a page that says "starting the backend" must never
		//    spin forever, and that includes the case where automatic start is
		//    switched off: the red state (with 重试/手动启动/日志位置) is exactly what
		//    tells the operator to start one by hand.
		Out.Phase = In.bReachable
			? EPhase::Catalog
			: (In.bPending ? EPhase::Launching : EPhase::Probing);

		if (In.ElapsedSeconds > In.TimeoutSeconds)
		{
			Out.Phase = EPhase::None;
			Out.bPending = false;
			Out.bFailed = true;
			Out.bRaiseFailure = true;
			Out.Failure = ClassifyFailure(In);
		}
		return Out;
	}
} // namespace TestPlatformBackendStart
