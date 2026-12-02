"""Tests for the runtime-tunable route width and GET/POST /route/width.

The width used to be two module constants that only a restart could change. It
is now a process-wide config (``session_runner._ROUTE_WIDTH``) with two formulas:

* ``pixels``     -- the calibrated behaviour, thickness = px * distance /
                    ROUTE_FOCAL_PX (a constant screen width);
* ``lane_ratio`` -- thickness = lane_width * lane_ratio, independent of the
                    camera distance.

What these tests pin:

* the default config reproduces the old formula bit for bit (the calibration
  must not move just because it became tunable);
* lane_ratio ignores distance, uses the lane width, and falls back to CARLA's
  default lane width when the session has none;
* both modes are clamped to [ROUTE_MIN_THICKNESS_M, ROUTE_MAX_THICKNESS_M];
* the endpoint rejects out-of-range / non-numeric / NaN input with a Chinese
  400, and its success document round-trips and matches the drawing formula;
* GET and POST work without an active session and return the same key set.

Runs under stdlib unittest because pytest is not installed:

    python -m unittest discover -s tests
"""
import asyncio
import math
import unittest

from fastapi import HTTPException

from app import main, session_runner
from app.session_runner import Session

_DEFAULT_WIDTH = {"mode": "pixels", "follow_px": 26.0,
                  "overview_px": 4.0, "lane_ratio": 0.10}


class _Vec:
    """Just enough of a carla.Location for the distance arithmetic."""

    def __init__(self, x, y, z):
        self.x, self.y, self.z = float(x), float(y), float(z)


class _NoSession:
    def current(self):
        return None


class _OneSession:
    def __init__(self, session):
        self._session = session

    def current(self):
        return self._session


class _FakeRequest:
    """Only the one attribute the POST handler uses."""

    def __init__(self, payload):
        self._payload = payload

    async def json(self):
        if isinstance(self._payload, Exception):
            raise self._payload
        return self._payload


def _post(body, manager=None):
    """Run the real POST coroutine; ``manager`` patches the session lookup."""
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


