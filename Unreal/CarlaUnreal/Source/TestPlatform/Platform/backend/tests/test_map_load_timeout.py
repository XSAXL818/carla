"""Tests for the map-load timeout, the load-failure summary, and the overview floor.

Round-13 acceptance defect (【中】): the panel's *first* ``preview_map`` on a cold
editor loaded Town10HD_Opt in 41.5 s (``LogLoad``) and the session landed in
``state=error`` with a bare ``time-out of 30000ms while waiting for the
simulator``. Two things were wrong and both are pinned here:

* the client timeout was a flat 30 s, held only across ``load_world`` itself and
  dropped back to 30 s while the simulator was still finishing the episode
  (lights, Traffic Manager, ``apply_settings``, the spawn batch) -- so a slow but
  healthy load failed. It is now ``map_load_timeout_s()``: 120 s by default,
  overridable through ``TESTPLATFORM_MAP_LOAD_TIMEOUT_S``, held for the whole
  load *and settle* window;
* the failure left only CARLA's own message, which cannot be told apart from a
  broken backend. ``/sessions/current`` now carries ``last_error`` with the step,
  the seconds spent and the ceiling that was in force, plus ``load_timing``.

It also pins the overview screen floor field (``racing_overview_floor_px``):
default 10 px, [0, 40], and the "what is actually drawn in the overview" number
being max(world width, floor) -- the same rule ARacingLineActor applies.

Runs under stdlib unittest because pytest is not installed:

    python -m unittest discover -s tests
"""
import asyncio
import os
import unittest
from unittest import mock

from fastapi import HTTPException

from app import main, session_runner
from app.session_runner import Session


class _FakeRequest:
    def __init__(self, payload):
        self._payload = payload

    async def json(self):
        return self._payload


class _NoSession:
    def current(self):
        return None


def _post(body, manager=None):
    saved = session_runner.manager
    if manager is not None:
        session_runner.manager = manager
    try:
        return asyncio.run(main.post_route_width(_FakeRequest(body)))
    finally:
        session_runner.manager = saved


def _get(manager=None):
    saved = session_runner.manager
    if manager is not None:
        session_runner.manager = manager
    try:
        return main.get_route_width()
    finally:
        session_runner.manager = saved


class _FakeClient:
    """Only ``set_timeout``; what the probes touch."""

    def __init__(self):
        self.timeout = None

    def set_timeout(self, seconds):
        self.timeout = float(seconds)


class _FakeGate:
    def __init__(self):
        self.released = []

    def reserve(self, map_name, owner):
        return "lease"

    def release(self, lease):
        self.released.append(lease)

    def busy_message(self, map_name):
        return "busy"


class LoadTimeoutConfigTest(unittest.TestCase):
    """The number itself: default, override, bounds, garbage."""

    def setUp(self):
        self._saved_env = os.environ.get(session_runner.MAP_LOAD_TIMEOUT_ENV)
        os.environ.pop(session_runner.MAP_LOAD_TIMEOUT_ENV, None)
        self._saved_now = session_runner._CLIENT_TIMEOUT_NOW
        session_runner._CLIENT_TIMEOUT_NOW = session_runner.CLIENT_TIMEOUT_S

    def tearDown(self):
        if self._saved_env is None:
            os.environ.pop(session_runner.MAP_LOAD_TIMEOUT_ENV, None)
        else:
            os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = self._saved_env
        session_runner._CLIENT_TIMEOUT_NOW = self._saved_now

    def test_default_is_120_seconds(self):
        # The number the acceptance asked for: a cold Town10HD_Opt load was
        # measured at 41.5 s, so 30 s was below the real cost and 120 s is above
        # it with room for a spinning disk.
        self.assertEqual(session_runner.MAP_LOAD_TIMEOUT_S, 120.0)
        self.assertEqual(session_runner.map_load_timeout_s(), 120.0)

    def test_steady_state_timeout_stays_30(self):
        # The load window must not become the tick loop's timeout: 30 s is what
        # notices a dead simulator quickly.
        self.assertEqual(session_runner.CLIENT_TIMEOUT_S, 30.0)

    def test_env_override_is_honoured(self):
        os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = "240"
        self.assertEqual(session_runner.map_load_timeout_s(), 240.0)

    def test_env_override_is_clamped_to_the_documented_range(self):
        low, high = session_runner.MAP_LOAD_TIMEOUT_RANGE
        os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = "5"
        self.assertEqual(session_runner.map_load_timeout_s(), low)
        os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = "100000"
        self.assertEqual(session_runner.map_load_timeout_s(), high)

    def test_garbage_override_falls_back_to_the_default(self):
        # A typo in an environment variable must not take the backend down.
        for raw in ("", "abc", "nan", "inf"):
            os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = raw
            self.assertEqual(session_runner.map_load_timeout_s(), 120.0, raw)

    def test_a_probe_cannot_shorten_an_active_load_window(self):
        # The lights/Traffic-Manager waits ride on the *shared* client's timeout.
        # A health probe borrowing that client with 1.5 s used to restore a
        # hard-coded 30 s, cutting an in-flight 120 s load window down to 30 s
        # mid-load -- which is where the `time-out of 1500ms` lights errors in
        # the acceptance log came from.
        client = _FakeClient()
        session_runner._set_client_timeout(client, session_runner.map_load_timeout_s())
        self.assertEqual(client.timeout, 120.0)
        client.set_timeout(1.5)                 # a probe's own short timeout
        session_runner._restore_client_timeout(client)
        self.assertEqual(client.timeout, 120.0)


