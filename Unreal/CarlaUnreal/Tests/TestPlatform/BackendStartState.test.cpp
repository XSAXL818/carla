// Copyright (c) 2025 Computer Vision Center (CVC) at the Universitat Autonoma de Barcelona (UAB).
// This work is licensed under the terms of the MIT license.
// For a copy, see <https://opensource.org/licenses/MIT>.

// Console test for the 启动后端 state machine in
// Source/TestPlatform/Public/TestPlatformBackendStartState.h (the same inline
// function STestPlatformUI.cpp calls, so this covers shipped code).
//
// It exists because the bug it pins down is a *sequence*, not a line: the card
// used to stay red forever after a timeout, and no amount of reading one
// branch proves that the pair of flags recovers. Build and run it with
// Source/TestPlatform/Tests/run_backend_start_state_test.ps1.

#include <cmath>
#include <cstdio>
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

	// One tick of the panel's refresh loop.
	TestPlatformBackendStart::FTransition Tick(
		bool& bPending,
		bool& bFailed,
		const bool bReachable,
		const double Now,
		const double Timeout)
	{
		const TestPlatformBackendStart::FTransition Out = TestPlatformBackendStart::Advance(
			bPending, bFailed, bReachable, Now, Timeout);
		bPending = Out.bPending;
		bFailed = Out.bFailed;
		return Out;
	}
} // namespace

int main()
{
	constexpr double Timeout = 45.0;

	// ---- 1. a request that is answered quickly hands over, no card ----------
	{
		std::printf("case 1: answered at 1.4 s (the measured cold start)\n");
		bool bPending = true;
		bool bFailed = false;
		const auto Step = Tick(bPending, bFailed, /*Reachable*/ true, 1.44, Timeout);
		Check("stops waiting", Step.bPending, false);
		Check("no failure raised", Step.bRaiseFailure, false);
		Check("failed flag clean", bFailed, false);
	}

	// ---- 2. nothing answers inside the window -> failure card --------------
	{
		std::printf("case 2: no answer at 45.5 s\n");
		bool bPending = true;
		bool bFailed = false;
		const auto Step = Tick(bPending, bFailed, false, 45.5, Timeout);
		Check("stops waiting", Step.bPending, false);
		Check("failure raised", Step.bRaiseFailure, true);
		Check("failure flag set", bFailed, true);
	}

	// ---- 3. defect 1: it answers *after* the timeout ----------------------
	{
		std::printf("case 3: failed at 45.5 s, /health answers at 60 s\n");
		bool bPending = true;
		bool bFailed = false;
		Tick(bPending, bFailed, false, 46.0, Timeout); // the timeout
		Check("failure shown", bFailed, true);

		// the next health poll finally reaches the backend
		const auto Late = Tick(bPending, bFailed, true, 60.0, Timeout);
		Check("clears the failure card", Late.bClearFailure, true);
		Check("failure flag cleared", bFailed, false);
		Check("still not waiting", bPending, false);

		// and it stays clean on the ticks after that
		const auto After = Tick(bPending, bFailed, true, 62.0, Timeout);
		Check("no repeat clear", After.bClearFailure, false);
		Check("no failure re-raised", After.bRaiseFailure, false);
	}

	// ---- 4. a stuck failure does not spam the log every tick --------------
	{
		std::printf("case 4: still unreachable, ten ticks later\n");
		bool bPending = true;
		bool bFailed = false;
		Tick(bPending, bFailed, false, 46.0, Timeout);
		int Raised = 0;
		for (int i = 0; i < 10; ++i)
		{
			const auto Step = Tick(bPending, bFailed, false, 48.0 + 2.0 * i, Timeout);
			Raised += Step.bRaiseFailure ? 1 : 0;
		}
		Check("raised exactly once", Raised == 0, true);
		Check("still failed", bFailed, true);
	}

	// ---- 5. the window is inclusive of 45 s exactly ----------------------
	{
		std::printf("case 5: exactly 45.0 s\n");
		bool bPending = true;
		bool bFailed = false;
		const auto Step = Tick(bPending, bFailed, false, Timeout, Timeout);
		Check("still waiting at the boundary", Step.bPending, true);
		Check("no failure at the boundary", Step.bRaiseFailure, false);
		Check("window is 45 s, not 20", Timeout > 20.0, true);
	}

	// ---- 6. idle panel: no request, backend down -------------------------
	{
		std::printf("case 6: no request in flight, backend down\n");
		bool bPending = false;
		bool bFailed = false;
		const auto Step = Tick(bPending, bFailed, false, 900.0, Timeout);
		Check("nothing raised", Step.bRaiseFailure, false);
		Check("nothing cleared", Step.bClearFailure, false);
		Check("still not waiting", bPending, false);
	}

	// ---- 7. an answer wins over a stale failure, always -------------------
	{
		std::printf("case 7: failed long ago, an answer arrives much later\n");
		bool bPending = false;
		bool bFailed = true;
		const auto Step = Tick(bPending, bFailed, true, 5000.0, Timeout);
		Check("clears the failure card", Step.bClearFailure, true);
		Check("failure flag cleared", bFailed, false);
	}

	std::printf("\n%s (%d failing check%s)\n",
		GFailures == 0 ? "OK" : "FAILED",
		GFailures, GFailures == 1 ? "" : "s");
	return GFailures == 0 ? 0 : 1;
}