class RouteWidthTest(unittest.TestCase):
    def setUp(self):
        # Other test modules pin the constants, and one process runs them all:
        # the config must start and end at the documented defaults.
        with session_runner._ROUTE_WIDTH_LOCK:
            session_runner._ROUTE_WIDTH.update(_DEFAULT_WIDTH)
        self.session = Session.__new__(Session)
        self._saved_manager = session_runner.manager
        session_runner.manager = _NoSession()

    def tearDown(self):
        with session_runner._ROUTE_WIDTH_LOCK:
            session_runner._ROUTE_WIDTH.update(_DEFAULT_WIDTH)
        session_runner.manager = self._saved_manager

    # -- helpers -----------------------------------------------------------
    def _thickness(self, distance_m, *, follow, lane_width=None):
        camera = _Vec(0, 0, 0)
        seg = _Vec(distance_m, 0, 0)
        return self.session._route_thickness(
            camera, seg, seg, follow=follow, lane_width=lane_width)

    def _set_mode(self, mode, **overrides):
        session_runner._route_width_update(dict(mode=mode, **overrides))

    # -- 1. regression: the default config is the old formula --------------
    def test_pixels_default_reproduces_old_formula(self):
        focal = session_runner.ROUTE_FOCAL_PX
        for follow, px in ((True, 26.0), (False, 4.0)):
            for distance in (5.0, 21.6, 100.0, 300.0, 676.0):
                got = self._thickness(distance, follow=follow)
                want = px * distance / focal
                want = min(60.0, max(0.05, want))
                self.assertAlmostEqual(got, want, places=9,
                                       msg=f"follow={follow} d={distance}")

    def test_pixels_calibration_points(self):
        # The two documented calibration points. 21.6 m / 26 px is exact to 3
        # places; the 676 m overview is 1.6855 m (the value itself is
        # 4*676/1604.6), rounded to 1.69 -- about half a 3.5 m lane, which is
        # the point of the overview target (a 12 px target read as a band).
        self.assertAlmostEqual(self._thickness(21.6, follow=True), 0.35, places=3)
        self.assertAlmostEqual(self._thickness(676.0, follow=False), 1.6855, places=3)
        self.assertAlmostEqual(self._thickness(676.0, follow=False), 1.69, places=2)
        # 0.35 m at 21.6 m is 26 px on screen.
        self.assertAlmostEqual(0.35 * session_runner.ROUTE_FOCAL_PX / 21.6,
                               26.0, places=0)

    def test_pixels_config_is_read_live(self):
        self._set_mode("pixels", follow_px=52.0, overview_px=24.0)
        self.assertAlmostEqual(self._thickness(21.6, follow=True), 0.70, places=3)
        self.assertAlmostEqual(self._thickness(676.0, follow=False), 10.11, places=2)

    # -- 2. lane_ratio: distance-independent, equals lane * ratio -----------
    def test_lane_ratio_ignores_camera_distance(self):
        self._set_mode("lane_ratio", lane_ratio=0.10)
        near = self._thickness(5.0, follow=False, lane_width=3.5)
        far = self._thickness(5000.0, follow=False, lane_width=3.5)
        self.assertAlmostEqual(near, far, places=12)
        self.assertAlmostEqual(near, 3.5 * 0.10, places=12)

    def test_lane_ratio_uses_each_segments_lane_width(self):
        self._set_mode("lane_ratio", lane_ratio=0.50)
        self.assertAlmostEqual(self._thickness(10.0, follow=True, lane_width=3.5),
                               1.75, places=9)
        self.assertAlmostEqual(self._thickness(10.0, follow=True, lane_width=7.0),
                               3.50, places=9)

    def test_lane_ratio_leaves_min_max_clamps_in_place(self):
        self._set_mode("lane_ratio", lane_ratio=3.0)
        self.assertEqual(self._thickness(1.0, follow=False, lane_width=1000.0),
                         session_runner.ROUTE_MAX_THICKNESS_M)
        self._set_mode("lane_ratio", lane_ratio=0.01)
        self.assertEqual(self._thickness(1.0, follow=False, lane_width=0.001),
                         session_runner.ROUTE_MIN_THICKNESS_M)

    def test_pixels_mode_still_clamps(self):
        camera = _Vec(0, 0, 0)
        zero = _Vec(0, 0, 0)
        far = _Vec(1e6, 0, 0)
        self.assertEqual(self.session._route_thickness(camera, zero, zero,
                                                       follow=False),
                         session_runner.ROUTE_MIN_THICKNESS_M)
        self.assertEqual(self.session._route_thickness(camera, far, far,
                                                       follow=False),
                         session_runner.ROUTE_MAX_THICKNESS_M)

    # -- 3. lane_ratio fallback --------------------------------------------
    def test_lane_ratio_falls_back_to_default_lane_width(self):
        self._set_mode("lane_ratio", lane_ratio=0.20)
        # No lane width passed and none cached on the session (__new__ skips
        # __init__): CARLA's 3.5 m default must be used.
        self.assertFalse(hasattr(self.session, "_route_lane_width_avg"))
        got = self._thickness(100.0, follow=False, lane_width=None)
        self.assertAlmostEqual(got, 3.5 * 0.20, places=12)

    def test_session_average_is_used_when_segment_has_no_width(self):
        self._set_mode("lane_ratio", lane_ratio=0.10)
        self.session._route_lane_width_avg = 4.0
        got = self._thickness(100.0, follow=True, lane_width=None)
        self.assertAlmostEqual(got, 0.40, places=12)

    # -- 4. endpoint validation -------------------------------------------
    def _assert_400(self, body):
        with self.assertRaises(HTTPException) as ctx:
            _post(body)
        self.assertEqual(ctx.exception.status_code, 400)
        detail = ctx.exception.detail
        self.assertIsInstance(detail, str)
        self.assertTrue(detail.strip(), "detail 不能为空")
        self.assertTrue(any("\u4e00" <= ch <= "\u9fff" for ch in detail),
                        f"detail 应是中文文案：{detail!r}")
        return detail

    def test_follow_px_out_of_range_is_400(self):
        self._assert_400({"follow_px": 0})
        self._assert_400({"follow_px": 300})
        self._assert_400({"overview_px": 0.5})
        self._assert_400({"overview_px": 201})

    def test_lane_ratio_out_of_range_is_400(self):
        self._assert_400({"lane_ratio": 0.001})
        self._assert_400({"lane_ratio": 5})

    def test_bad_mode_is_400(self):
        detail = self._assert_400({"mode": "foo"})
        self.assertIn("lane_ratio", detail)
        self._assert_400({"mode": "PIXELS"})

    def test_non_numeric_is_400(self):
        self._assert_400({"follow_px": "26"})
        self._assert_400({"follow_px": None})
        self._assert_400({"lane_ratio": True})     # bool is an int in Python

    def test_non_finite_is_400(self):
        self._assert_400({"follow_px": float("nan")})
        self._assert_400({"overview_px": float("inf")})
        self._assert_400({"lane_ratio": float("-inf")})

    def test_bad_body_is_400(self):
        self._assert_400([1, 2, 3])
        # A body the JSON parser rejects (the request.json() path).
        saved = session_runner.manager
        try:
            with self.assertRaises(HTTPException) as ctx:
                asyncio.run(main.post_route_width(
                    _FakeRequest(ValueError("Expecting value"))))
            self.assertEqual(ctx.exception.status_code, 400)
        finally:
            session_runner.manager = saved

    def test_validator_leaves_config_untouched_on_error(self):
        before = session_runner._route_width_snapshot()
        with self.assertRaises(HTTPException):
            _post({"follow_px": 0, "mode": "lane_ratio"})
        self.assertEqual(session_runner._route_width_snapshot(), before)

    # -- 5. round-trip + derived matches the drawing formula ---------------
    def test_post_then_get_round_trips_and_derived_matches_formula(self):
        posted = _post({"mode": "lane_ratio", "lane_ratio": 0.25})
        got = _get()
        for doc in (posted, got):
            self.assertEqual(doc["mode"], "lane_ratio")
            self.assertAlmostEqual(doc["lane_ratio"], 0.25, places=4)

        lane = got["lane_width_m"]
        follow_m = session_runner._route_thickness_for(
            session_runner.ROUTE_FOLLOW_DISTANCE_M, follow=True,
            lane_width_m=lane, config=session_runner._route_width_snapshot())
        overview_m = session_runner._route_thickness_for(
            session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M, follow=False,
            lane_width_m=lane, config=session_runner._route_width_snapshot())
        self.assertAlmostEqual(got["derived"]["follow_m"],
                               round(follow_m, 2), places=9)
        self.assertAlmostEqual(got["derived"]["overview_m"],
                               round(overview_m, 2), places=9)
        # A lane_ratio width is the same physical width in both views, so both
        # px_on_screen values scale only with the camera distance.
        self.assertAlmostEqual(got["derived"]["follow_m"],
                               round(lane * 0.25, 2), places=9)

    def test_default_derived_block_is_the_documented_numbers(self):
        doc = _get()
        self.assertEqual(doc["mode"], "pixels")
        self.assertAlmostEqual(doc["derived"]["follow_m"], 0.35, places=2)
        self.assertAlmostEqual(doc["derived"]["follow_px_on_screen"], 26.0, places=1)
        self.assertAlmostEqual(doc["derived"]["follow_lane_pct"], 10.0, places=1)
        self.assertAlmostEqual(doc["derived"]["overview_m"], 1.69, places=2)
        # Exact value 1.6855 m; 1.69 is round(1.6855, 2) -- about half a 3.5 m
        # lane, which is what makes the overview line read as a centre line.
        self.assertAlmostEqual(doc["derived"]["overview_m"], 1.69, places=1)
        self.assertAlmostEqual(doc["derived"]["overview_px_on_screen"], 4.0, places=1)
        # 1.6855 / 3.5 * 100 = 48.16 -> 48.1
        self.assertAlmostEqual(doc["derived"]["overview_lane_pct"], 48.1, places=1)
        self.assertEqual(doc["lane_width_m"], 3.5)

    def test_partial_post_only_changes_named_fields(self):
        _post({"follow_px": 40.0})
        doc = _get()
        self.assertAlmostEqual(doc["follow_px"], 40.0, places=2)
        self.assertAlmostEqual(doc["overview_px"], 4.0, places=2)
        self.assertEqual(doc["mode"], "pixels")
        self.assertAlmostEqual(doc["lane_ratio"], 0.10, places=4)

    # -- 6. no active session ---------------------------------------------
    def test_get_without_session_is_200_and_null_session(self):
        doc = _get()
        self.assertIsNone(doc["active_session"])
        self.assertEqual(doc["lane_width_m"], 3.5)

    def test_post_without_session_succeeds_and_sticks(self):
        doc = _post({"mode": "pixels", "follow_px": 8.0, "overview_px": 4.0})
        self.assertIsNone(doc["active_session"])
        self.assertAlmostEqual(doc["follow_px"], 8.0, places=2)
        self.assertAlmostEqual(_get()["follow_px"], 8.0, places=2)
        # And the stored config is what a later session would draw with.
        self.assertAlmostEqual(
            session_runner._route_thickness_for(21.6, follow=True),
            8.0 * 21.6 / session_runner.ROUTE_FOCAL_PX, places=9)

    # -- 7. same document shape with and without a session ----------------
    def test_post_and_get_return_the_same_key_set(self):
        no_session_get = set(_get().keys())
        no_session_post = set(_post({"follow_px": 26.0}).keys())
        self.assertEqual(no_session_get, no_session_post)

        live = Session.__new__(Session)
        live.id = "20261202-test"
        live._route_lane_width_avg = 3.0
        manager = _OneSession(live)
        live_get = set(_get(manager).keys())
        live_post = set(_post({"follow_px": 26.0}, manager=manager).keys())
        self.assertEqual(no_session_get, live_get)
        self.assertEqual(no_session_get, live_post)
        self.assertEqual(set(_get(manager)["derived"].keys()),
                         set(_get()["derived"].keys()))

    def test_post_with_session_reports_it_and_asks_for_a_repaint(self):
        live = Session.__new__(Session)
        live.id = "20261202-test"
        live._route_lane_width_avg = 3.0
        doc = _post({"mode": "lane_ratio", "lane_ratio": 0.2},
                    manager=_OneSession(live))
        self.assertEqual(doc["active_session"], "20261202-test")
        self.assertAlmostEqual(doc["lane_width_m"], 3.0, places=2)
        self.assertAlmostEqual(doc["derived"]["follow_m"], 0.60, places=2)
        # The HTTP thread must not touch the world; it raises the flag the tick
        # loop consumes (see Session.request_route_redraw).
        self.assertTrue(live._route_redraw_pending)


if __name__ == "__main__":
    unittest.main()
