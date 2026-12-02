"""Regression tests for the shared CARLA client healing a dead editor.

The reported failure: after the editor was killed (and restarted) the backend
kept the ``carla.Client`` it had built against the dead process. Every later
``preview_map`` then waited out the 300 s ``load_world`` timeout even though a
brand-new client connected to the same port in ~3 s. ``_acquire_client`` used
to create the singleton once and never revisit it.

Then a second, subtler failure (D3): the same backend kept a client whose world
stream was wedged. ``get_server_version()`` still answered -- "time-out" was
never seen -- so the liveness probe called the client healthy while every
``load_world`` timed out (126 s / 30 s / 47 s in a row) and a brand-new client in
another process read the world in 0.0 s. ``/health`` reported
``port_open=true, rpc_connected=true`` the whole time.

The D3 probe had to be redesigned after live verification, because two of the
"obvious" checks turned out to be free of cost *and* free of evidence:

* ``get_world()`` on an established client is a cached proxy
  (``Simulator::GetReadyCurrentEpisode`` only acts when ``_episode == nullptr``),
  so it answers instantly on a wedged client;
* ``world.get_actors()`` does reach the server, but a CARLA call holds the GIL
  for its whole timeout, and on a suspended editor the call did not come back at
  all -- the probe froze the backend for ~15 s stretches and turned a recoverable
  backend into an unreachable one.

So the contract these tests pin is:

* a closed RPC port drops the client without making a CARLA call;
* reuse costs one ``get_server_version()`` handshake and nothing that can hang;
* the cached client is replaced when a CARLA call timed out within
  ``_STALE_CLIENT_TIMEOUT_WINDOW_S`` -- the evidence a wedged client leaves
  behind -- and is reused when that timeout is old;
* a *freshly built* client is asked for the world before it is handed out, so a
  wedged simulator becomes a readable error instead of a 300 s load;
* every probe restores the 30 s timeout sessions expect;
* a replacement is rate-limited, so an editor crash loop cannot make the backend
  reconnect once per request;
* once the editor is back, the very next call creates a working client without a
  backend restart;
* ``/health`` reports the borrowed client's handshake and world verdict
  separately, and calls it unusable as soon as either is known bad.

Runs under stdlib unittest because pytest is not installed in this environment:

    python -m unittest discover -s tests -v
"""
import time
import unittest
from unittest import mock

from app import carla_bridge, session_runner


class FakeWorld:
    """Stand-in returned by ``FakeClient.get_world``."""

    def __init__(self, client):
        self.client = client

    def get_actors(self):  # pragma: no cover - no probe may need this any more
        return list(range(3))


class FakeClient:
    """Minimal stand-in for ``carla.Client`` used by the probe/rebuild path."""

    def __init__(self, name, world_error=None, handshake_error=None):
        self.name = name
        self.world_error = world_error
        self.handshake_error = handshake_error
        self.timeouts = []
        self.world_calls = 0
        self.handshakes = 0

    def set_timeout(self, seconds):
        self.timeouts.append(seconds)

    def get_server_version(self):
        self.handshakes += 1
        if self.handshake_error:
            raise RuntimeError(self.handshake_error)
        return "0.9.15"

    def get_world(self):
        self.world_calls += 1
        if self.world_error:
            raise RuntimeError(self.world_error)
        return FakeWorld(self)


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


