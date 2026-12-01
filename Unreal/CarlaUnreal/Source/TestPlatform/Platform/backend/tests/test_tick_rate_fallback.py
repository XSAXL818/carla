"""Regression tests for the per-phase tick-rate fallback (preview vs run).

The reported defect: the tick loop's slowdown watchdog kept a single
``preview_degraded`` flag for both phases. Once a *preview* had overrun five
ticks and been slowed to ``PREVIEW_FALLBACK_HZ`` (0.5 Hz), the guard

    if overruns >= 5 and not self.preview_degraded:

was false on every later iteration -- including the ones taken while a **run**
was ticking -- so a run that overran every single tick was never slowed down at
all. One flag, two opposite paths (preview -> near-static world, run -> 20 Hz).

The fix gives each phase its own streak and its own flag, so these tests pin:

* a preview still degrades after five consecutive slow ticks, once;
* a fast tick resets only its own phase's streak;
* a run degrades independently *after* the preview has already degraded (the
  exact sequence the old code could not reach), and only once;
* a run whose ticks fit its budget is never degraded;
* the fallback never speeds up a run that was posted slower than
  ``RUN_FALLBACK_HZ``;
* states that expect no tick (stopped / error) are left alone;
* the tick loop actually routes through the watchdog, not just the helper.

Run with ``python -m pytest tests/ -q`` (or ``python -m unittest discover -s
tests`` where pytest is absent).
"""
import threading
import unittest

from app import carla_bridge
from app.session_runner import (
    DEGRADE_AFTER_OVERRUNS,
    PREVIEW_FALLBACK_HZ,
    PREVIEW_HZ,
    RUN_FALLBACK_HZ,
    Session,
)


def _bare_session(state, target_hz):
    """A Session with only the fields the watchdog touches."""
    session = Session.__new__(Session)
    session.state = state
    session._target_hz = target_hz
    session.preview_degraded = False
    session.run_degraded = False
    session._preview_overruns = 0
    session._run_overruns = 0
    session.events = []
    session.sim_time = 0.0
    return session


def _slow_ticks(session, count, budget, factor=4.0):
    for _ in range(count):
        session._note_tick_overrun(budget * factor, budget)


def _fast_ticks(session, count, budget):
    for _ in range(count):
        session._note_tick_overrun(budget * 0.5, budget)


class PreviewFallbackTest(unittest.TestCase):
    def test_preview_degrades_on_the_fifth_slow_tick(self):
        session = _bare_session("preview", PREVIEW_HZ)
        budget = 1.0 / PREVIEW_HZ
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, budget)
        self.assertFalse(session.preview_degraded)
        self.assertEqual(session._target_hz, PREVIEW_HZ)
        _slow_ticks(session, 1, budget)
        self.assertTrue(session.preview_degraded)
        self.assertEqual(session._target_hz, PREVIEW_FALLBACK_HZ)
        kinds = [event["kind"] for event in session.events]
        self.assertEqual(kinds, ["preview_fallback"])

    def test_fast_preview_ticks_never_degrade(self):
        session = _bare_session("preview", PREVIEW_HZ)
        _fast_ticks(session, 50, 1.0 / PREVIEW_HZ)
        self.assertFalse(session.preview_degraded)
        self.assertEqual(session.events, [])

    def test_a_fast_tick_resets_the_preview_streak(self):
        session = _bare_session("preview", PREVIEW_HZ)
        budget = 1.0 / PREVIEW_HZ
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, budget)
        _fast_ticks(session, 1, budget)
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, budget)
        self.assertFalse(session.preview_degraded)

    def test_preview_degrades_once_only(self):
        session = _bare_session("preview", PREVIEW_HZ)
        _slow_ticks(session, 40, 1.0 / PREVIEW_HZ)
        self.assertEqual([e["kind"] for e in session.events], ["preview_fallback"])
        self.assertEqual(session._target_hz, PREVIEW_FALLBACK_HZ)


