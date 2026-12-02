"""Regression tests for "the backend starts before CARLA does".

The reported failure: the panel's 「启动后端」 card said the backend had not
answered within its window while the terminal showed a healthy uvicorn. Two
independent causes, both pinned here:

* the process's first CARLA handshake was allowed to block uvicorn's startup
  for as long as the simulator took. ``/health`` therefore did not exist yet
  when the panel gave up, even though the server was alive;
* nothing retried the handshake afterwards, so a backend that came up with
  CARLA closed stayed ``carla.connected == false`` until it was restarted.

The contract these tests enforce:

* a probe can never hold ``/health``: whoever is already probing owns the
  answer and a second caller gets the cached one immediately;
* ``status_bounded`` returns within its budget whatever the simulator does,
  and reports ``pending`` instead of inventing an error;
* an offline preflight is not a startup failure, even when the probe is slow;
* the watchdog retries the handshake on its own (throttled), so a simulator
  started later turns ``connected`` true without restarting anything.

Runs under stdlib unittest (the other suites do) and under pytest:

    python -m unittest discover -s tests -v
    python -m pytest tests/ -q
"""
import threading
import time
import unittest
from unittest import mock

from app import carla_bridge, preflight


def _offline() -> dict:
    return {"connected": False, "host": "127.0.0.1", "port": 2000,
            "client_version": "1.0", "client_package_version": "1.0",
            "error": "time-out of 1000ms while waiting for the simulator"}


def _online() -> dict:
    return {"connected": True, "host": "127.0.0.1", "port": 2000,
            "client_version": "1.0", "client_package_version": "1.0",
            "server_version": "1.0-test", "version_compatible": True,
            "version_error": None}


class SlowProbeTest(unittest.TestCase):
    """A wedged simulator must not become a wedged backend."""

    def setUp(self):
        carla_bridge.reset()

    def tearDown(self):
        carla_bridge.reset()

    def test_status_bounded_returns_inside_its_budget(self):
        release = threading.Event()

        def slow_probe():
            release.wait(10.0)
            return _offline()

        with mock.patch.object(carla_bridge, "_probe", slow_probe):
            started = time.time()
            status = carla_bridge.status_bounded(0.2)
            elapsed = time.time() - started
        release.set()

        self.assertLess(elapsed, 0.9,
                        f"status_bounded blocked for {elapsed:.2f} s")
        self.assertFalse(status["connected"])
        self.assertTrue(status.get("pending"),
                        "an unfinished probe must report pending")
        # D3 changed what the timeout may say. It used to keep the previous
        # "connected" and no error, which is what let /health stay green while
        # every preview timed out. An unfinished probe is now an explicit "could
        # not confirm" with a readable reason.
        self.assertTrue(status.get("probe_timeout"))
        self.assertIn("没有应答", status.get("error") or "")

    def test_second_caller_does_not_queue_behind_a_probe(self):
        """The whole point: /health answers while a probe is stuck."""
        release = threading.Event()
        calls = []

        def slow_probe():
            calls.append(1)
            release.wait(10.0)
            return _offline()

        with mock.patch.object(carla_bridge, "_probe", slow_probe):
            first = threading.Thread(target=carla_bridge.status, args=(True,),
                                     daemon=True)
            first.start()
            for _ in range(100):        # wait until the probe owns the lock
                if calls:
                    break
                time.sleep(0.01)
            started = time.time()
            cached = carla_bridge.status(force=True)
            elapsed = time.time() - started
        release.set()
        first.join(5.0)

        self.assertLess(elapsed, 0.5,
                        f"a second probe waited {elapsed:.2f} s on the first")
        self.assertFalse(cached["connected"])
        self.assertEqual(len(calls), 1, "two probes ran against one simulator")


