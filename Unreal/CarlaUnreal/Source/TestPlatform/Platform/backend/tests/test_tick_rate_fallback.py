"""Regression tests for the per-phase tick-rate fallback (preview vs run).

The reported defect: the tick loop's slowdown watchdog kept a single
``preview_degraded`` flag for both phases. Once a *preview* had overrun five
ticks and been slowed to ``PREVIEW_FALLBACK_HZ`` (0.5 Hz), the guard

    if overruns >= 5 and not self.preview_degraded:

was false on every later iteration -- including the ones taken while a **run**
was ticking -- so a run that overran every single tick was never slowed down at
all. One flag, two opposite paths (preview -> near-static world, run -> 20 Hz).

The fix gives each phase its own streak and its own flag, so these tests pin:

* a preview still reports after five consecutive slow ticks, once, and
  lowers nothing (a floor on the preview's pace freezes the editor instead of
  protecting it -- in synchronous mode the client's tick rate IS the editor's
  frame rate);
* a fast tick resets only its own phase's streak;
* a run degrades independently *after* the preview has already degraded (the
  exact sequence the old code could not reach), and only once;
* a run whose ticks fit its budget is never degraded;
* the fallback never speeds up a run that was posted slower than
  ``RUN_FALLBACK_HZ``;
* states that expect no tick (stopped / error) are left alone;
* the tick loop actually routes through the watchdog, not just the helper.

A second defect followed from the first: the fallback lowered ``_target_hz``
only, while ``fixed_delta_seconds`` -- the number the panel's sync chip and
``/sessions/current`` print -- stayed at the posted rate. A 30 Hz run that had
slowed to 20 Hz therefore still announced "同步模式 · 30 Hz", and the
``run_fallback`` event claimed "降频到 20 Hz" even for a 10 Hz run that ``min()``
had left alone. These tests pin the observable side of that too:

* a degraded run really re-applies 20 Hz (``fixed_delta`` moves, substeps stay
  legal) and ``tick_hz`` agrees with it;
* a run already at/below the fallback rate changes no field at all;
* a degraded preview changes neither its pace nor the world's step, and
  the event text says what happened instead of claiming a rate that took
  effect;
* the event text reports the value that took effect, or that nothing was
  lowered;
* a world that refuses the new settings still leaves the loop paced slowly and
  records why.

Run with ``python -m pytest tests/ -q`` (or ``python -m unittest discover -s
tests`` where pytest is absent).
"""
import copy
import threading
import unittest
from collections import deque

