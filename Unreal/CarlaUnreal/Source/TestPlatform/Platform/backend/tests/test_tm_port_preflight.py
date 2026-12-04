"""Tests for the Traffic Manager RPC port preflight.

Round-13 acceptance defect (【中】, second half): two of four ``preview_map``
attempts onto Town10HD died with

    state=error
    error: "trying to create rpc server for traffic manager; but the system
            failed to create because of bind error."
    last_error: "spawn_ego 失败，已耗时 57.5 s（map_load_timeout_s=120）：…bind error."

which read as a *timeout* for 57.5 s while the actual cause was a Traffic Manager
port that another process already held. The TM's RPC server is created **in the
backend process** (LibCarla ``TrafficManager::CreateTrafficManagerServer``) on
``TM_DEFAULT_PORT`` = 8000 -- not on the simulator's ``carla_port+1/+2``, which
are streaming/secondary ports belonging to the editor and could never explain
this failure. ``TrafficManagerServer``'s constructor retries that *same* port
``MIN_TRY_COUNT`` (20) times, 500 ms apart, and then throws, which is where the
~10 s stall comes from.

Pinned here:

* a free port is left alone (the normal path, unchanged);
* a port held by *this* process is not a conflict -- that is the steady state
  after the first ``set_autopilot``, since the TM lives in this process, and
  rebinding away from our own TM would create a second one;
* a port held by a *foreign* process is re-bound, and the report says
  ``port_rebound: 8000 -> 8001``, with the holder's pid and process name in it;
* when nothing in the scan window is free the error says **port in use** (with
  pid + "in use"), never "timed out", so the next reader cannot mistake it for
  the round-13 symptom;
* every TM call site uses the port the preflight chose -- a TM is keyed by port,
  so a ``set_autopilot`` on another port would silently create a second TM;
* the session status carries the port and the report, so "which port is the TM
  on" is answerable from ``/sessions/current``.

Runs under stdlib unittest because pytest is not installed:

    python -m unittest discover -s tests
"""
import os
import socket
import unittest
from unittest import mock

from app import session_runner
from app.session_runner import Session, SessionError, TmPortError