class LoadFailureSummaryTest(unittest.TestCase):
    """A failed preview must say *where* and *how long*, not just "error"."""

    def setUp(self):
        self._saved_env = os.environ.get(session_runner.MAP_LOAD_TIMEOUT_ENV)
        os.environ.pop(session_runner.MAP_LOAD_TIMEOUT_ENV, None)
        self.gate = _FakeGate()

        self.session = Session.__new__(Session)
        self.session.id = "test-load"
        # map_name is a read-only property over the config (Session.map_name).
        self.session.config = {"map": "Town10HD", "route": {}}
        self.session.state = "created"
        self.session.error = None
        self.session.client = None
        self.session._closing = False
        self.session._reconfiguring = False
        self.session._load_lease = None
        self.session.last_error = None
        self.session.last_error_traceback = None
        self.session._load_timing = None
        self.session._resolve_route = lambda: []

    def tearDown(self):
        if self._saved_env is None:
            os.environ.pop(session_runner.MAP_LOAD_TIMEOUT_ENV, None)
        else:
            os.environ[session_runner.MAP_LOAD_TIMEOUT_ENV] = self._saved_env

    def _preview_with_failing_connect(self, exc, connect=None):
        if connect is not None:
            self.session._connect = connect
        else:
            def raising():
                raise exc
            self.session._connect = raising
        with mock.patch.object(session_runner, "world_load_gate", self.gate):
            with self.assertRaises(session_runner.SessionError):
                self.session.preview()

    def test_last_error_names_the_step_the_seconds_and_the_ceiling(self):
        self._preview_with_failing_connect(
            RuntimeError("time-out of 30000ms while waiting for the simulator"))
        self.assertEqual(self.session.state, "error")
        text = self.session.last_error
        # Which step: a bare CARLA timeout cannot say whether the map load, the
        # spawn or the settings were the slow part; the step name does.
        self.assertIn("connect", text)
        # How long, and against which ceiling.
        self.assertIn("已耗时", text)
        self.assertIn("map_load_timeout_s=120", text)
        # The original message is kept: it is what the CARLA client said.
        self.assertIn("time-out of 30000ms", text)
        # And the machine-readable pair the panel/acceptance can read.
        self.assertEqual(self.session._load_timing["step"], "connect")
        self.assertEqual(self.session._load_timing["timeout_s"], 120.0)
        self.assertGreaterEqual(self.session._load_timing["elapsed_s"], 0.0)
        # The world-load slot is always released, even on failure (D1).
        self.assertEqual(self.gate.released, ["lease"])

    def test_a_successful_load_leaves_the_client_on_the_steady_timeout(self):
        # The long window is for the load; the tick loop must not inherit it.
        client = _FakeClient()

        def ok_connect():
            self.session.client = client
            session_runner._set_client_timeout(
                client, session_runner.map_load_timeout_s())
            raise RuntimeError("stop here: the rest of the load is not this test's")

        self.session._connect = ok_connect
        self._preview_with_failing_connect(RuntimeError("unused"), connect=ok_connect)
        self.assertEqual(client.timeout, session_runner.CLIENT_TIMEOUT_S)

class OverviewFloorApiTest(unittest.TestCase):
    """`racing_overview_floor_px`: default, clamp, and what actually gets drawn."""

    def setUp(self):
        self._saved = dict(session_runner._ROUTE_WIDTH)
        self._saved_manager = session_runner.manager
        session_runner.manager = _NoSession()

    def tearDown(self):
        with session_runner._ROUTE_WIDTH_LOCK:
            session_runner._ROUTE_WIDTH.clear()
            session_runner._ROUTE_WIDTH.update(self._saved)
        session_runner.manager = self._saved_manager

    def test_default_is_10_px(self):
        doc = _get()
        self.assertEqual(doc["racing_overview_floor_px"], 10.0)

    def test_post_round_trips(self):
        doc = _post({"racing_overview_floor_px": 24})
        self.assertEqual(doc["racing_overview_floor_px"], 24.0)
        self.assertEqual(_get()["racing_overview_floor_px"], 24.0)

    def test_zero_disables_the_floor(self):
        doc = _post({"racing_overview_floor_px": 0})
        self.assertEqual(doc["racing_overview_floor_px"], 0.0)
        # 0 is legal: the band is then painted at the world width everywhere.
        # What is drawn in the overview is the world width, unchanged.
        self.assertAlmostEqual(doc["racing_drawn_overview_m"],
                               doc["racing_width_m"], places=2)

    def test_out_of_range_is_400(self):
        for value in (-1, 41, 1000):
            with self.assertRaises(HTTPException) as caught:
                _post({"racing_overview_floor_px": value})
            self.assertEqual(caught.exception.status_code, 400)

    def test_drawn_width_is_the_wider_of_world_and_floor(self):
        # Same rule as ARacingLineActor::GetEffectiveWidthCm.
        doc = _post({"racing_width_m": 3.5, "racing_overview_floor_px": 10})
        floor_m = doc["derived"]["racing_overview_floor_m"]
        self.assertGreater(floor_m, 3.5)     # 10 px at 676 m is ~4.2 m
        # Two independently rounded numbers (3 dp vs 2 dp), so compare with the
        # rounding error allowed rather than to the last digit.
        self.assertAlmostEqual(doc["racing_drawn_overview_m"], floor_m, delta=0.01)
        # Raising the world width past the floor wins again.
        wide = _post({"racing_width_m": 12.0, "racing_overview_floor_px": 10})
        self.assertAlmostEqual(wide["racing_drawn_overview_m"], 12.0, places=3)


if __name__ == "__main__":
    unittest.main()
