"""D3: what ``/health`` must say about the client the sessions borrow.

The reported failure: a backend whose long-lived ``carla.Client`` could no longer
read the world reported ``port_open=true, rpc_connected=true`` while three
consecutive ``preview_map`` calls timed out at 126 s / 30.4 s / 47 s, and a brand
new client in another process read the world in 0.0 s. Nothing in that answer
told an operator (or the panel) that anything was wrong, and nothing in the
backend threw the wedged client away.

The contract these tests pin:

* a wedged shared client turns ``carla.connected`` false -- the panel's chip is
  driven by that flag, so "connected" may only mean "it can read the world";
* the report carries the shared client's own last world query (result, age,
  duration, error) so a green chip is backed by evidence;
* probing it never blocks the request thread: the refresh happens off-thread;
* no client, no probe -- /health may not pay for a CARLA call it does not need.

Runs under stdlib unittest (pytest is not installed):

    python -m unittest discover -s tests -v
"""
import threading
import time
import unittest
from unittest import mock

from app import carla_bridge, main, session_runner


def _rpc_reset() -> None:
    with carla_bridge._rpc_lock:
        carla_bridge._rpc_state.update({
            "consecutive_timeouts": 0,
            "total_calls": 0,
            "total_timeouts": 0,
            "last_success_at": None,
            "last_timeout_at": None,
            "last_error": None,
        })


class HealthSharedClientTest(unittest.TestCase):
    def setUp(self):
        session_runner._shared_client = None
        session_runner._shared_client_generation = 0
        session_runner._shared_probe.update(
            generation=-1, handshake_ok=None, world_ok=None, error=None,
            duration_s=None, checked_at=0.0)
        _rpc_reset()
        self._patches = [
            mock.patch.object(carla_bridge, "health_status",
                              return_value={"connected": True, "port_open": True,
                                            "server_version": "1.0"}),
        ]
        for patch in self._patches:
            patch.start()

    def tearDown(self):
        for patch in reversed(self._patches):
            patch.stop()
        session_runner._shared_client = None
        _rpc_reset()


    def _wedge(self):
        """Pretend the borrowed client stopped answering the handshake.

        That is the observable D3 state: the RPC port is open, but a call on the
        cached client does not come back (in verification it kept answering an
        older client's handshake while a *new* client timed out on the world).
        """

        class Wedged:
            def set_timeout(self, seconds):
                pass

            def get_server_version(self):
                raise RuntimeError("time-out of 1500ms")

        client = Wedged()
        session_runner._shared_client = client
        session_runner._shared_client_generation = 7
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._client_still_connected(client)

    def test_a_wedged_shared_client_is_not_connected(self):
        self._wedge()
        body = main.health(force=False)
        self.assertIs(body["carla"]["connected"], False)
        self.assertIs(body["carla_rpc"]["connected"], False)
        self.assertIn("读不到世界", body["carla"]["shared_client_error"])
        shared = body["carla"]["shared_client"]
        self.assertIs(shared["handshake_ok"], False)
        self.assertIs(shared["world_ok"], False)
        self.assertIs(shared["usable"], False)
        self.assertIn("time-out", shared["error"] or "")
        self.assertIsNotNone(shared["duration_s"])

    def test_a_working_shared_client_stays_connected(self):
        class Live:
            def set_timeout(self, seconds):
                pass

            def get_server_version(self):
                return "1.0"

            def get_world(self):
                return self

        client = Live()
        session_runner._shared_client = client
        session_runner._shared_client_generation = 3
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            # A validated world query is what makes the borrowed client usable;
            # a handshake alone is not evidence (D3).
            session_runner._validate_client_world(client)
        body = main.health(force=False)
        self.assertIs(body["carla"]["connected"], True)
        shared = body["carla"]["shared_client"]
        self.assertIs(shared["world_ok"], True)
        self.assertIs(shared["usable"], True)
        self.assertTrue(shared["fresh"])
        self.assertNotIn("shared_client_error", body["carla"])

    def test_an_unconfirmed_bridge_cannot_advertise_a_usable_shared_client(self):
        """Live run v5: `connected=false` next to `shared_client.usable=true`.

        The borrowed client's handshake is answered from its cached version
        string, so during a suspension it still looks healthy while the bridge's
        own world query is what timed out. One answer, not two.
        """
        for patch in self._patches:
            patch.stop()
        self._patches = [mock.patch.object(
            carla_bridge, "health_status",
            return_value={"connected": False, "port_open": True,
                          "probe_timeout": True,
                          "error": "模拟器 1.5 秒内没有应答（世界查询未在预算内返回），无法确认连接"})]
        for patch in self._patches:
            patch.start()

        class Live:
            def set_timeout(self, seconds):
                pass

            def get_server_version(self):
                return "1.0"

            def get_world(self):
                return self

        client = Live()
        session_runner._shared_client = client
        session_runner._shared_client_generation = 9
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._validate_client_world(client)  # cached green
        body = main.health(force=False)
        self.assertIs(body["carla"]["connected"], False)
        shared = body["carla"]["shared_client"]
        self.assertIs(shared["usable"], False)
        self.assertIs(shared["world_ok"], False)
        self.assertIn("没有应答", shared["error"])

    def test_a_timeout_after_the_last_validation_makes_the_client_unusable(self):
        """Live run #3: a cached handshake said ok while every call timed out."""

        class Silent:
            def set_timeout(self, seconds):
                pass

            def get_server_version(self):
                return "1.0"  # answered from the client's cache, always

            def get_world(self):
                return self

        client = Silent()
        session_runner._shared_client = client
        session_runner._shared_client_generation = 5
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._validate_client_world(client)
        # A real call then timed out and nothing has succeeded since.
        carla_bridge.record_rpc(False, RuntimeError("time-out of 1500ms"))
        body = main.health(force=False)
        shared = body["carla"]["shared_client"]
        self.assertIs(shared["handshake_ok"], True)
        self.assertIs(shared["world_ok"], False)
        self.assertIs(shared["usable"], False)
        self.assertIn("超时", shared["error"])

    def test_no_shared_client_does_not_change_the_verdict(self):
        body = main.health(force=False)
        self.assertIs(body["carla"]["connected"], True)
        shared = body["carla"]["shared_client"]
        self.assertFalse(shared["present"])
        self.assertIsNone(shared["usable"])

    def test_the_probe_result_is_not_written_into_the_cached_status(self):
        """``health_status`` hands out its cached dict; /health must copy it."""
        cached = {"connected": True, "port_open": True}
        with mock.patch.object(carla_bridge, "health_status", return_value=cached):
            main.health(force=False)
        self.assertNotIn("shared_client", cached)
        self.assertIs(cached["connected"], True)


