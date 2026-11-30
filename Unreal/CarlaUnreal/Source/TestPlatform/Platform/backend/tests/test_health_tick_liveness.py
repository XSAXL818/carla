"""Regression tests for the tick-liveness half of ``/health`` (D3).

The reported failure: a suspended simulator (`NtSuspendProcess`, 24 s) kept
``/health.carla_rpc.healthy == true`` the whole time. The counters that decided
it were fed *by* the tick thread -- every successful ``world.tick()`` reset the
timeout streak -- so when the editor hung, the counter simply stopped updating,
and a counter that stops updating is indistinguishable from a healthy idle one.

The fix is to stamp *when* the last tick happened, together with the state the
session was in and the period it expected, and to call it stalled only when a
session is supposed to be ticking and has not. These tests pin exactly the
distinctions the fix relies on:

* a running session with an old stamp is stalled; a fresh one is not;
* the threshold is ``max(3 * period, 5 s)`` -- never a bare period, so normal
  jitter and a slow map load do not read as a hang;
* idle (no session), ``preview`` (including a paused/degraded preview) and
  stopped sessions never report a stall, because no tick is expected there;
* the transition into ``running`` arms the clock, so the very first tick may
  hang without being excused by an old timestamp;
* the pre-existing fields (``healthy``, ``consecutive_timeouts``, ...) keep their
  meaning, and only new fields were added.

Runs under stdlib unittest because pytest is not installed in this environment:

    python -m unittest discover -s tests -v
"""
import unittest
from unittest import mock

from app import carla_bridge


def _rpc_reset() -> None:
    """Put the shared RPC counters back to their startup values."""
    with carla_bridge._rpc_lock:
        carla_bridge._rpc_state.update({
            "consecutive_timeouts": 0,
            "total_calls": 0,
            "total_timeouts": 0,
            "last_success_at": None,
            "last_timeout_at": None,
            "last_error": None,
        })