class RunFallbackTest(unittest.TestCase):
    def test_run_degrades_after_a_degraded_preview(self):
        """The regression: the preview's flag used to disable the run watchdog."""
        session = _bare_session("preview", PREVIEW_HZ)
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / PREVIEW_HZ)
        self.assertTrue(session.preview_degraded)

        # The panel starts the run: the loop's rate comes from run.fixed_delta_s,
        # here a 50 Hz run, and the counters start clean (see Session.start).
        session.state = "running"
        session._target_hz = 50.0
        session._run_overruns = 0
        run_budget = 1.0 / 50.0
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, run_budget)
        self.assertFalse(session.run_degraded)
        _slow_ticks(session, 1, run_budget)
        self.assertTrue(session.run_degraded)
        self.assertEqual(session._target_hz, RUN_FALLBACK_HZ)
        self.assertEqual([e["kind"] for e in session.events],
                         ["preview_fallback", "run_fallback"])

    def test_fitting_run_ticks_are_never_degraded(self):
        session = _bare_session("running", 50.0)
        _fast_ticks(session, 50, 1.0 / 50.0)
        self.assertFalse(session.run_degraded)
        self.assertEqual(session._target_hz, 50.0)
        self.assertEqual(session.events, [])

    def test_run_degrades_once_only(self):
        session = _bare_session("running", 100.0)
        _slow_ticks(session, 40, 1.0 / 100.0)
        self.assertEqual([e["kind"] for e in session.events], ["run_fallback"])
        self.assertEqual(session._target_hz, RUN_FALLBACK_HZ)

    def test_fallback_never_speeds_up_a_slower_run(self):
        session = _bare_session("running", 10.0)
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / 10.0)
        self.assertTrue(session.run_degraded)
        self.assertEqual(session._target_hz, 10.0)

    def test_a_fast_tick_resets_the_run_streak(self):
        session = _bare_session("running", 50.0)
        budget = 1.0 / 50.0
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, budget)
        _fast_ticks(session, 1, budget)
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS - 1, budget)
        self.assertFalse(session.run_degraded)

    def test_the_two_streaks_do_not_share_a_counter(self):
        session = _bare_session("preview", PREVIEW_HZ)
        _slow_ticks(session, 3, 1.0 / PREVIEW_HZ)
        session.state = "running"
        session._target_hz = 50.0
        _slow_ticks(session, 3, 1.0 / 50.0)
        self.assertEqual(session._preview_overruns, 3)
        self.assertEqual(session._run_overruns, 3)
        self.assertFalse(session.preview_degraded)
        self.assertFalse(session.run_degraded)


class NoTickExpectedTest(unittest.TestCase):
    def test_stopped_and_error_sessions_are_left_alone(self):
        for state in ("stopped", "error", "created", "finished"):
            session = _bare_session(state, 50.0)
            _slow_ticks(session, 20, 1.0 / 50.0)
            self.assertEqual(session._target_hz, 50.0, state)
            self.assertFalse(session.preview_degraded, state)
            self.assertFalse(session.run_degraded, state)
            self.assertEqual(session._preview_overruns, 0, state)
            self.assertEqual(session._run_overruns, 0, state)


class LoopWiringTest(unittest.TestCase):
    """The real tick loop must route through the watchdog (not just the helper)."""

    def test_the_loop_slows_a_run_down(self):
        session = Session.__new__(Session)
        session.id = "loop-wiring"
        session.state = "running"
        session.tick = 0
        session.sim_time = 0.0
        session.events = []
        session.last_error = None
        session._target_hz = 50.0
        session.preview_degraded = False
        session.run_degraded = False
        session._preview_overruns = 0
        session._run_overruns = 0
        session._stop_evt = threading.Event()
        session._closing = False
        session._running_metrics = False
        session.show_route = False
        session._route_points = []
        session._route_color = None
        session._route_view_mode = "preview"
        session._route_clear_pending = False
        session._route_draw_error = None
        session.max_duration_s = None
        session._tick_delta = lambda: 0.02
        session._capture_spawn_pose = lambda: None
        session._route_view_is_follow = lambda: False
        session._step_agent = lambda: None

        class _SlowWorld:
            debug = None

            def tick(self):
                # 0.2 s per tick against a 0.02 s budget: every tick overruns.
                threading.Event().wait(0.2)

        session.world = _SlowWorld()

        thread = threading.Thread(target=session._loop, daemon=True)
        thread.start()
        try:
            # Six overrunning ticks at 0.2 s each, plus slack.
            for _ in range(200):
                if session.run_degraded:
                    break
                threading.Event().wait(0.1)
            self.assertTrue(session.run_degraded)
            self.assertEqual(session._target_hz, RUN_FALLBACK_HZ)
            self.assertIn("run_fallback", [e["kind"] for e in session.events])
        finally:
            session._stop_evt.set()
            thread.join(timeout=5.0)
            carla_bridge.clear_tick_watch(session.id)


if __name__ == "__main__":
    unittest.main()
