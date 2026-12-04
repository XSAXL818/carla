"""Tests for the third route renderer ("racing") and its world width.

`renderer` used to be two-valued (``mesh`` / ``debug``). It is three-valued now
-- ``racing`` adds ARacingLineActor, which paints the T-008 material
(/Game/PathLine) instead of ARouteHintActor's hint band -- and that renderer
needs a width that means something different from the other two:

* ``follow_px`` / ``overview_px`` / ``lane_ratio`` describe the *hint band's*
  on-screen width (a pixel target at the camera, or a fraction of the lane);
* ``racing_width_m`` is a physical band on the road, in metres, independent of
  where the camera is.

What these tests pin:

* the field exists, defaults to 3.5 m, and shows up in both /route/width and
  /sessions/current's route block (the two documents the module reads);
* it is accepted and round-trips, and its bounds [0.5, 20.0] m are the *only*
  clamp (out of range / non-numeric / bool / NaN are Chinese 400s);
* setting it does not disturb the hint's px/ratio fields or the renderer;
* all three renderers validate, an unknown one is a 400 whose message lists the
  accepted set (so adding a renderer cannot leave a stale "mesh 或 debug" text);
* "racing" keeps the pac-man cut, "debug" still drops it.

Runs under stdlib unittest because pytest is not installed:

    python -m unittest discover -s tests
"""
import asyncio
import unittest

from fastapi import HTTPException

from app import main, session_runner
from app.session_runner import Session

with session_runner._ROUTE_WIDTH_LOCK:
    # The documented defaults as they are at import (every test module is
    # imported before any test runs), so a test can put the config back exactly.
    _DEFAULT_WIDTH = dict(session_runner._ROUTE_WIDTH)

_RENDERERS = ("mesh", "racing", "debug")


class _NoSession:
    def current(self):
        return None


class _FakeRequest:
    """Only the one attribute the POST handler uses."""

    def __init__(self, payload):
        self._payload = payload

    async def json(self):
        return self._payload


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


def _status_session():
    """A Session that can answer ``status()``: exactly the fields it reads.

    Only the route block is under test here, but status() builds the whole
    document at once, so the fixture has to satisfy all of it.
    """
    session = Session.__new__(Session)
    session.id = "20261203-racing"
    session.state = "preview"
    session.error = None
    session.tick = 0
    session.sim_time = 0.0
    session.traffic = []
    session._traffic_report = []
    session.walkers = []
    session.show_route = True
    session._route_points = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0)]
    session._route_draw_error = None
    session._plan = []
    session._plan_stats = {}
    session.route_waypoints = []
    session.spawn_pose = None
    session.preview_degraded = False
    session.run_degraded = False
    session.config = {"map": "Town10HD", "algorithm": {"id": "carla.behavior"}}
    session.sync_lost = False
    session.sync_lost_detail = None
    session.sync_reasserts = 0
    session.preview_camera = {}
    session._fixed_delta = None
    session.output_dir = ""
    session.stop_reason = None
    session.max_duration_s = None
    session._arrival_stop_s = None
    session._arrived_reported = False
    session.events = []
    session._ego_pose = lambda: None
    session.follow_camera = lambda ego=None: None
    session.measured_tick_hz = lambda: None
    session._target_pace_hz = lambda: 20.0
    session.actual_tick_interval_seconds = lambda: None
    return session


class _OneSession:
    def __init__(self, session):
        self._session = session

    def current(self):
        return self._session