class WatchdogTest(unittest.TestCase):
    """Start the backend first, then CARLA: the connection appears by itself."""

    def setUp(self):
        carla_bridge.reset()
        carla_bridge._watch_state["last_probe_at"] = 0.0
        carla_bridge._watch_state["ticks"] = 0
        # A previous test's probe thread may still be finishing; a tick cannot
        # probe while someone else holds the lock, which is correct behaviour but
        # would make the counts below depend on timing.
        deadline = time.time() + 5.0
        while time.time() < deadline:
            if carla_bridge._probe_lock.acquire(blocking=False):
                carla_bridge._probe_lock.release()
                break
            time.sleep(0.01)

    def tearDown(self):
        carla_bridge.reset()
        carla_bridge._watch_state["last_probe_at"] = 0.0

    def test_tick_with_a_closed_port_never_probes(self):
        probe = mock.Mock(side_effect=AssertionError("probed"))
        # The tick must not probe at all...
        with mock.patch.object(carla_bridge, "port_open", lambda *a, **k: False), \
             mock.patch.object(carla_bridge, "_probe", probe):
            carla_bridge._watch_tick()
            self.assertEqual(probe.call_count, 0, "the tick probed a closed port")
        # ...and the answer must not depend on whether a real CARLA happens to be
        # running on this machine. Keep the port closed while asking, so the real
        # _probe() (not a mock) takes its "not running" branch and returns before
        # opening a socket; otherwise this test fails on every dev box that has
        # CARLA up, which reads as a product regression.
        with mock.patch.object(carla_bridge, "port_open", lambda *a, **k: False):
            self.assertEqual(carla_bridge.status(force=True)["connected"], False)

    def test_simulator_appearing_later_turns_connected_on(self):
        # CARLA starts after the backend: the port opens, the handshake works.
        with mock.patch.object(carla_bridge, "port_open", lambda *a, **k: True), \
             mock.patch.object(carla_bridge, "_probe", lambda: _online()):
            carla_bridge._watch_tick()

        self.assertTrue(carla_bridge.status()["connected"],
                        "the watcher must publish the connection it found")
        self.assertLessEqual(carla_bridge.WATCH_PROBE_INTERVAL_S, 5.0,
                             "recovery has to land inside the panel's window")

    def test_full_probes_are_throttled(self):
        """At most one handshake per interval while the port stays open."""
        probe = mock.Mock(return_value=_offline())
        with mock.patch.object(carla_bridge, "port_open", lambda *a, **k: True), \
             mock.patch.object(carla_bridge, "_probe", probe), \
             mock.patch.object(carla_bridge.time, "sleep", lambda s: None):
            carla_bridge._watch_tick()
            carla_bridge._watch_tick()
            carla_bridge._watch_tick()

        self.assertEqual(probe.call_count, 1,
                         f"probed {probe.call_count} times inside one interval")

    def test_watcher_thread_starts_once(self):
        carla_bridge._watch_started = False
        try:
            self.assertTrue(carla_bridge.start_watcher())
            self.assertFalse(carla_bridge.start_watcher())
            self.assertTrue(carla_bridge.watcher_running())
        finally:
            carla_bridge._watch_started = False


class PreflightIsNotABackendFailureTest(unittest.TestCase):
    """A closed simulator is not an error, and a slow one is not an error either."""

    def setUp(self):
        preflight._ran_status = None
        preflight._ran_at = 0.0
        carla_bridge.reset()

    def tearDown(self):
        preflight._ran_status = None
        preflight._ran_at = 0.0
        carla_bridge.reset()

    def test_startup_budget_is_under_two_seconds(self):
        self.assertLessEqual(preflight.STARTUP_PROBE_BUDGET_S, 2.0)

    def test_pending_probe_is_not_a_preflight_error(self):
        pending = dict(_offline(), pending=True, error=None)
        with mock.patch.object(carla_bridge, "status_bounded",
                               return_value=pending), \
             mock.patch.object(preflight, "_port_open", lambda *a, **k: True):
            status = preflight.check_carla_compatibility()

        self.assertFalse(status["connected"])
        self.assertTrue(status["pending"])

    def test_slow_first_probe_still_lets_startup_finish(self):
        release = threading.Event()

        def slow_probe():
            release.wait(10.0)
            return _offline()

        with mock.patch.object(carla_bridge, "_probe", slow_probe), \
             mock.patch.object(carla_bridge, "port_open", lambda *a, **k: False):
            started = time.time()
            status = preflight.check_carla_compatibility()
            elapsed = time.time() - started
        release.set()

        self.assertLess(elapsed, preflight.STARTUP_PROBE_BUDGET_S + 0.9,
                        f"startup was held for {elapsed:.2f} s by the probe")
        self.assertFalse(status["connected"])

    def test_second_preflight_does_not_probe_again(self):
        probe = mock.Mock(return_value=_offline())
        with mock.patch.object(carla_bridge, "_probe", probe), \
             mock.patch.object(carla_bridge, "port_open", lambda *a, **k: False):
            preflight.run_preflight(verbose=False)
            preflight.run_preflight(verbose=False)

        self.assertEqual(probe.call_count, 1,
                         "run.py and the startup hook probed the simulator twice")

    def test_incompatible_reachable_server_still_fails_startup(self):
        bad = dict(_online(), version_compatible=False,
                   version_error="CARLA 客户端与模拟器主版本不一致")
        with mock.patch.object(carla_bridge, "status_bounded", return_value=bad):
            with self.assertRaises(preflight.PreflightError):
                preflight.check_carla_compatibility()


if __name__ == "__main__":
    unittest.main()