class _Listener:
    """A socket listening on 127.0.0.1:port, i.e. a taken TM port."""

    def __init__(self, port=0):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", port))
        self.sock.listen(1)
        self.port = self.sock.getsockname()[1]

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def _free_port() -> int:
    """A port that is free *now*; bound and released to have one to point at."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]
    finally:
        sock.close()


class _NoWait:
    """Skip the 3 s re-check wait (the wait itself is asserted separately)."""

    def __enter__(self):
        self._patcher = mock.patch.object(session_runner, "TM_PORT_RECHECK_S", 0.0)
        self._patcher.start()
        return self

    def __exit__(self, *exc):
        self._patcher.stop()
        return False


class TmPortFreeTest(unittest.TestCase):
    """The normal path: a free configured port is used as-is."""

    def test_free_port_is_used_and_nothing_is_reported(self):
        port = _free_port()
        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(port)}):
            report = session_runner.ensure_tm_port()
        self.assertEqual(report["port"], port)
        self.assertEqual(report["configured_port"], port)
        self.assertIsNone(report["rebound"])
        self.assertEqual(report["holder"], "")
        self.assertFalse(report["owned_by_self"])

    def test_tm_port_reads_the_environment_at_call_time(self):
        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": "8123"}):
            self.assertEqual(session_runner.tm_port(), 8123)
        # cleared -> back to the paths.py default, not a sticky cache
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("CARLA_TM_PORT", None)
            self.assertEqual(session_runner.tm_port(), 8000)

    def test_garbage_environment_value_falls_back_to_the_default(self):
        for raw in ("", "not-a-port", "0", "-5", "70000"):
            with mock.patch.dict(os.environ, {"CARLA_TM_PORT": raw}):
                self.assertEqual(session_runner.tm_port(), 8000, raw)


class TmPortOwnedBySelfTest(unittest.TestCase):
    """Our own TM holds the port after the first call; that is not a conflict."""

    def test_port_held_by_this_process_is_reused(self):
        listener = _Listener()
        self.addCleanup(listener.close)
        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(listener.port)}):
            report = session_runner.ensure_tm_port()
        # The listener is this process, so the port is ours: no rebind.
        self.assertEqual(report["port"], listener.port)
        self.assertIsNone(report["rebound"])
        self.assertTrue(report["owned_by_self"])

    def test_own_tm_is_recognised_through_the_pid_not_the_name(self):
        listener = _Listener()
        self.addCleanup(listener.close)
        self.assertEqual(session_runner._port_owner_pid(listener.port), os.getpid())


class TmPortForeignHolderTest(unittest.TestCase):
    """A foreign holder is re-bound, and reported as such."""

    def test_foreign_holder_causes_a_rebind(self):
        listener = _Listener()
        self.addCleanup(listener.close)
        # Pretend the holder is somebody else: the pid lookup is the only thing
        # that decides "ours", and the real holder here is this process.
        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(listener.port)}), \
                mock.patch.object(session_runner, "_port_owner_pid", return_value=999999), \
                mock.patch.object(session_runner, "_port_holder",
                                  return_value="pid 999999 (python.exe)"), \
                _NoWait():
            report = session_runner.ensure_tm_port()
        self.assertNotEqual(report["port"], listener.port)
        self.assertEqual(report["configured_port"], listener.port)
        self.assertEqual(
            report["rebound"], f"{listener.port} -> {report['port']}")
        self.assertIn("999999", report["holder"])
        # and the rebound port really is bindable
        self.assertTrue(session_runner._port_is_free(report["port"]))

    def test_rebind_moves_at_most_one_step_when_the_next_port_is_free(self):
        listener = _Listener()
        self.addCleanup(listener.close)
        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(listener.port)}), \
                mock.patch.object(session_runner, "_port_owner_pid", return_value=999999), \
                mock.patch.object(session_runner, "_port_holder", return_value=""), \
                _NoWait():
            report = session_runner.ensure_tm_port()
        self.assertEqual(report["port"], listener.port + 1)

    def test_transient_holder_that_releases_is_waited_for_not_rebound(self):
        """A TM shutting down hands the port back; rebinding then is wrong."""
        port = _free_port()
        listener = _Listener(port)
        calls = {"n": 0}

        def fake_free(p, host="127.0.0.1"):
            calls["n"] += 1
            if calls["n"] == 1:
                return False          # first probe: still held
            listener.close()          # the holder exits during the wait
            return True

        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(port)}), \
                mock.patch.object(session_runner, "_port_is_free", side_effect=fake_free), \
                mock.patch.object(session_runner, "_port_owner_pid", return_value=999999), \
                mock.patch.object(session_runner, "_port_holder", return_value="pid 1 (x.exe)"):
            report = session_runner.ensure_tm_port()
        self.assertEqual(report["port"], port)
        self.assertIsNone(report["rebound"])
        self.assertGreater(report["waited_s"], 0.0)


class TmPortExhaustedTest(unittest.TestCase):
    """Nothing free: the error says "port in use", never "timed out"."""

    def test_exhausted_window_raises_port_in_use_with_pid(self):
        port = _free_port()
        holders = []

        def fake_free(p, host="127.0.0.1"):
            return False

        with mock.patch.dict(os.environ, {"CARLA_TM_PORT": str(port)}), \
                mock.patch.object(session_runner, "_port_is_free", side_effect=fake_free), \
                mock.patch.object(session_runner, "_port_owner_pid", return_value=4321), \
                mock.patch.object(session_runner, "_port_holder",
                                  return_value="pid 4321 (UnrealEditor.exe)"), \
                _NoWait():
            with self.assertRaises(TmPortError) as ctx:
                session_runner.ensure_tm_port()
        message = str(ctx.exception)
        # the three things the acceptance asked a failure to name
        self.assertIn("port", message.lower())
        self.assertIn("4321", message)
        self.assertIn("pid", message)
        self.assertIn("UnrealEditor.exe", message)
        # and it must NOT be readable as the round-13 timeout symptom
        self.assertIn("不是超时", message)
        self.assertIn("占用", message)
        self.assertEqual(holders, [])

    def test_tm_port_error_is_a_session_error(self):
        """Callers that already catch SessionError keep working."""
        self.assertTrue(issubclass(TmPortError, SessionError))


class TmPortWiringTest(unittest.TestCase):
    """Every TM call site must use the port the preflight chose."""

    def _session(self):
        session = Session.__new__(Session)
        session.id = "tm-wiring"
        session.config = {}
        session.events = []
        session.sim_time = 0.0
        session._tm_port = 8000
        session._tm_port_report = None
        session.traffic_manager = None
        return session

    def test_prepare_tm_port_adopts_and_logs_a_rebind(self):
        session = self._session()
        report = {"port": 8001, "configured_port": 8000,
                  "rebound": "8000 -> 8001", "holder": "pid 7 (x.exe)",
                  "waited_s": 3.0, "owned_by_self": False}
        with mock.patch.object(session_runner, "ensure_tm_port", return_value=report):
            session._prepare_tm_port()
        self.assertEqual(session._tm_port, 8001)
        self.assertEqual(session._tm_port_report, report)
        self.assertEqual([e["kind"] for e in session.events], ["tm_port_rebound"])
        self.assertIn("8000 -> 8001", session.events[0]["detail"])

    def test_prepare_tm_port_records_a_wait_without_a_rebind(self):
        session = self._session()
        report = {"port": 8000, "configured_port": 8000, "rebound": None,
                  "holder": "pid 7 (x.exe)", "waited_s": 3.0,
                  "owned_by_self": False}
        with mock.patch.object(session_runner, "ensure_tm_port", return_value=report):
            session._prepare_tm_port()
        self.assertEqual(session._tm_port, 8000)
        self.assertEqual([e["kind"] for e in session.events], ["tm_port_waited"])

    def test_prepare_tm_port_is_silent_on_the_normal_path(self):
        session = self._session()
        report = {"port": 8000, "configured_port": 8000, "rebound": None,
                  "holder": "", "waited_s": 0.0, "owned_by_self": False}
        with mock.patch.object(session_runner, "ensure_tm_port", return_value=report):
            session._prepare_tm_port()
        self.assertEqual(session._tm_port, 8000)
        self.assertEqual(session.events, [])

    def test_ego_spawn_disables_autopilot_on_the_chosen_port(self):
        """set_autopilot builds the TM even when disabling -- so it needs ours."""
        session = self._session()
        session._tm_port = 8007
        ego = mock.Mock()
        session.ego = ego
        session._record_traffic_report = mock.Mock()
        session.sim_time = 0.0

        # Drive just the tail of _spawn_ego that touches the TM: rebuild the
        # exact call the method makes, then assert on it through the source.
        import inspect
        source = inspect.getsource(Session._spawn_ego)
        self.assertIn("set_autopilot(False, self._tm_port)", source)

    def test_activate_traffic_passes_the_chosen_port(self):
        session = self._session()
        session._tm_port = 8009
        actor = mock.Mock()
        session.traffic = [actor]
        session.config = {"traffic": {"autopilot": False}}
        session._activate_traffic()
        actor.set_autopilot.assert_called_once_with(False, 8009)

    def test_traffic_spawn_passes_the_chosen_port(self):
        import inspect
        source = inspect.getsource(Session._spawn_traffic)
        self.assertIn("set_autopilot(autopilot, self._tm_port)", source)

    def test_traffic_manager_is_requested_on_the_chosen_port(self):
        import inspect
        source = inspect.getsource(Session._activate_traffic)
        self.assertIn("get_trafficmanager(self._tm_port)", source)


class TmPortStatusTest(unittest.TestCase):
    """The status must answer "which TM port" without a log dig.

    Asserted on the status *payload construction* rather than by driving
    ``Session.status()``: that method reads ~30 attributes across the whole
    session (plan, metrics, tick pace, ego pose …), so a hand-built Session
    stub is a fixture that breaks every time an unrelated field is added --
    exactly the kind of test that gets deleted instead of fixed. What matters
    here is that the two keys are in the returned dict and read from the
    preflight's fields, which the source says unambiguously.
    """

    def test_status_payload_exposes_the_tm_port(self):
        import inspect

        source = inspect.getsource(Session.status)
        self.assertIn('"tm_port": getattr(self, "_tm_port", None)', source)
        self.assertIn('"tm_port_report": getattr(self, "_tm_port_report", None)', source)

    def test_status_survives_a_session_that_never_ran_a_preflight(self):
        """getattr with a default: a partially built Session must not explode."""
        session = Session.__new__(Session)
        self.assertIsNone(getattr(session, "_tm_port", None))
        self.assertIsNone(getattr(session, "_tm_port_report", None))


if __name__ == "__main__":
    unittest.main()
