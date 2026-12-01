// Copyright (c) 2025 Computer Vision Center (CVC) at the Universitat Autonoma de Barcelona (UAB).
// This work is licensed under the terms of the MIT license.
// For a copy, see <https://opensource.org/licenses/MIT>.

// Console test for the 后端启动门 state machine in
// Source/TestPlatform/Public/TestPlatformBackendStartState.h (the same inline
// function STestPlatformUI.cpp calls, so this covers shipped code).
//
// It exists because what this pins down is a *sequence*, not a line: the gate
// opens on the first frame, has to name the right phase while it waits, has to
// survive a backend that comes up after the deadline (and then has to change
// its reason: "没起来" -> "配置没拉到"), has to keep that reason without
// spamming the log, has to stay out of the way during a run, and has to re-open
// when a backend that worked drops. Build and run it with
// Tests/TestPlatform/run_backend_start_state_test.ps1.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "TestPlatformBackendStartState.h"

namespace
{
	int GFailures = 0;

	const char* YesNo(const bool bValue) { return bValue ? "yes" : "no"; }

	void Check(
		const char* What,
		const bool bGot,
		const bool bExpected)
	{
		const bool bOk = (bGot == bExpected);
		if (!bOk)
		{
			++GFailures;
		}
		std::printf("  [%s] %-62s got=%-3s expected=%s\n",
			bOk ? "PASS" : "FAIL", What, YesNo(bGot), YesNo(bExpected));
	}

	void CheckName(const char* What, const char* Got, const char* Expected)
	{
		Check(What, std::strcmp(Got, Expected) == 0, true);
		if (std::strcmp(Got, Expected) != 0)
		{
			std::printf("         (got \"%s\", expected \"%s\")\n", Got, Expected);
		}
	}

	/** The panel's side of the gate, one bool per member it owns. */
	struct FGate
	{
		bool bInGate = true;
		bool bPending = false;
		bool bFailed = false;
	};

	/** One tick of the panel's refresh loop. */
	TestPlatformBackendStart::FGateTick Tick(
		FGate& Gate,
		const bool bReachable,
		const bool bReady,
		const double Now,
		const double Timeout = 45.0,
		const bool bPortClosed = false)
	{
		TestPlatformBackendStart::FGateInput In;
		In.bInGate = Gate.bInGate;
		In.bReachable = bReachable;
		In.bReady = bReady;
		In.bPending = Gate.bPending;
		In.bFailed = Gate.bFailed;
		In.ElapsedSeconds = Now;
		In.TimeoutSeconds = Timeout;
		In.bPortClosed = bPortClosed;

		const TestPlatformBackendStart::FGateTick Out = TestPlatformBackendStart::Advance(In);
		Gate.bPending = Out.bPending;
		Gate.bFailed = Out.bFailed;
		return Out;
	}
} // namespace