class RacingRendererTest(unittest.TestCase):
    def setUp(self):
        with session_runner._ROUTE_WIDTH_LOCK:
            session_runner._ROUTE_WIDTH.update(_DEFAULT_WIDTH)
        self._saved_manager = session_runner.manager
        session_runner.manager = _NoSession()

    def tearDown(self):
        with session_runner._ROUTE_WIDTH_LOCK:
            session_runner._ROUTE_WIDTH.update(_DEFAULT_WIDTH)
        session_runner.manager = self._saved_manager

    def _assert_400(self, body):
        with self.assertRaises(HTTPException) as ctx:
            _post(body)
        self.assertEqual(ctx.exception.status_code, 400)
        detail = ctx.exception.detail
        self.assertIsInstance(detail, str)
        self.assertTrue(any("\u4e00" <= ch <= "\u9fff" for ch in detail),
                        f"detail 应是中文文案：{detail!r}")
        return detail

    # -- 1. the field exists and defaults to 3.5 m -------------------------
    def test_default_racing_width_is_three_point_five_metres(self):
        self.assertAlmostEqual(_DEFAULT_WIDTH["racing_width_m"], 3.5, places=6)
        self.assertEqual(_DEFAULT_WIDTH["renderer"], "mesh")
        doc = _get()
        self.assertAlmostEqual(doc["racing_width_m"], 3.5, places=2)
        self.assertEqual(doc["renderer"], "mesh")

    def test_sessions_current_route_block_carries_racing_width(self):
        session = _status_session()
        route = session.status()["route"]
        self.assertIn("racing_width_m", route)
        self.assertAlmostEqual(route["racing_width_m"], 3.5, places=6)

    def test_sessions_current_route_block_reports_the_live_value(self):
        _post({"racing_width_m": 5.0})
        route = _status_session().status()["route"]
        self.assertAlmostEqual(route["racing_width_m"], 5.0, places=6)

    # -- 2. bounds are the only clamp --------------------------------------
    def test_racing_width_out_of_range_is_400(self):
        self._assert_400({"racing_width_m": 0.4})
        self._assert_400({"racing_width_m": 20.5})
        self._assert_400({"racing_width_m": 0})
        self._assert_400({"racing_width_m": -3.5})

    def test_racing_width_non_numeric_or_non_finite_is_400(self):
        self._assert_400({"racing_width_m": "3.5"})
        self._assert_400({"racing_width_m": None})
        self._assert_400({"racing_width_m": True})          # bool is an int
        self._assert_400({"racing_width_m": float("nan")})
        self._assert_400({"racing_width_m": float("inf")})

    def test_racing_width_bounds_are_inclusive(self):
        self.assertAlmostEqual(_post({"racing_width_m": 0.5})["racing_width_m"], 0.5, places=6)
        self.assertAlmostEqual(_post({"racing_width_m": 20.0})["racing_width_m"], 20.0, places=6)

    # -- 3. round-trip and isolation from the hint's own width -------------
    def test_racing_width_round_trips(self):
        posted = _post({"racing_width_m": 4.25})
        self.assertAlmostEqual(posted["racing_width_m"], 4.25, places=6)
        self.assertAlmostEqual(_get()["racing_width_m"], 4.25, places=6)

    def test_racing_width_does_not_touch_the_hint_width_or_renderer(self):
        before = _get()
        after = _post({"racing_width_m": 6.0})
        self.assertAlmostEqual(after["follow_px"], before["follow_px"], places=6)
        self.assertAlmostEqual(after["overview_px"], before["overview_px"], places=6)
        self.assertAlmostEqual(after["lane_ratio"], before["lane_ratio"], places=6)
        self.assertEqual(after["mode"], before["mode"])
        self.assertEqual(after["renderer"], before["renderer"])

    def test_invalid_racing_width_leaves_the_config_untouched(self):
        before = session_runner._route_width_snapshot()
        with self.assertRaises(HTTPException):
            _post({"racing_width_m": 99.0, "renderer": "racing"})
        self.assertEqual(session_runner._route_width_snapshot(), before)

    # -- 4. three renderers ------------------------------------------------
    def test_all_three_renderers_are_accepted(self):
        for renderer in _RENDERERS:
            doc = _post({"renderer": renderer})
            self.assertEqual(doc["renderer"], renderer)
            self.assertEqual(_get()["renderer"], renderer)

    def test_unknown_renderer_is_400_and_lists_every_accepted_value(self):
        detail = self._assert_400({"renderer": "spline"})
        for renderer in _RENDERERS:
            self.assertIn(renderer, detail)
        # The stale hardcoded pair must be gone: the message is built from the
        # tuple the backend validates against.
        self.assertNotIn("mesh 或 debug", detail)

    def test_racing_keeps_pacman_and_debug_drops_it(self):
        for renderer, expected in (("mesh", True), ("racing", True), ("debug", False)):
            _post({"renderer": renderer})
            route = _status_session().status()["route"]
            self.assertEqual(route["renderer"], renderer)
            self.assertEqual(route["pacman"], expected,
                             f"renderer={renderer} pacman={route['pacman']}")

    def test_racing_width_survives_a_renderer_switch(self):
        _post({"racing_width_m": 3.75})
        _post({"renderer": "racing"})
        doc = _get()
        self.assertEqual(doc["renderer"], "racing")
        self.assertAlmostEqual(doc["racing_width_m"], 3.75, places=6)

    # -- 5. racing_width_m is the authority (the shipped-default bug) ------
    # The racing renderer used to read the shared `mode` (default lane_ratio),
    # which made racing_width_m inert: POST {"racing_width_m": 7.0} answered
    # 200 and the band stayed 0.98 m. These pin the fixed contract.
    def test_default_racing_width_mode_is_the_world_size(self):
        self.assertEqual(_DEFAULT_WIDTH["racing_width_mode"], "racing_width")
        doc = _get()
        self.assertEqual(doc["racing_width_mode"], "racing_width")
        self.assertEqual(doc["width_source"], "racing_width_m")
        self.assertIn("racing_width_m", doc["width_source_label"])
        self.assertAlmostEqual(doc["racing_width_cm"], 350.0, places=1)

    def test_post_racing_width_without_mode_is_the_world_width(self):
        doc = _post({"racing_width_m": 7.0})
        self.assertEqual(doc["width_source"], "racing_width_m")
        self.assertAlmostEqual(doc["racing_width_cm"], 700.0, places=1)
        route = _status_session().status()["route"]
        self.assertEqual(route["racing_width_mode"], "racing_width")
        self.assertAlmostEqual(route["racing_width_m"], 7.0, places=6)

    def test_explicit_lane_ratio_mode_makes_the_band_lane_relative(self):
        doc = _post({"mode": "lane_ratio"})
        self.assertEqual(doc["width_source"], "lane_ratio")
        self.assertIn("lane_ratio", doc["width_source_label"])
        # No active plan -> CARLA's fallback lane width (3.5 m) is what the
        # ratio multiplies, exactly like the hint band's own lane_ratio mode.
        self.assertAlmostEqual(
            doc["racing_width_cm"],
            doc["lane_ratio"] * doc["lane_width_m"] * 100.0, places=1)
        route = _status_session().status()["route"]
        self.assertEqual(route["racing_width_mode"], "lane_ratio")

    def test_racing_width_mode_round_trips_and_back(self):
        self.assertEqual(_post({"racing_width_mode": "lane_ratio"})["width_source"],
                         "lane_ratio")
        doc = _post({"racing_width_mode": "racing_width", "racing_width_m": 3.5})
        self.assertEqual(doc["width_source"], "racing_width_m")
        self.assertAlmostEqual(doc["racing_width_cm"], 350.0, places=1)

    def test_unknown_racing_width_mode_is_400(self):
        detail = self._assert_400({"racing_width_mode": "pixels"})
        self.assertIn("racing_width", detail)
        self.assertIn("lane_ratio", detail)

    def test_posting_mode_pixels_restores_the_world_width(self):
        _post({"mode": "lane_ratio"})
        doc = _post({"mode": "pixels", "racing_width_m": 3.5})
        self.assertEqual(doc["width_source"], "racing_width_m")
        self.assertAlmostEqual(doc["racing_width_cm"], 350.0, places=1)


if __name__ == "__main__":
    unittest.main()