from app import carla_bridge
from app.session_runner import (
    DEGRADE_AFTER_OVERRUNS,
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
        # The preview is NOT slowed down any more. In synchronous mode the
        # client's tick rate IS the editor's frame rate: the simulator parks its
        # game thread between client ticks, so a floor on the preview's pace
        # does not protect the editor, it freezes it (see
        # _report_preview_shortfall).
        self.assertEqual(session._target_hz, PREVIEW_HZ)
        kinds = [event["kind"] for event in session.events]
        self.assertEqual(kinds, ["preview_shortfall"])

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
        self.assertEqual([e["kind"] for e in session.events], ["preview_shortfall"])
        # Reported once, and the pace is left alone.
        self.assertEqual(session._target_hz, PREVIEW_HZ)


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
                         ["preview_shortfall", "run_fallback"])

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

    def test_a_slow_preview_keeps_ticking_instead_of_being_frozen(self):
        """The preview must not be paced down to a floor.

        In synchronous mode the client's tick rate IS the editor's frame rate:
        the simulator parks its game thread between client ticks, so every
        second the backend spends asleep is a second the editor does not draw.
        The old 0.5 Hz floor made the backend sleep ~1.9 s between ticks and
        the editor sat at 0.5 fps -- measured by an independent observer in
        acceptance/20261201T210102Z-final-four.md.

        A world that answers every tick in 0.08 s must therefore still be
        ticked about twelve times a second: the loop skips its sleep whenever
        a tick already cost more than its slot, so pacing at the requested
        rate yields min(requested, what the host delivers).
        """
        session = Session.__new__(Session)
        session.id = "preview-loop"
        session.state = "preview"
        session.tick = 0
        session.sim_time = 0.0
        session.events = []
        session.last_error = None
        session.error = None
        session._target_hz = PREVIEW_HZ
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
        session._tick_delta = lambda: 1.0 / PREVIEW_HZ
        session._capture_spawn_pose = lambda: None
        session._route_view_is_follow = lambda: False
        session._step_agent = lambda: None
        session._tick_stamps = deque(maxlen=512)
        session._tick_stamps_lock = threading.Lock()
        session._last_tick_interval_s = 0.0

        class _SlowWorld:
            debug = None

            def tick(self):
                # 0.08 s per tick against a 0.0333 s budget: every tick overruns.
                threading.Event().wait(0.08)

        session.world = _SlowWorld()

        thread = threading.Thread(target=session._loop, daemon=True)
        thread.start()
        try:
            threading.Event().wait(3.0)
            # The watchdog did notice the slow ticks -- and reported them.
            self.assertTrue(session.preview_degraded)
            self.assertIn("preview_shortfall", [e["kind"] for e in session.events])
            # ...but the pace was not lowered: the editor keeps its own frames.
            self.assertEqual(session._target_hz, PREVIEW_HZ)
            # And the loop really kept ticking at the host's rate (0.08 s per
            # tick -> ~12/s). The old floor would have slept ~1.9 s between
            # ticks and produced two or three ticks in the same three seconds.
            self.assertGreaterEqual(session.tick, 12)
            # The measured rate says the same thing the chip will show.
            self.assertIsNotNone(session.measured_tick_hz())
            self.assertGreater(session.measured_tick_hz(), 5.0)
        finally:
            session._stop_evt.set()
            thread.join(timeout=5.0)
            carla_bridge.clear_tick_watch(session.id)


class _FakeSettings:
    """Only the settings fields ``_set_settings`` touches.

    CARLA hands back a *copy* of its settings and stores a copy of what it is
    given, so the fake does the same: a test must not pass by aliasing.
    """

    def __init__(self, delta=0.0):
        self.synchronous_mode = False
        self.fixed_delta_seconds = delta
        self.max_substep_delta_time = 0.01
        self.max_substeps = 1


class _FakeWorld:
    def __init__(self, delta):
        self.settings = _FakeSettings(delta)
        self.applied = []

    def get_settings(self):
        return copy.copy(self.settings)

    def apply_settings(self, settings):
        self.settings = copy.copy(settings)
        self.applied.append(round(settings.fixed_delta_seconds, 5))


def _status_session(state, target_hz):
    """A Session that can answer ``status()``: exactly the fields it reads."""
    session = _bare_session(state, target_hz)
    session.id = "status"
    session.error = None
    session.config = {"map": "Town10HD", "algorithm": {"id": "carla.behavior"}}
    session.tick = 0
    session.traffic = []
    session._traffic_report = []
    session.walkers = []
    session.show_route = False
    session._route_points = []
    session._route_draw_error = None
    session._plan = []
    session._plan_stats = {}
    session.spawn_pose = None
    session.route_waypoints = []
    session.sync_lost = False
    session.sync_lost_detail = None
    session.sync_reasserts = 0
    session.preview_camera = {}
    session._fixed_delta = None
    session._requested_delta = None
    session.output_dir = ""
    session.stop_reason = None
    session.max_duration_s = None
    session._arrival_stop_s = None
    session._arrived_reported = False
    session._ego_pose = lambda: None
    session.follow_camera = lambda ego=None: None
    return session