class StuckWorldQueryTest(unittest.TestCase):
    """A world query that just hangs is the D3 state: no error, no progress.

    Nothing raises, so the only way /health can tell is by noticing that the
    answer it is about to repeat is overdue. These two tests pin both halves: the
    shared-client report and the CARLA probe.
    """

    def setUp(self):
        self._saved = (carla_bridge._status, carla_bridge._status_at,
                       carla_bridge._probe_started_at,
                       session_runner._shared_probe_refreshing,
                       session_runner._shared_probe_started_at)
        carla_bridge._status = {"connected": True, "port_open": True,
                                "server_version": "1.0"}
        carla_bridge._status_at = time.time()
        session_runner._shared_client = None

    def tearDown(self):
        (carla_bridge._status, carla_bridge._status_at,
         carla_bridge._probe_started_at,
         session_runner._shared_probe_refreshing,
         session_runner._shared_probe_started_at) = self._saved
        session_runner._shared_client = None

    def test_a_probe_past_its_budget_does_not_repeat_connected(self):
        release = threading.Event()

        def hang():
            release.wait(5.0)
            return {"connected": True}

        with mock.patch.object(carla_bridge, "_probe", side_effect=hang):
            t0 = time.time()
            status = carla_bridge.status_bounded(0.2)
            elapsed = time.time() - t0
            release.set()
        self.assertLess(elapsed, 1.5, "status_bounded must not wait for the probe")
        self.assertIs(status["connected"], False)
        self.assertIs(status["probe_timeout"], True)
        self.assertIs(status["last_known_connected"], True)
        self.assertIn("没有应答", status["error"])

    def test_an_overdue_enclosing_probe_downgrades_the_cached_answer(self):
        # Hold the lock first, *then* backdate the probe: a probe thread left
        # over from the previous test clears _probe_started_at when it releases
        # the lock, and setting the stamp before acquiring would let that erase
        # the scenario this test is about.
        carla_bridge._probe_lock.acquire()
        try:
            carla_bridge._probe_started_at = time.time() - 10.0
            status = carla_bridge.status(force=True)
        finally:
            carla_bridge._probe_started_at = 0.0
            carla_bridge._probe_lock.release()
        self.assertIs(status["connected"], False)
        self.assertIs(status["probe_timeout"], True)

    def test_a_shared_probe_stuck_in_flight_reports_the_client_unusable(self):
        class Wedged:
            def set_timeout(self, seconds):
                pass

            def get_server_version(self):
                raise AssertionError("must not be called by /health")

            def get_world(self):
                raise AssertionError("must not be called by /health")

        session_runner._shared_client = Wedged()
        session_runner._shared_client_generation = 4
        session_runner._shared_probe.update(
            generation=4, handshake_ok=True, world_ok=True, error=None,
            duration_s=0.1, checked_at=time.time() - 30.0)
        session_runner._shared_probe_refreshing = True
        session_runner._shared_probe_started_at = time.time() - 6.0
        body = main.health(force=False)
        shared = body["carla"]["shared_client"]
        self.assertIs(shared["world_ok"], False)
        self.assertIs(shared["usable"], False)
        self.assertIs(shared["probing"], True)
        self.assertIn("卡死", shared["error"])
        self.assertIs(body["carla"]["connected"], False)
        self.assertIs(body["carla_rpc"]["connected"], False)


if __name__ == "__main__":
    unittest.main()