class SharedClientRecoveryTest(unittest.TestCase):
    def setUp(self):
        session_runner._shared_client = None
        session_runner._last_client_rebuild = 0.0
        session_runner._shared_client_generation = 0
        session_runner._shared_probe.update(
            generation=-1, handshake_ok=None, world_ok=None, error=None,
            duration_s=None, checked_at=0.0)
        session_runner._shared_probe_started_at = 0.0
        session_runner._shared_probe_refreshing = False
        _rpc_reset()

    def tearDown(self):
        session_runner._shared_client = None
        session_runner._last_client_rebuild = 0.0
        _rpc_reset()

    def test_closed_port_drops_client_without_a_carla_call(self):
        stale = FakeClient("stale")
        session_runner._shared_client = stale
        with mock.patch.object(carla_bridge, "port_open", return_value=False), \
                mock.patch.object(session_runner, "_carla") as carla:
            with self.assertRaises(session_runner.SessionError):
                session_runner._acquire_client()
            carla.Client.assert_not_called()
        self.assertIsNone(session_runner._shared_client)
        # The port check comes before any CARLA call, so no timeout was even set.
        self.assertEqual(stale.timeouts, [])
        self.assertEqual(stale.handshakes, 0)
        self.assertEqual(stale.world_calls, 0)

    def test_healthy_client_is_reused_after_one_handshake(self):
        live = FakeClient("live")
        session_runner._shared_client = live
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            got = session_runner._acquire_client()
            carla.Client.assert_not_called()
        self.assertIs(got, live)
        # One short handshake, then the 30 s every session expects back.
        self.assertEqual(live.timeouts, [session_runner._CLIENT_PROBE_TIMEOUT_S, 30.0])
        self.assertEqual(live.handshakes, 1)
        # Reuse never issues a world query: on an established client that is a
        # cached proxy (no evidence), so it is not worth the risk.
        self.assertEqual(live.world_calls, 0)

    def test_dead_socket_on_open_port_is_replaced(self):
        stale = FakeClient("stale", handshake_error="time-out of 2000ms")
        fresh = FakeClient("fresh")
        session_runner._shared_client = stale
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            carla.return_value.Client.return_value = fresh
            got = session_runner._acquire_client()
        self.assertIs(got, fresh)
        self.assertIs(session_runner._shared_client, fresh)
        # The failed handshake borrowed a short timeout and gave 30 s back.
        self.assertEqual(stale.timeouts, [session_runner._CLIENT_PROBE_TIMEOUT_S, 30.0])
        # The replacement is validated before it is handed out (30 s it will
        # serve with, the short world query, then 30 s again).
        self.assertEqual(
            fresh.timeouts,
            [30.0, session_runner._CLIENT_PROBE_TIMEOUT_S, 30.0])
        self.assertEqual(fresh.world_calls, 1)

    def test_recent_timeout_replaces_a_client_that_still_answers(self):
        """D3: the handshake said fine while every real call timed out.

        The timeout recorded by ``record_rpc`` is the evidence, so the cached
        client is replaced without even poking it (a poke could hang).
        """
        wedged = FakeClient("wedged")
        fresh = FakeClient("fresh")
        session_runner._shared_client = wedged
        carla_bridge.record_rpc(False, RuntimeError("time-out of 300000ms"))
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            carla.return_value.Client.return_value = fresh
            got = session_runner._acquire_client()
        self.assertIs(got, fresh)
        self.assertEqual(wedged.handshakes, 0)
        self.assertEqual(wedged.timeouts, [])

    def test_an_old_timeout_does_not_force_a_rebuild(self):
        live = FakeClient("live")
        session_runner._shared_client = live
        carla_bridge.record_rpc(False, RuntimeError("time-out of 2000ms"))
        with carla_bridge._rpc_lock:
            carla_bridge._rpc_state["last_timeout_at"] = (
                time.time() - session_runner._STALE_CLIENT_TIMEOUT_WINDOW_S - 5.0)
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            got = session_runner._acquire_client()
            carla.Client.assert_not_called()
        self.assertIs(got, live)

    def test_fresh_client_that_cannot_read_the_world_is_refused(self):
        """A rebuild must not hand out a client that cannot answer a world query."""
        wedged = FakeClient("wedged", world_error="time-out of 2000ms")
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            carla.return_value.Client.return_value = wedged
            with self.assertRaises(session_runner.SessionError) as caught:
                session_runner._acquire_client()
        self.assertIn("读不到世界", str(caught.exception))
        self.assertIsNone(session_runner._shared_client)
        self.assertEqual(wedged.timeouts, [30.0, session_runner._CLIENT_PROBE_TIMEOUT_S, 30.0])

    def test_rebuild_is_rate_limited(self):
        stale = FakeClient("stale", handshake_error="time-out of 2000ms")
        session_runner._shared_client = stale
        session_runner._last_client_rebuild = time.monotonic()
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            with self.assertRaises(session_runner.SessionError) as caught:
                session_runner._acquire_client()
            carla.Client.assert_not_called()
        self.assertIn("稍后重试", str(caught.exception))
        self.assertIsNone(session_runner._shared_client)

    def test_next_call_after_editor_returns_builds_a_client(self):
        """The self-heal end state: no backend restart, just the next request."""
        session_runner._shared_client = FakeClient("stale", handshake_error="dead")
        with mock.patch.object(carla_bridge, "port_open", return_value=False):
            with self.assertRaises(session_runner.SessionError):
                session_runner._acquire_client()
        self.assertIsNone(session_runner._shared_client)

        fresh = FakeClient("fresh")
        with mock.patch.object(carla_bridge, "port_open", return_value=True), \
                mock.patch.object(session_runner, "_carla") as carla:
            carla.return_value.Client.return_value = fresh
            got = session_runner._acquire_client()
        self.assertIs(got, fresh)

    def test_replacing_the_client_invalidates_old_probe_results(self):
        live = FakeClient("live")
        session_runner._shared_client = live
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._client_still_connected(live)
        session_runner._replace_shared_client(None)
        report = session_runner.shared_client_health()
        self.assertIsNone(report["handshake_ok"])
        self.assertIsNone(report["usable"])

    def test_shared_client_health_reports_a_world_failure(self):
        wedged = FakeClient("wedged", world_error="time-out of 2000ms")
        session_runner._shared_client = wedged
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._validate_client_world(wedged)
        report = session_runner.shared_client_health()
        self.assertTrue(report["present"])
        self.assertIs(report["world_ok"], False)
        self.assertIs(report["usable"], False)
        self.assertIn("time-out", report["error"] or "")
        self.assertTrue(report["fresh"])

    def test_shared_client_health_reports_a_working_client(self):
        live = FakeClient("live")
        session_runner._shared_client = live
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._validate_client_world(live)
        report = session_runner.shared_client_health()
        self.assertIs(report["handshake_ok"], True)
        self.assertIs(report["world_ok"], True)
        self.assertIs(report["usable"], True)
        self.assertTrue(report["fresh"])

    def test_shared_client_health_is_cheap_and_never_blocks(self):
        """No client, no probe: /health may not pay for a CARLA call."""
        started = time.monotonic()
        report = session_runner.shared_client_health()
        self.assertLess(time.monotonic() - started, 0.5)
        self.assertFalse(report["present"])
        self.assertIsNone(report["usable"])

    def test_a_failed_handshake_makes_the_client_unusable(self):
        """What live run #3 got wrong: the wedge only showed in the handshake."""
        live = FakeClient("wedge", handshake_error="RPC call failed: time-out")
        session_runner._shared_client = live
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            session_runner._refresh_shared_probe()
        report = session_runner.shared_client_health()
        self.assertIs(report["handshake_ok"], False)
        self.assertIs(report["usable"], False)
        self.assertIn("time-out", report["error"] or "")

    def test_stale_probe_is_refreshed_off_the_request_thread(self):
        live = FakeClient("live")
        session_runner._shared_client = live
        # A result from an older client must not be read as evidence about this
        # one, and the refresh has to happen in the background.
        with mock.patch.object(carla_bridge, "port_open", return_value=True):
            report = session_runner.shared_client_health()
        self.assertFalse(report["fresh"])
        deadline = time.monotonic() + 5.0
        while (time.monotonic() < deadline
               and session_runner._shared_probe["handshake_ok"] is None):
            time.sleep(0.02)
        self.assertIs(session_runner._shared_probe["handshake_ok"], True)
        self.assertGreaterEqual(live.handshakes, 1)


if __name__ == "__main__":
    unittest.main()
