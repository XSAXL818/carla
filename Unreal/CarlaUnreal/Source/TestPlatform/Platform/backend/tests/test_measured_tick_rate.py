"""``tick_hz`` is what the loop was *seen* to do, not what it asked for.

The reported defect: an independent carla client counted 5.410 Hz (65 ticks in
12.015 s) on a session whose panel chip announced "同步模式 · 20 Hz" -- while the
health chip on the same row honestly said "5.4 fps · 184.8 ms". ``tick_hz`` was
``round(self._target_hz, 3)``, i.e. the pacing target, and the panel printed it
as the achieved rate.

The fix counts the ticks: a short sliding window of wall-clock stamps yields a
real frequency, and the status carries the target beside it so a display can
print both when they disagree. These tests pin the counting itself:

* the measured rate comes from the stamps, and equals 1/interval exactly;
* a target of 20 Hz with stamps 0.185 s apart reports 5.4 Hz, not 20;
* before a window exists there is nothing to count: ``measured_tick_hz`` is
  None and ``tick_hz`` falls back to the target (so a display is never blank),
  which is exactly why ``target_tick_hz`` exists as its own field;
* ``actual_tick_interval_seconds`` is the *wall-clock* interval (0.185 s), a
  different quantity from ``fixed_delta`` (the simulated step, 0.05 s);
* stamps older than the window are dropped, and a rate change voids the window;
* the export keeps both quantities apart instead of calling the step the rate.

Run with ``python -m unittest discover -s tests`` (pytest is not installed in
the CARLA env).
"""
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from app import paths, session_runner
from app.session_runner import (
    MEASURE_TICK_HZ_MIN_SAMPLES,
    MEASURE_TICK_HZ_WINDOW_S,
    RUN_FALLBACK_HZ,
    Session,
)

# The preview no longer falls back to a floor rate -- pacing it down froze the
# editor (in synchronous mode the client's tick rate IS the editor's frame
# rate). A host can still be that slow, though, so the slow-phase case below
# uses the rate as a literal.
SLOW_HOST_HZ = 0.5