class TickLivenessTest(unittest.TestCase):
    def setUp(self):
        carla_bridge.clear_tick_watch()
        _rpc_reset()

    def tearDown(self):
        carla_bridge.clear_tick_watch()
        _rpc_reset()

    @staticmethod
    def _at(monotonic_seconds):
        """Pretend time.monotonic() reads ``monotonic_seconds``."""
        return mock.patch("time.monotonic", lambda: monotonic_seconds)

    def _health(self, now, connected=True):
        with self._at(now):
            return carla_bridge.rpc_health(connected=connected)

    # -- the happy path ----------------------------------------------------
    def test_idle_is_not_unhealthy(self):
        """/health with no session at all must stay green (the false-positive guard)."""
        health = self._health(1000.0)
        self.assertTrue(health["healthy"])
        self.assertFalse(health["stalled"])
        self.assertEqual(health["tick_state"], "idle")
        self.assertIsNone(health["reason"])
        self.assertIsNone(health["seconds_since_last_tick"])

    def test_running_and_fresh_is_healthy(self):
        with self._at(100.0):
            carla_bridge.note_tick("s1", "running", 0.05)
        health = self._health(100.04)
        self.assertTrue(health["healthy"])
        self.assertFalse(health["stalled"])
        self.assertEqual(health["tick_state"], "running")
        self.assertAlmostEqual(health["seconds_since_last_tick"], 0.04, places=2)
        self.assertEqual(health["expected_tick_period"], 0.05)
        self.assertEqual(health["tick_stall_threshold"], 5.0)

    def test_stalled_editor_is_unhealthy_and_says_why(self):
        """The reported symptom: 27.4 s without a tick, expected every 0.05 s."""
        with self._at(200.0):
            carla_bridge.note_tick("s1", "running", 0.05)
        health = self._health(227.4)
        self.assertFalse(health["healthy"])
        self.assertTrue(health["stalled"])
        self.assertEqual(health["tick_state"], "stalled")
        self.assertAlmostEqual(health["seconds_since_last_tick"], 27.4, places=2)
        self.assertEqual(
            health["reason"],
            "tick thread stalled for 27.4 s (expected every 0.05 s)")

    def test_recovers_when_ticks_resume(self):
        with self._at(300.0):
            carla_bridge.note_tick("s1", "running", 0.05)
        self.assertTrue(self._health(340.0)["stalled"])
        with self._at(340.05):
            carla_bridge.note_tick("s1", "running", 0.05)
        health = self._health(340.1)
        self.assertFalse(health["stalled"])
        self.assertTrue(health["healthy"])
        self.assertIsNone(health["reason"])

    # -- threshold: max(3 * period, 5 s) ----------------------------------
    def test_floor_is_five_seconds(self):
        with self._at(0.0):
            carla_bridge.note_tick("s1", "running", 0.05)   # 20 Hz
        self.assertFalse(self._health(4.9)["stalled"])
        self.assertTrue(self._health(5.1)["stalled"])

    def test_three_periods_win_on_slow_runs(self):
        with self._at(0.0):
            carla_bridge.note_tick("s1", "running", 2.0)    # 0.5 Hz
        health = self._health(0.5)
        self.assertEqual(health["tick_stall_threshold"], 6.0)
        self.assertFalse(self._health(5.9)["stalled"])
        self.assertTrue(self._health(6.1)["stalled"])

    def test_preview_is_never_a_stall(self):
        """A paused / degraded preview has no deadline, so its silence is normal."""
        with self._at(0.0):
            carla_bridge.note_tick("s1", "preview", 1.0 / 30.0)
        health = self._health(120.0)
        self.assertFalse(health["stalled"])
        self.assertTrue(health["healthy"])
        self.assertEqual(health["tick_state"], "preview")
        self.assertIsNone(health["reason"])

    def test_stopped_session_is_idle(self):
        with self._at(0.0):
            carla_bridge.note_tick("s1", "running", 0.05)
        carla_bridge.clear_tick_watch("s1")
        health = self._health(500.0)
        self.assertFalse(health["stalled"])
        self.assertEqual(health["tick_state"], "idle")
        self.assertTrue(health["healthy"])

    def test_stale_clear_does_not_erase_a_newer_session(self):
        with self._at(10.0):
            carla_bridge.note_tick("old", "running", 0.05)
            carla_bridge.note_tick("new", "running", 0.05)
        carla_bridge.clear_tick_watch("old")
        health = self._health(10.02)
        self.assertEqual(health["session_id"], "new")
        self.assertFalse(health["stalled"])

    # -- arming ------------------------------------------------------------
    def test_entering_running_arms_the_clock(self):
        """An old preview stamp must not make the first running tick look late."""
        with self._at(0.0):
            carla_bridge.note_tick("s1", "preview", 1.0 / 30.0)
        with self._at(100.0):
            carla_bridge.note_state("s1", "running", 0.05)
        health = self._health(102.0)
        self.assertFalse(health["stalled"])
        self.assertAlmostEqual(health["seconds_since_last_tick"], 2.0, places=2)
        # ...and it still trips if that first tick never comes.
        self.assertTrue(self._health(106.0)["stalled"])

    def test_note_state_for_unknown_session_is_ignored(self):
        carla_bridge.note_state("nobody", "running", 0.05)
        health = self._health(100.0)
        self.assertEqual(health["tick_state"], "idle")
        self.assertFalse(health["stalled"])

    def test_period_never_set_means_no_stall(self):
        """Without an expected period there is no deadline to miss."""
        with self._at(0.0):
            carla_bridge.note_tick("s1", "running", None)
        health = self._health(600.0)
        self.assertFalse(health["stalled"])
        self.assertIsNone(health["expected_tick_period"])

    # -- the other cases that were invisible before ------------------------
    def test_disconnected_simulator_is_unhealthy(self):
        """Backend up, simulator down: connected false and a reason, not green."""
        with mock.patch.object(carla_bridge, "_status",
                               {"connected": False, "error": "time-out"}):
            health = self._health(10.0, connected=False)
        self.assertFalse(health["healthy"])
        self.assertFalse(health["stalled"])
        self.assertIn("not connected to the simulator", health["reason"])
        self.assertIn("time-out", health["reason"])

    def test_timeouts_still_drive_healthy(self):
        """The old field semantics are untouched by the new ones."""
        carla_bridge.record_rpc(False, TimeoutError("time-out"))
        health = self._health(10.0)
        self.assertEqual(health["consecutive_timeouts"], 1)
        self.assertFalse(health["healthy"])
        self.assertIn("consecutive CARLA call", health["reason"])
        carla_bridge.record_rpc(True)
        health = self._health(10.1)
        self.assertEqual(health["consecutive_timeouts"], 0)
        self.assertTrue(health["healthy"])

    def test_response_shape_is_additive(self):
        """/health consumers keep every field they had; new ones are extra."""
        legacy = {
            "healthy", "consecutive_timeouts", "total_timeouts", "total_calls",
            "seconds_since_last_success", "seconds_since_last_timeout",
            "last_success_at", "last_timeout_at", "last_error",
        }
        added = {
            "reason", "reasons", "connected", "tick_state", "stalled",
            "seconds_since_last_tick", "last_tick_at", "expected_tick_period",
            "tick_stall_threshold", "session_id", "session_state",
            "timeout_streak_broken",
        }
        health = self._health(1.0)
        self.assertTrue(legacy <= set(health))
        self.assertTrue(added <= set(health))

    def test_stale_last_error_never_contradicts_healthy_true(self):
        """A five-minute-old timeout stays in `last_error` only, not in `reason`."""
        with mock.patch("time.monotonic", lambda: 0.0), \
                mock.patch("time.time", lambda: 100.0):
            carla_bridge.note_tick("s1", "running", 0.05)
            carla_bridge.record_rpc(False, RuntimeError("time-out of 300000ms"))
            carla_bridge.record_rpc(True)
            health = carla_bridge.rpc_health(connected=True)
        self.assertTrue(health["healthy"])
        self.assertIsNone(health["reason"])
        self.assertEqual(health["reasons"], [])
        self.assertIn("time-out of 300000ms", health["last_error"])

    # -- a streak that nothing can clear -----------------------------------
    def test_later_successful_probe_breaks_a_stale_timeout_streak(self):
        """A hang that kills the session must not leave /health red forever."""
        with mock.patch("time.monotonic", lambda: 0.0), \
                mock.patch("time.time", lambda: 100.0):
            carla_bridge.record_rpc(False, RuntimeError("time-out of 30000ms"))
        with mock.patch("time.monotonic", lambda: 100.0), \
                mock.patch("time.time", lambda: 200.0), \
                mock.patch.object(carla_bridge, "_status_at", 150.0), \
                mock.patch.object(carla_bridge, "_status",
                                  {"connected": True, "error": None}):
            health = carla_bridge.rpc_health(connected=True)
        self.assertTrue(health["healthy"])
        self.assertTrue(health["timeout_streak_broken"])
        self.assertEqual(health["consecutive_timeouts"], 1)  # legacy field untouched
        self.assertIsNone(health["reason"])

    def test_stale_probe_does_not_break_the_streak(self):
        """A probe older than the timeout is not evidence that the hang ended."""
        with mock.patch("time.monotonic", lambda: 0.0), \
                mock.patch("time.time", lambda: 100.0):
            carla_bridge.record_rpc(False, RuntimeError("time-out of 30000ms"))
        with mock.patch("time.monotonic", lambda: 100.0), \
                mock.patch.object(carla_bridge, "_status_at", 50.0), \
                mock.patch.object(carla_bridge, "_status",
                                  {"connected": True, "error": None}):
            health = carla_bridge.rpc_health(connected=True)
        self.assertFalse(health["healthy"])
        self.assertFalse(health["timeout_streak_broken"])
        self.assertIn("consecutive CARLA call", health["reason"])


if __name__ == "__main__":
    unittest.main()