int main()
{
	using TestPlatformBackendStart::EFailure;
	using TestPlatformBackendStart::EPhase;

	constexpr double Timeout = 45.0;

	// ---- 1. a gate that is answered quickly lifts, nothing turns red --------
	{
		std::printf("case 1: backend + catalog ready at 1.4 s (the measured cold start)\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Step = Tick(Gate, /*Reachable*/ true, /*Ready*/ true, 1.44);
		Check("gate lifted", Step.bGateVisible, false);
		Check("stops waiting", Step.bPending, false);
		Check("no failure raised", Step.bRaiseFailure, false);
		Check("no failure to clear", Step.bClearFailure, false);
		Check("failed flag clean", Gate.bFailed, false);
	}

	// ---- 2. an answer without a catalog is NOT enough to lift the gate ------
	{
		std::printf("case 2: /health answers at 6 s, catalog still loading\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Step = Tick(Gate, true, /*Ready*/ false, 6.0);
		Check("gate still up", Step.bGateVisible, true);
		Check("says it is loading the catalog", Step.Phase == EPhase::Catalog, true);
		CheckName("phase name", TestPlatformBackendStart::PhaseName(Step.Phase), "catalog");
		Check("no failure while it is loading", Step.bRaiseFailure, false);
	}

	// ---- 3. nothing answers inside the window -> red gate ------------------
	{
		std::printf("case 3: no answer at 45.5 s\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Step = Tick(Gate, false, false, 45.5);
		Check("gate up", Step.bGateVisible, true);
		Check("stops waiting", Step.bPending, false);
		Check("failure raised", Step.bRaiseFailure, true);
		Check("failure flag set", Gate.bFailed, true);
		Check("blames the missing answer", Step.Failure == EFailure::NoAnswer, true);
		CheckName("failure name", TestPlatformBackendStart::FailureName(Step.Failure), "no-answer");
	}

	// ---- 4. defect 1: it answers *after* the timeout ----------------------
	{
		std::printf("case 4: failed at 46 s, /health + catalog arrive at 60 s\n");
		FGate Gate;
		Gate.bPending = true;
		Tick(Gate, false, false, 46.0); // the timeout
		Check("failure shown", Gate.bFailed, true);

		// the next health poll finally reaches the backend, and the catalog loads
		const auto Late = Tick(Gate, true, true, 60.0);
		Check("clears the failure", Late.bClearFailure, true);
		Check("failure flag cleared", Gate.bFailed, false);
		Check("still not waiting", Gate.bPending, false);
		Check("gate lifted on the late answer", Late.bGateVisible, false);

		// and it stays clean on the ticks after that
		const auto After = Tick(Gate, true, true, 62.0);
		Check("no repeat clear", After.bClearFailure, false);
		Check("no failure re-raised", After.bRaiseFailure, false);
	}

	// ---- 5. a stuck failure does not spam the log every tick --------------
	{
		std::printf("case 5: still unreachable, ten ticks later\n");
		FGate Gate;
		Gate.bPending = true;
		Tick(Gate, false, false, 46.0);
		int Raised = 0;
		for (int i = 0; i < 10; ++i)
		{
			const auto Step = Tick(Gate, false, false, 48.0 + 2.0 * i);
			Raised += Step.bRaiseFailure ? 1 : 0;
		}
		Check("raised exactly once (before the loop)", Raised == 0, true);
		Check("still failed", Gate.bFailed, true);
		Check("gate still up", Tick(Gate, false, false, 90.0).bGateVisible, true);
	}

	// ---- 6. the window is inclusive of 45 s exactly ----------------------
	{
		std::printf("case 6: exactly 45.0 s\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Step = Tick(Gate, false, false, Timeout);
		Check("still waiting at the boundary", Step.bPending, true);
		Check("no failure at the boundary", Step.bRaiseFailure, false);
		Check("still in the launch phase", Step.Phase == EPhase::Launching, true);
		Check("window is 45 s, not 20", Timeout > 20.0, true);
	}

	// ---- 7. no launch is in flight and none is coming: still a deadline ----
	// Automatic start off (or a launch that was never issued) is not a licence
	// to spin forever -- the page says "starting the backend", so after the
	// window it has to say what is wrong and offer 重试 / 手动启动 instead.
	{
		std::printf("case 7: nothing was launched (auto-start off), backend down\n");
		FGate Gate;
		Check("gate up", Tick(Gate, false, false, 1.0).bGateVisible, true);
		{
			const auto Waiting = Tick(Gate, false, false, 10.0);
			Check("waits for an answer", Waiting.Phase == EPhase::Probing, true);
			Check("no failure while inside the window", Waiting.bRaiseFailure, false);
		}
		{
			const auto Late = Tick(Gate, false, false, 45.5);
			Check("deadline still applies", Late.bRaiseFailure, true);
			Check("blames the missing answer", Late.Failure == EFailure::NoAnswer, true);
		}
	}

	// ---- 8. the process came up but the config never did ------------------
	{
		std::printf("case 8: /health answers for good, catalog never loads, 60 s\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Step = Tick(Gate, /*Reachable*/ true, /*Ready*/ false, 60.0);
		Check("failure raised", Step.bRaiseFailure, true);
		Check("gate still up", Step.bGateVisible, true);
		Check("blames the catalog, not the process", Step.Failure == EFailure::CatalogNotLoaded, true);
		Check("definitely not the no-answer reason", Step.Failure == EFailure::NoAnswer, false);
		CheckName("failure name", TestPlatformBackendStart::FailureName(Step.Failure), "catalog-not-loaded");
	}

	// ---- 9. a stale failure re-derives its reason, without a new raise ----
	{
		std::printf("case 9: timed out with the process down, process comes up at +2 s\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Down = Tick(Gate, false, false, 46.0);
		Check("blames the missing answer at first", Down.Failure == EFailure::NoAnswer, true);

		const auto Up = Tick(Gate, /*Reachable*/ true, /*Ready*/ false, 48.0);
		Check("failure still showing", Up.bFailed, true);
		Check("gate still up", Up.bGateVisible, true);
		Check("reason now the catalog", Up.Failure == EFailure::CatalogNotLoaded, true);
		Check("not raised a second time", Up.bRaiseFailure, false);
		Check("not cleared either", Up.bClearFailure, false);
	}

	// ---- 10. a run keeps its panel: the gate stays collapsed there --------
	{
		std::printf("case 10: in a run, backend down, 900 s\n");
		FGate Gate;
		Gate.bInGate = false;
		Gate.bPending = false;
		const auto Step = Tick(Gate, false, false, 900.0);
		Check("gate hidden during the run", Step.bGateVisible, false);
		Check("nothing raised", Step.bRaiseFailure, false);
		Check("nothing cleared", Step.bClearFailure, false);
	}

	// ---- 11. a backend that worked and then dropped re-opens the gate -----
	{
		std::printf("case 11: released at 2 s, backend drops at 5 s\n");
		FGate Gate;
		Gate.bPending = true;
		const auto Ready = Tick(Gate, true, true, 2.0);
		Check("gate lifted", Ready.bGateVisible, false);

		const auto Drop = Tick(Gate, false, false, 5.0);
		Check("gate back up", Drop.bGateVisible, true);
		Check("waits again", Drop.Phase == EPhase::Probing, true);
		Check("does not invent a failure", Drop.bRaiseFailure, false);
		Check("nothing to clear", Drop.bClearFailure, false);
	}

	// ---- 12. the launch was refused: the panel already has the text ------
	{
		std::printf("case 12: RequestBackendStart returned false, gate already red\n");
		FGate Gate;
		Gate.bPending = false;
		Gate.bFailed = true; // the panel set this from the refusal
		const auto Step = Tick(Gate, false, false, 3.0);
		Check("gate up", Step.bGateVisible, true);
		Check("failure still showing", Step.bFailed, true);
		Check("no second raise (the text is already there)", Step.bRaiseFailure, false);
		Check("reason is still the missing answer", Step.Failure == EFailure::NoAnswer, true);
	}

	// ---- 13. a dead process is named as such, without faking a failure ----
	// The panel reads the OS socket table, so "nothing listens on the port" is
	// known within half a second of a kill. That fact must reach the user as
	// 「后端进程已退出」 -- and it must NOT be turned into a failure, because the
	// gate relaunches inside the same window and a red state would then have to
	// be taken down again.
	{
		std::printf("case 13: port closed at 0.4 s after a kill (a run just released)\n");
		FGate Gate;
		const auto Step = Tick(Gate, /*Reachable*/ false, /*Ready*/ false, 0.4, Timeout, /*bPortClosed*/ true);
		Check("gate up", Step.bGateVisible, true);
		Check("says the process is gone", Step.bProcessGone, true);
		Check("does not call it a failure", Step.bRaiseFailure, false);
		Check("no failure flag", Gate.bFailed, false);
	}
	// A closed port describes the *current* tick: it is not remembered, so a
	// relaunch that binds the port clears the wording on the very next tick.
	{
		FGate Gate;
		const auto Back = Tick(Gate, false, false, 1.2, Timeout, /*bPortClosed*/ false);
		Check("a listening port is not gone", Back.bProcessGone, false);
	}
	// A listening port alone is never enough to say "gone", even when the last
	// /health answer has not arrived yet: a slow backend holds its port.
	{
		FGate Gate;
		const auto Step = Tick(Gate, /*Reachable*/ false, /*Ready*/ false, 3.0, Timeout, /*bPortClosed*/ false);
		Check("silence with an open port is not an exit", Step.bProcessGone, false);
		Check("still waiting", Step.Phase == EPhase::Probing, true);
		Check("still no failure", Step.bRaiseFailure, false);
	}
	// An answered backend is reachable: the port cannot be closed in that state,
	// so the diagnosis must not survive a recovery either.
	{
		FGate Gate;
		const auto Step = Tick(Gate, /*Reachable*/ true, /*Ready*/ false, 4.0, Timeout, /*bPortClosed*/ true);
		Check("an answering backend is not gone", Step.bProcessGone, false);
	}
	// The diagnosis does not shorten the deadline: the same closed port at 44 s
	// is still a wait, and at 45.5 s it is still the deadline that fails it.
	{
		FGate Gate;
		Gate.bPending = true;
		const auto Early = Tick(Gate, false, false, 44.0, Timeout, true);
		Check("no early failure while the window is open", Early.bRaiseFailure, false);
		const auto Late = Tick(Gate, false, false, 45.5, Timeout, true);
		Check("the deadline still fails it", Late.bRaiseFailure, true);
		Check("blames the missing answer", Late.Failure == EFailure::NoAnswer, true);
	}

	std::printf("\n%s (%d failing check%s)\n",
		GFailures == 0 ? "OK" : "FAILED",
		GFailures, GFailures == 1 ? "" : "s");
	return GFailures == 0 ? 0 : 1;
}