class _SessionCase(unittest.TestCase):
    """A real Session (no simulator) whose run directory is a temp dir."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        runs = Path(tmp.name) / "runs"
        patcher = mock.patch.object(paths, "RUNS_DIR", runs)
        patcher.start()
        self.addCleanup(patcher.stop)

    def make_session(self, *, requested_delta=0.05, state="running"):
        session = Session("measured-rate-test",
                          {"map": "Town10HD",
                           "run": {"fixed_delta_seconds": requested_delta}})
        session.state = state
        return session

    @staticmethod
    def feed(session, interval, count, start=1000.0):
        """Write ``count`` stamps ``interval`` apart, as the tick loop would."""
        with session._tick_stamps_lock:
            session._tick_stamps.clear()
            for index in range(count):
                session._tick_stamps.append(start + index * interval)


class MeasuredRateTest(_SessionCase):
    def test_the_rate_is_counted_from_the_stamps_not_taken_from_the_target(self):
        session = self.make_session()
        session._target_hz = 20.0
        self.feed(session, 0.05, 41)  # 40 intervals of 0.05 s -> 20 Hz

        self.assertAlmostEqual(session.measured_tick_hz(), 20.0, places=6)
        self.assertEqual(session._pace_hz(), session.measured_tick_hz())

    def test_a_host_that_cannot_keep_up_reports_what_it_really_did(self):
        # The acceptance measurement: 65 ticks in 12.015 s, i.e. 5.4 Hz (it
        # reported 65/12.015 = 5.410 Hz; the mean *interval* over those stamps
        # is 64/12.015 = 5.327 Hz -- the same rate within one tick, and either
        # way four times below the 20 Hz the session was posted with).
        session = self.make_session()
        session._target_hz = 20.0
        self.feed(session, 12.015 / 64, 65)

        self.assertAlmostEqual(session.measured_tick_hz(), 64 / 12.015,
                               places=3)
        self.assertAlmostEqual(session._pace_hz(), 5.33, places=2)
        self.assertEqual(session._target_pace_hz(), 20.0)
        # ...and the wall interval is 0.1877 s, an order of magnitude away from
        # the 0.05 s the world steps per tick.
        self.assertAlmostEqual(session.actual_tick_interval_seconds(), 0.1877,
                               places=4)

    def test_before_a_window_exists_the_target_stands_in_and_says_so(self):
        session = self.make_session()
        session._target_hz = 20.0
        self.feed(session, 0.05, MEASURE_TICK_HZ_MIN_SAMPLES - 1)

        self.assertIsNone(session.measured_tick_hz())
        self.assertIsNone(session.actual_tick_interval_seconds())
        # The display must not go blank, so tick_hz falls back -- and
        # measured_tick_hz being None is how a reader knows it did.
        self.assertEqual(session._pace_hz(), 20.0)
        self.assertEqual(session._target_pace_hz(), 20.0)

    def test_status_flags_the_stand_in_so_a_chip_can_say_measuring(self):
        # The panel's sync chip printed tick_hz as if it were observed, so for
        # the first ~1.1 s of a session it stated the target (20 Hz) and then
        # revised itself. `tick_hz_measured` is what lets it say 「测量中」.
        session = self.make_session(requested_delta=0.05)
        session._target_hz = 20.0
        session.world = _FakeWorld(0.05)
        session._fixed_delta = 0.05
        self.feed(session, 0.05, MEASURE_TICK_HZ_MIN_SAMPLES - 1)
        pending = session.status()
        self.assertIsNone(pending["measured_tick_hz"])
        self.assertFalse(pending["tick_hz_measured"])
        self.assertEqual(pending["tick_hz"], 20.0)  # the stand-in, still sent

        self.feed(session, 0.05, MEASURE_TICK_HZ_MIN_SAMPLES + 4)
        measured = session.status()
        self.assertTrue(measured["tick_hz_measured"])
        self.assertAlmostEqual(measured["tick_hz"], 20.0, places=3)

    def test_three_stamps_microseconds_apart_are_jitter_not_a_rate(self):
        session = self.make_session()
        self.feed(session, 0.0005, 8)  # span 3.5 ms
        self.assertIsNone(session.measured_tick_hz())

    def test_status_publishes_the_measurement_the_target_and_the_interval(self):
        session = self.make_session(requested_delta=0.05)
        session._target_hz = 20.0
        session.world = _FakeWorld(0.05)
        session._fixed_delta = 0.05
        self.feed(session, 12.015 / 64, 65)

        status = session.status()
        self.assertAlmostEqual(status["tick_hz"], 5.33, places=2)
        self.assertAlmostEqual(status["measured_tick_hz"], 5.33, places=2)
        self.assertEqual(status["target_tick_hz"], 20.0)
        self.assertAlmostEqual(status["actual_tick_interval_seconds"], 0.1877,
                               places=4)
        # The simulated step is untouched by any of this: the world still
        # advances 0.05 s per tick, it just does so 5.4 times a wall second.
        self.assertEqual(status["fixed_delta"], 0.05)


class WindowTest(_SessionCase):
    def test_ticks_older_than_the_window_are_dropped(self):
        session = self.make_session()
        session._target_hz = 20.0

        clock = [1000.0]

        def fake_perf_counter():
            return clock[0]

        with mock.patch.object(session_runner.time, "perf_counter",
                               side_effect=fake_perf_counter):
            # A slow preview stretched the window open: 10 ticks a second for
            # 3 s, then the loop falls back and ticks once a second.
            for index in range(30):
                clock[0] = 1000.0 + index * 0.1
                session._note_tick_pace()
            for index in range(1, 6):
                clock[0] = 1003.0 + index * 1.0
                session._note_tick_pace()

        # The window is max(2 s, 3 ticks / target) = 2 s wide, so the fast
        # prologue cannot drag the reported rate up: the last 2 s hold 3 stamps
        # one second apart -> 1 Hz, not the 10 Hz average over the whole run.
        self.assertAlmostEqual(session.measured_tick_hz(), 1.0, places=6)

    def test_the_window_widens_for_a_slow_phase_so_it_can_count_at_all(self):
        # A host that only manages 0.5 Hz would put one stamp in a fixed 2 s
        # window and report nothing; the window stretches to MIN_SAMPLES ticks.
        session = self.make_session(state="preview")
        session._target_hz = SLOW_HOST_HZ
        self.assertGreater(session._measured_window_s(), MEASURE_TICK_HZ_WINDOW_S)
        self.assertAlmostEqual(session._measured_window_s(),
                               MEASURE_TICK_HZ_MIN_SAMPLES / SLOW_HOST_HZ)

        self.feed(session, 2.0, 4)
        self.assertAlmostEqual(session.measured_tick_hz(), 0.5, places=6)

    def test_the_window_follows_the_interval_the_loop_is_actually_keeping(self):
        # The preview keeps its *requested* rate and runs at whatever the host
        # delivers, so the target can no longer size the window on its own: a
        # host doing 0.5 Hz while asking for 30 Hz would put one stamp in a
        # 2 s window, the measurement would report nothing, and the chip would
        # fall back to the target and announce 30 Hz for a host that draws half
        # a frame a second.
        session = self.make_session(state="preview")
        session._target_hz = 30.0
        session._last_tick_interval_s = 2.0

        self.assertGreater(session._measured_window_s(), MEASURE_TICK_HZ_WINDOW_S)
        self.assertAlmostEqual(session._measured_window_s(),
                               MEASURE_TICK_HZ_MIN_SAMPLES * 2.0)

    def test_a_preview_slower_than_its_target_still_reports_a_measurement(self):
        session = self.make_session(state="preview")
        session._target_hz = 30.0
        self.feed(session, 2.0, 4)

        self.assertAlmostEqual(session.measured_tick_hz(), 0.5, places=6)
        status = session.status()
        self.assertAlmostEqual(status["measured_tick_hz"], 0.5, places=3)
        # The chip prints the measured rate, the target stays beside it.
        self.assertAlmostEqual(status["tick_hz"], 0.5, places=3)
        self.assertEqual(status["target_tick_hz"], 30.0)

    def test_a_phase_change_drops_the_observed_interval(self):
        # The observed interval sizes the measurement window, and it belongs to
        # the phase it was measured in: a slow preview must not keep the run's
        # window stretched, or the run would report a rate below the one it is
        # actually running at.
        session = self.make_session(state="preview")
        session._target_hz = 30.0
        session._last_tick_interval_s = 2.0
        self.assertAlmostEqual(session._measured_window_s(),
                               MEASURE_TICK_HZ_MIN_SAMPLES * 2.0)

        session._reset_tick_pace()

        self.assertEqual(session._last_tick_interval_s, 0.0)
        self.assertAlmostEqual(session._measured_window_s(),
                               MEASURE_TICK_HZ_WINDOW_S)

    def test_a_rate_change_voids_the_window(self):
        session = self.make_session()
        session._target_hz = 30.0
        self.feed(session, 1.0 / 30.0, 30)
        self.assertAlmostEqual(session.measured_tick_hz(), 30.0, places=3)

        session._degrade_rate("run_fallback", "prefix", RUN_FALLBACK_HZ,
                              apply_world=False)

        # Stamps taken at 30 Hz describe a loop that is no longer running: the
        # status must not keep reporting 30 Hz while the loop paces at 20.
        self.assertEqual(session._target_hz, RUN_FALLBACK_HZ)
        self.assertIsNone(session.measured_tick_hz())
        self.assertEqual(session._pace_hz(), RUN_FALLBACK_HZ)

    def test_stamps_are_capped_so_a_long_run_cannot_grow_the_list(self):
        session = self.make_session()
        for _ in range(2000):
            session._note_tick_pace()
        self.assertLessEqual(len(session._tick_stamps),
                             session._tick_stamps.maxlen)


class ExportSemanticsTest(_SessionCase):
    def _export(self, session):
        out = Path(tempfile.mkdtemp())
        session.output_dir = out
        session.created_at = 100.0
        session.started_at = 101.0
        session.stopped_at = 110.0
        session.stop_reason = "user"
        session.run_degraded = False
        session.preview_degraded = False
        session.sim_time = 9.0
        session.tick = 65
        session.sync_lost = False
        session.max_duration_s = None
        session.metrics = []
        session.events = []
        session.route_waypoints = []
        session._export()
        return (json.loads((out / "config.json").read_text(encoding="utf-8")),
                json.loads((out / "summary.json").read_text(encoding="utf-8")))

    def test_the_step_and_the_tick_interval_are_two_different_fields(self):
        session = self.make_session(requested_delta=0.05)
        session._target_hz = 20.0
        session.world = _FakeWorld(0.05)  # the world really steps 0.05 s
        session._fixed_delta = 0.05
        self.feed(session, 12.015 / 64, 65)  # ...but only 5.3 times a second

        config, summary = self._export(session)

        self.assertEqual(config["effective_fixed_delta_seconds"], 0.05)
        self.assertAlmostEqual(config["actual_tick_interval_seconds"], 0.1877,
                               places=4)
        self.assertAlmostEqual(config["measured_tick_hz"], 5.33, places=2)
        self.assertEqual(config["target_tick_hz"], 20.0)
        self.assertEqual(summary["effective_fixed_delta_seconds"], 0.05)
        self.assertAlmostEqual(summary["actual_tick_interval_seconds"], 0.1877,
                               places=4)

    def test_the_step_is_read_from_the_world_when_there_is_one(self):
        # A degraded run re-applies its settings, so the world is the authority
        # on what was stepped -- not the number the panel posted.
        session = self.make_session(requested_delta=1.0 / 30.0)
        session._target_hz = RUN_FALLBACK_HZ
        session.run_degraded = True
        session.world = _FakeWorld(0.05)
        config, _ = self._export(session)
        self.assertEqual(config["effective_fixed_delta_seconds"], 0.05)

    def test_without_a_world_the_request_still_describes_the_step(self):
        session = self.make_session(requested_delta=0.03333)
        session._target_hz = 30.0
        config, _ = self._export(session)
        self.assertEqual(config["effective_fixed_delta_seconds"], 0.03333)
        self.assertIsNone(config["actual_tick_interval_seconds"])
        self.assertIsNone(config["measured_tick_hz"])


class _FakeWorld:
    """Just enough world for the settings reads."""

    def __init__(self, delta):
        self.settings = mock.Mock()
        self.settings.fixed_delta_seconds = delta

    def get_settings(self):
        return self.settings


if __name__ == "__main__":
    unittest.main()