class DegradedRunIsVisibleTest(unittest.TestCase):
    """The fallback must show up in what the API hands out, not just pacing."""

    def test_a_30hz_run_that_degrades_reports_20hz(self):
        session = _status_session("running", 30.0)
        session.world = _FakeWorld(1.0 / 30.0)
        session._fixed_delta = 1.0 / 30.0
        before = session.status()
        self.assertTrue(before["sync_mode"])
        self.assertAlmostEqual(before["fixed_delta"], 0.03333, places=4)
        self.assertAlmostEqual(before["tick_hz"], 30.0)

        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / 30.0)

        after = session.status()
        self.assertTrue(session.run_degraded)
        self.assertNotEqual(before["fixed_delta"], after["fixed_delta"])
        self.assertAlmostEqual(after["fixed_delta"], 0.05, places=4)
        self.assertAlmostEqual(after["tick_hz"], 20.0)
        # What the panel's chip derives from fixed_delta, i.e. the number the
        # user reads: it now says 20, not 30.
        self.assertEqual(round(1.0 / after["fixed_delta"]), 20)

    def test_the_degraded_run_really_told_the_world(self):
        session = _status_session("running", 50.0)
        session.world = _FakeWorld(1.0 / 50.0)
        session._fixed_delta = 1.0 / 50.0
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / 50.0)

        self.assertEqual(session.world.applied, [0.05])
        self.assertTrue(session.world.settings.synchronous_mode)
        settings = session.world.settings
        self.assertAlmostEqual(settings.fixed_delta_seconds, 0.05)
        # The engine rejects fixed_delta > max_substep_delta_time * max_substeps.
        self.assertLessEqual(settings.fixed_delta_seconds,
                             settings.max_substep_delta_time * settings.max_substeps + 1e-9)
        self.assertEqual(session.events[0]["detail"],
                         "运行 tick 连续 5 次超出预算，降频到 20.0 Hz（原 50.0 Hz）")

    def test_a_run_already_at_the_fallback_rate_changes_nothing(self):
        session = _status_session("running", 10.0)
        session.world = _FakeWorld(0.1)
        session._fixed_delta = 0.1
        before = session.status()
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 0.1)
        after = session.status()

        # Judged (the flag is set) but not lowered: min() keeps the slower rate.
        self.assertTrue(session.run_degraded)
        self.assertEqual(before["fixed_delta"], after["fixed_delta"])
        self.assertEqual(before["tick_hz"], after["tick_hz"])
        self.assertEqual(after["fixed_delta"], 0.1)
        self.assertEqual(after["tick_hz"], 10.0)
        self.assertEqual(session.world.applied, [])
        self.assertEqual([event["detail"] for event in session.events],
                         ["运行 tick 连续 5 次超出预算，已是 10.0 Hz，不再降频"])

    def test_a_degraded_preview_changes_neither_its_pace_nor_the_world_step(self):
        session = _status_session("preview", PREVIEW_HZ)
        session.world = _FakeWorld(1.0 / PREVIEW_HZ)
        session._fixed_delta = 1.0 / PREVIEW_HZ
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / PREVIEW_HZ)
        report = session.status()

        self.assertTrue(session.preview_degraded)
        # Nothing is lowered any more -- neither the pace nor the step. The
        # preview keeps the rate it was asked for and runs at whatever the host
        # delivers, because in synchronous mode the client's tick rate IS the
        # editor's frame rate.
        self.assertAlmostEqual(report["tick_hz"], PREVIEW_HZ)
        self.assertAlmostEqual(report["target_tick_hz"], PREVIEW_HZ)
        # The step stays the engine's small one: enlarging it would multiply the
        # physics work of every tick, which is the stall this report names
        # rather than cures.
        self.assertAlmostEqual(report["fixed_delta"], 0.03333, places=4)
        self.assertEqual(session.world.applied, [])
        self.assertEqual(session.events[0]["detail"],
                         "预览 tick 连续 5 次超出预算，未降频（目标 30.0 Hz）")

    def test_a_refused_settings_change_keeps_the_slow_pace_and_is_recorded(self):
        class _BrokenWorld:
            def get_settings(self):
                raise RuntimeError("simulator said no")

        session = _bare_session("running", 30.0)
        session.id = "broken"
        session.world = _BrokenWorld()
        _slow_ticks(session, DEGRADE_AFTER_OVERRUNS, 1.0 / 30.0)

        self.assertEqual(session._target_hz, RUN_FALLBACK_HZ)
        self.assertEqual([event["kind"] for event in session.events],
                         ["run_fallback", "tick_rate_apply_error"])
        self.assertIn("20.0 Hz", session.events[1]["detail"])
        self.assertIn("simulator said no", session.events[1]["detail"])


if __name__ == "__main__":
    unittest.main()
