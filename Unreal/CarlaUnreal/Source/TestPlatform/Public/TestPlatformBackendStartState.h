// Copyright (c) 2025 Computer Vision Center (CVC) at the Universitat Autonoma de Barcelona (UAB).
// This work is licensed under the terms of the MIT license.
// For a copy, see <https://opensource.org/licenses/MIT>.

#pragma once

/**
 *  The state machine behind the ``启动后端`` button, kept free of engine types
 *  on purpose: the panel's refresh loop only needs to ask "did anything change
 *  this tick", and a pure function is something a plain console test can drive
 *  (Source/TestPlatform/Tests/BackendStartState.test.cpp) without an editor.
 *
 *  Two separate flags, because waiting and failing are separate facts:
 *
 *    bPending  the request is in flight, nothing is known yet
 *    bFailed   the request gave up, the card shows why
 *
 *  The bug this replaces used one flag, so a timeout cleared ``pending`` and
 *  nothing looked at reachability again: once the backend did come up, the
 *  failure text stayed on the card forever.
 */
namespace TestPlatformBackendStart
{
	/** What the refresh loop should do with the panel this tick. */
	struct FTransition
	{
		bool bPending = false;
		bool bFailed = false;
		/** set ``BackendStartError`` to the timeout text and warn */
		bool bRaiseFailure = false;
		/** clear ``BackendStartError`` and stop warning */
		bool bClearFailure = false;
	};

	/**
	 *  Advance the request one tick.
	 *
	 *  @param bPending       request in flight before this tick
	 *  @param bFailed        failure card showing before this tick
	 *  @param bReachable     the backend answers /health right now
	 *  @param ElapsedSeconds seconds since the request was made
	 *  @param TimeoutSeconds how long to wait before calling it a failure
	 */
	inline FTransition Advance(
		const bool bPending,
		const bool bFailed,
		const bool bReachable,
		const double ElapsedSeconds,
		const double TimeoutSeconds)
	{
		FTransition Out;
		Out.bPending = bPending;
		Out.bFailed = bFailed;

		if (bReachable)
		{
			// An answer is the truth, whatever happened before: stop waiting,
			// and take the failure card down no matter how late it is.
			Out.bPending = false;
			Out.bClearFailure = bFailed;
			Out.bFailed = false;
		}
		else if (bPending && ElapsedSeconds > TimeoutSeconds)
		{
			Out.bPending = false;
			Out.bFailed = true;
			Out.bRaiseFailure = true;
		}
		return Out;
	}
} // namespace TestPlatformBackendStart
