"""The overview camera is framed inside the panel's free rectangle, not the screen.

Round-13 finding (【中】): the planned route was drawn correctly on the
configuration screen and the operator could not see it. The band's projection
was x[805..900] y[430..585] on a 1920x1019 capture whose opaque vehicle cards
start at y=392, so every pixel of a correct render was covered; hiding the panel
(overview-676m-nopanel.png) showed the whole cyan loop with its arrows. Two
defects, both pinned here:

* ``_compute_preview_camera`` framed the whole road network, centred on the
  *screen*, at ``max(60, span*2.2)`` -- it had no idea the bottom 60 % of the
  screen is opaque cards. It now frames the *route's* bounds inside the
  rectangle the panel reports (``POST /route/view_rect``), centred on that
  rectangle, 8 % margin;
* the overview focal length was ``ROUTE_FOCAL_PX`` (1604.6), which is the
  *chase* calibration of record, so ``racing_drawn_overview_m`` read 4.213 m for
  a band the module logs as ``width 715 cm``. The overview camera has its own
  focal (half the viewport width); using it makes the two numbers agree.

The projection here is the same code the session logs and the tests assert on,
so "the route lands inside the rect" is a mathematical claim about the fit and
not a reading of a screenshot.

Runs under stdlib unittest because pytest is not installed:

    python -m unittest discover -s tests
"""
import asyncio
import math
import unittest

from fastapi import HTTPException

from app import main, session_runner

# The route the round-13 capture was taken from (plan.json, metres).
ROUTE_BOUNDS = (-111.1, -68.7, -45.1, 135.5)
# The camera the round-13 capture was taken with (preview_camera, cm).
ROUND13_CAMERA = {"x": -229.23, "y": 3624.52, "z": 67618.42,
                  "pitch": -89.5, "yaw": 0.0, "roll": 0.0}
# The 1920x1019 window capture that camera produced: the cyan band measured
# with a hue test (both G and B well above R) on overview-676m-nopanel.png.
ROUND13_MEASURED_BAND = (816, 580, 1094, 673)   # x0, y0, x1, y1


class _FakeRequest:
    def __init__(self, payload):
        self._payload = payload

    async def json(self):
        return self._payload


class _NoSession:
    """A manager whose ``current()`` is None: the endpoint's no-session path."""

    def current(self):
        return None


class _RecordingSession:
    """Just enough Session for the endpoint: it records the reframe request."""

    id = "test-view-rect"

    def __init__(self):
        self.reframes = 0

    def request_preview_reframe(self):
        self.reframes += 1


class _OneSession:
    def __init__(self, session):
        self._session = session

    def current(self):
        return self._session


class _RectTestBase(unittest.TestCase):
    """Resets the process-wide rect between tests (it survives a request)."""

    def setUp(self):
        session_runner._route_view_rect_update(None)
        self._saved_manager = session_runner.manager
        session_runner.manager = _NoSession()

    def tearDown(self):
        session_runner._route_view_rect_update(None)
        session_runner.manager = self._saved_manager

    def post(self, body, manager=None):
        saved = session_runner.manager
        if manager is not None:
            session_runner.manager = manager
        try:
            return asyncio.run(main.post_route_view_rect(_FakeRequest(body)))
        finally:
            session_runner.manager = saved


class _FakeMap:
    """A map whose road network is far larger than any route on it.

    ``generate_waypoints`` returns the whole network (Town10HD is ~2028 m across),
    which is what the old framing centred on: a 542 m route inside it filled
    about 5 % of the frame. The fallback must still use it, unchanged.
    """

    def __init__(self):
        self.waypoints = []

    def generate_waypoints(self, step):
        return self.waypoints

    def get_spawn_points(self):
        return []


class _FakeWaypoint:
    def __init__(self, x, y):
        self.transform = type("T", (), {"location": type("L", (), {"x": x, "y": y})()})


class _FakeLocation:
    def __init__(self, x, y, z=0.0):
        self.x = x
        self.y = y
        self.z = z


def _bare_session(map_obj=None, route_points=None):
    """A Session with only the attributes the camera code touches.

    ``__new__`` on purpose: the real constructor wants a CARLA client and an
    output directory, and this test is about geometry.
    """
    session = session_runner.Session.__new__(session_runner.Session)
    session.id = "test-camera"
    session.map = map_obj
    session.preview_camera = None
    session._route_points = list(route_points or [])
    session._preview_framing = {}
    return session


class ProjectionModelTest(unittest.TestCase):
    """The projection must agree with a real capture before it is trusted."""

    def test_round13_camera_reproduces_the_measured_band(self):
        """The model applied to the round-13 pose lands where the pixels did.

        This is the calibration that makes every other assertion here
        meaningful: it was derived from, and is checked against, a real 1920x1019
        frame (round 13's own projection.py had the screen axes swapped -- it
        predicted x[935..985] y[433..586], i.e. 50 x 154 px, while the capture
        holds 279 x 93 px of band).
        """
        proj = session_runner._project_bounds_to_pixels(
            ROUTE_BOUNDS, ROUND13_CAMERA, (1920, 1019))
        x0, y0, x1, y1 = ROUND13_MEASURED_BAND
        # The band has width, so the drawn extent is the geometry plus half a
        # band on every side; 12 px covers a 10 px floor plus the soft edge.
        tolerance = 14.0
        self.assertLess(abs(proj["x0"] - x0), tolerance, proj)
        self.assertLess(abs(proj["x1"] - x1), tolerance, proj)
        self.assertLess(abs(proj["y0"] - y0), tolerance, proj)
        self.assertLess(abs(proj["y1"] - y1), tolerance, proj)

    def test_screen_right_is_world_y_and_screen_up_is_world_x(self):
        """Pitch -90, yaw 0: the basis the whole fit rests on.

        A point further along +Y is further right; a point further along +X is
        further UP (i.e. its screen y is smaller). Getting this backwards is what
        made round 13's projection claim the route was 50 px wide and 154 px tall
        when it is 279 x 93.
        """
        camera = {"x": 0.0, "y": 0.0, "z": 10000.0, "pitch": -89.5}
        centre = session_runner._project_bounds_to_pixels(
            (0.0, 0.0, 0.0, 0.0), camera, (1920, 1019))
        plus_y = session_runner._project_bounds_to_pixels(
            (0.0, 10.0, 0.0, 10.0), camera, (1920, 1019))
        plus_x = session_runner._project_bounds_to_pixels(
            (10.0, 0.0, 10.0, 0.0), camera, (1920, 1019))
        self.assertGreater(plus_y["centre_x"], centre["centre_x"])
        self.assertLess(plus_x["centre_y"], centre["centre_y"])

    def test_overview_focal_is_half_the_viewport_width_not_the_chase_value(self):
        """FOV 90 with no aspect constraint: f = width / 2.

        The chase value (ROUTE_FOCAL_PX = 1604.6) is measured at 21.6 m in a
        different view and must not be reused here -- feeding it to overview
        quantities under-reported the drawn band by 1.67x while the render was
        exactly as configured.
        """
        self.assertAlmostEqual(session_runner._overview_focal_px(1920), 960.0)
        self.assertAlmostEqual(session_runner._overview_focal_px(1280), 640.0)
        self.assertNotAlmostEqual(session_runner._overview_focal_px(1920),
                                  session_runner.ROUTE_FOCAL_PX, places=0)

    def test_viewport_default_is_a_1920x1080_capture(self):
        self.assertEqual(session_runner._overview_viewport(None), (1920.0, 1080.0))
        self.assertEqual(session_runner._overview_viewport([1280, 720]),
                         (1280.0, 720.0))
        # Garbage falls back rather than raising: a camera hint must not break
        # the tick loop.
        for bad in ([0, 0], [-5, 10], ["x", "y"], [1], None):
            self.assertEqual(session_runner._overview_viewport(bad),
                             (1920.0, 1080.0), bad)


class _BareBoundsTest(unittest.TestCase):
    def test_bounds_accept_locations_and_pairs(self):
        pairs = session_runner._bounds_from_xy([(0.0, 0.0), (10.0, -4.0)])
        locs = session_runner._bounds_from_xy(
            [_FakeLocation(0.0, 0.0), _FakeLocation(10.0, -4.0)])
        self.assertEqual(pairs, (0.0, -4.0, 10.0, 0.0))
        self.assertEqual(locs, pairs)

    def test_bounds_skip_unusable_entries(self):
        self.assertEqual(
            session_runner._bounds_from_xy([(1.0, 2.0), None, ("a", "b"), (3.0, 4.0)]),
            (1.0, 2.0, 3.0, 4.0))
        self.assertIsNone(session_runner._bounds_from_xy([]))
        self.assertIsNone(session_runner._bounds_from_xy(None))


class ViewRectEndpointTest(_RectTestBase):
    """POST /route/view_rect: validation, storage, clearing."""

    def test_valid_rect_round_trips(self):
        got = self.post({"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.185,
                         "viewport_px": [1920, 1019]})
        self.assertEqual(got["view_rect"],
                         {"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.185})
        self.assertEqual(got["viewport_px"], [1920, 1019])
        self.assertEqual(session_runner._route_view_rect_snapshot(),
                         {"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.185})
        self.assertEqual(session_runner._route_view_rect_viewport_snapshot(),
                         (1920.0, 1019.0))

    def test_empty_body_clears_and_restores_the_old_framing(self):
        self.post({"x": 0.1, "y": 0.1, "w": 0.5, "h": 0.5})
        self.assertIsNotNone(session_runner._route_view_rect_snapshot())
        got = self.post({})
        self.assertIsNone(got["view_rect"])
        self.assertTrue(got["cleared"])
        self.assertIsNone(session_runner._route_view_rect_snapshot())

    def test_null_body_clears(self):
        self.post({"x": 0.1, "y": 0.1, "w": 0.5, "h": 0.5})
        self.post(None)
        self.assertIsNone(session_runner._route_view_rect_snapshot())

    def test_out_of_range_is_400(self):
        for body in ({"x": -0.1, "y": 0.0, "w": 0.5, "h": 0.5},
                     {"x": 0.0, "y": 1.5, "w": 0.5, "h": 0.5},
                     {"x": 0.0, "y": 0.0, "w": 1.2, "h": 0.5}):
            with self.assertRaises(HTTPException) as caught:
                self.post(body)
            self.assertEqual(caught.exception.status_code, 400, body)

    def test_zero_or_negative_size_is_400(self):
        for body in ({"x": 0.0, "y": 0.0, "w": 0.0, "h": 0.5},
                     {"x": 0.0, "y": 0.0, "w": 0.5, "h": -0.2}):
            with self.assertRaises(HTTPException) as caught:
                self.post(body)
            self.assertEqual(caught.exception.status_code, 400, body)

    def test_rect_running_off_screen_is_400(self):
        with self.assertRaises(HTTPException) as caught:
            self.post({"x": 0.8, "y": 0.2, "w": 0.4, "h": 0.2})
        self.assertEqual(caught.exception.status_code, 400)

    def test_missing_and_non_numeric_fields_are_400(self):
        with self.assertRaises(HTTPException):
            self.post({"x": 0.0, "y": 0.0, "w": 0.5})
        for value in ("0.5", True, None):
            with self.assertRaises(HTTPException):
                self.post({"x": value, "y": 0.0, "w": 0.5, "h": 0.5})

    def test_non_finite_is_400(self):
        for value in (float("nan"), float("inf")):
            with self.assertRaises(HTTPException):
                self.post({"x": 0.0, "y": 0.0, "w": value, "h": 0.5})

    def test_bad_viewport_is_400(self):
        with self.assertRaises(HTTPException):
            self.post({"x": 0.0, "y": 0.0, "w": 0.5, "h": 0.5,
                       "viewport_px": [0, 720]})
        with self.assertRaises(HTTPException):
            self.post({"x": 0.0, "y": 0.0, "w": 0.5, "h": 0.5,
                       "viewport_px": "1920x720"})

    def test_a_live_session_is_asked_to_reframe(self):
        live = _RecordingSession()
        got = self.post({"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.185},
                        manager=_OneSession(live))
        self.assertEqual(live.reframes, 1)
        self.assertEqual(got["active_session"], live.id)

    def test_no_session_is_200(self):
        """The rect is process-wide: a map loaded later must use it."""
        got = self.post({"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.185})
        self.assertIsNone(got["active_session"])


class FitInsideRectTest(unittest.TestCase):
    """The fit: the route's projection must land inside the reported rect."""

    def assert_inside(self, rect, viewport=(1920, 1019), bounds=ROUTE_BOUNDS):
        camera = session_runner._fit_overview_camera(bounds, rect, viewport)
        proj = session_runner._project_bounds_to_pixels(bounds, camera, viewport)
        vw, vh = viewport
        rx0 = rect["x"] * vw
        ry0 = rect["y"] * vh
        rx1 = (rect["x"] + rect["w"]) * vw
        ry1 = (rect["y"] + rect["h"]) * vh
        self.assertGreaterEqual(proj["x0"], rx0 - 1e-6, (rect, proj))
        self.assertLessEqual(proj["x1"], rx1 + 1e-6, (rect, proj))
        self.assertGreaterEqual(proj["y0"], ry0 - 1e-6, (rect, proj))
        self.assertLessEqual(proj["y1"], ry1 + 1e-6, (rect, proj))
        return camera, proj

    def test_config_layout_rect_contains_the_route(self):
        """The real configuration layout: the strip between the route chips and
        the vehicle cards (measured on the round-13 capture, 1920x1019)."""
        rect = {"x": 0.157, "y": 0.190, "w": 0.629, "h": 0.195}
        camera, proj = self.assert_inside(rect)
        # And it fills a useful share of it: half the strip's height at least,
        # so the loop reads as a loop rather than a speck.
        self.assertGreater(proj["height_px"], rect["h"] * 1019 * 0.5)
        self.assertLess(camera["z"], 67600.0)   # closer than the old whole-map pose

    def test_1280x720_rect_contains_the_route(self):
        rect = {"x": 0.157, "y": 0.190, "w": 0.629, "h": 0.195}
        camera, proj = self.assert_inside(rect, viewport=(1280, 720))
        self.assertEqual((proj["viewport_w"], proj["viewport_h"]), (1280.0, 720.0))
        # A smaller viewport means a smaller focal, so the camera sits lower for
        # the same framing -- that is what keeps it inside the same rect.
        self.assertLess(camera["z"],
                        session_runner._fit_overview_camera(
                            ROUTE_BOUNDS, rect, (1920, 1019))["z"])

    def test_route_is_centred_on_the_rect_not_the_screen(self):
        """The whole point: the visible centre is the *rect's* centre."""
        rect = {"x": 0.157, "y": 0.190, "w": 0.629, "h": 0.195}
        _camera, proj = self.assert_inside(rect)
        want_x = (rect["x"] + rect["w"] * 0.5) * 1920
        want_y = (rect["y"] + rect["h"] * 0.5) * 1019
        # The tilt makes the projected bbox centre very slightly off the exact
        # rect centre; 2 px is far below anything visible.
        self.assertLess(abs(proj["centre_x"] - want_x), 2.0, proj)
        self.assertLess(abs(proj["centre_y"] - want_y), 2.0, proj)

    def test_a_rect_below_the_middle_pushes_the_camera_the_other_way(self):
        """Sign check on the offset solve (a flipped sign still 'fits').

        Moving the free rect DOWN the screen must move the framed world content
        down too, which means the camera looks at ground further along -X --
        i.e. its own x increases (screen up is +world X, see the basis test).
        """
        high = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.2, "y": 0.05, "w": 0.6, "h": 0.2}, (1920, 1019))
        low = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.2, "y": 0.75, "w": 0.6, "h": 0.2}, (1920, 1019))
        self.assertGreater(low["x"], high["x"])

    def test_rect_right_of_the_middle_moves_the_camera_along_x_axis_of_screen(self):
        """Screen right is +world Y, so a rect on the right needs a *smaller* cam y."""
        left = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.02, "y": 0.2, "w": 0.3, "h": 0.3}, (1920, 1019))
        right = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.68, "y": 0.2, "w": 0.3, "h": 0.3}, (1920, 1019))
        self.assertLess(right["y"], left["y"])

    def test_a_wide_short_strip_is_limited_by_its_height(self):
        """Fitting both ways: a 3:1 strip cannot be filled by a 1:3 route.

        The route here is 66 m wide (world x, screen *vertical*) by 204 m long
        (world y, screen *horizontal*), so a short strip binds on the vertical
        axis and the camera has to be further away than the horizontal extent
        alone would ask for.
        """
        tall = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.1, "y": 0.1, "w": 0.5, "h": 0.5}, (1920, 1019))
        strip = session_runner._fit_overview_camera(
            ROUTE_BOUNDS, {"x": 0.1, "y": 0.1, "w": 0.8, "h": 0.1}, (1920, 1019))
        self.assertGreater(strip["z"], tall["z"])

    def test_minimum_height_keeps_a_tiny_route_from_becoming_a_close_up(self):
        tiny = (0.0, 0.0, 10.0, 10.0)
        camera = session_runner._fit_overview_camera(
            tiny, {"x": 0.2, "y": 0.2, "w": 0.6, "h": 0.6}, (1920, 1019))
        self.assertGreaterEqual(camera["z"] / 100.0,
                                session_runner.ROUTE_OVERVIEW_MIN_HEIGHT_M)

    def test_degenerate_bounds_do_not_divide_by_zero(self):
        """A one-point "route" is a legal input (the plan can be a stub)."""
        camera = session_runner._fit_overview_camera(
            (5.0, 5.0, 5.0, 5.0), {"x": 0.2, "y": 0.2, "w": 0.6, "h": 0.6},
            (1920, 1019))
        self.assertTrue(math.isfinite(camera["z"]))
        self.assertGreater(camera["z"], 0.0)

    def test_full_screen_rect_reproduces_a_screen_centred_pose(self):
        """With the whole screen free the rect centre *is* the screen centre.

        The offset solve must then place the route's centre at the screen
        centre, i.e. camera x/y == route centre, which is what makes this a
        generalisation of the old behaviour rather than a different one.

        Two separate claims, because the overview is no longer straight down
        (ROUTE_OVERVIEW_PITCH_DEG is -75, not -89.5):

        * the point the fit *centres* -- the bounds centre -- lands on the
          screen centre exactly, at any pitch. That is the guarantee the solve
          is built on and it is asserted to sub-pixel.
        * the projected bounding box is *not* symmetric about that point once
          there is a tilt: the near half of the route subtends a larger angle
          than the far half, so the bbox centre sits below the screen centre by
          0.65 px at -89.5 and 16.2 px at -75 (a 1019 px capture). Asserting a
          2 px tolerance on the bbox centre was only ever true because there was
          no tilt; it is asserted here as the perspective term it is, and the
          two numbers above are pinned so a later change to the pitch has to
          come with its own measurement.
        """
        rect = {"x": 0.0, "y": 0.0, "w": 1.0, "h": 1.0}
        camera, proj = self.assert_inside(rect)
        vw, vh = proj["viewport_w"], proj["viewport_h"]
        focal = session_runner._overview_focal_px(vw)
        centre_x = (ROUTE_BOUNDS[0] + ROUTE_BOUNDS[2]) * 0.5
        centre_y = (ROUTE_BOUNDS[1] + ROUTE_BOUNDS[3]) * 0.5
        px, py = session_runner._project_overview_point(
            centre_x - camera["x"] / 100.0, centre_y - camera["y"] / 100.0,
            camera["z"] / 100.0, camera["pitch"], camera["x"] / 100.0,
            camera["y"] / 100.0, (vw, vh), focal)
        self.assertLess(abs(px - vw * 0.5), 0.5, (px, vw))
        self.assertLess(abs(py - vh * 0.5), 0.5, (py, vh))
        # The perspective asymmetry, in the same units: it moves with the pitch.
        expected_centre_y = vh * 0.5 + 16.17
        self.assertAlmostEqual(proj["centre_y"], expected_centre_y, delta=0.5)
        self.assertAlmostEqual(proj["centre_x"], vw * 0.5, places=2)
        self.assertLess(abs(proj["centre_y"] - vh * 0.5), vh * 0.02, proj)


class PreviewCameraFramingTest(unittest.TestCase):
    """``_compute_preview_camera``: route + rect, and the unchanged fallback."""

    def setUp(self):
        session_runner._route_view_rect_update(None)

    def tearDown(self):
        session_runner._route_view_rect_update(None)

    def test_no_rect_falls_back_to_the_old_whole_network_pose(self):
        """The pre-existing behaviour, unchanged, field for field.

        This is the "do not regress" pin: a panel that never reports a rect must
        get exactly the pose the code produced before this round -- whole road
        network, centred on the screen, ``max(60, span*2.2)``.
        """
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(-1000.0, -1000.0), _FakeWaypoint(1028.0, 1028.0)]
        session = _bare_session(road, [_FakeLocation(0.0, 0.0)])
        session._compute_preview_camera()

        span = math.hypot(2028.0, 2028.0)
        self.assertAlmostEqual(session.preview_camera["x"], 14.0 * 100.0, places=3)
        self.assertAlmostEqual(session.preview_camera["y"], 14.0 * 100.0, places=3)
        self.assertAlmostEqual(session.preview_camera["z"],
                               max(60.0, span * 2.2) * 100.0, places=3)
        self.assertAlmostEqual(session.preview_camera["pitch"],
                               session_runner.ROUTE_OVERVIEW_PITCH_DEG, places=3)
        self.assertEqual(session._preview_framing["source"], "network")
        self.assertTrue(session._preview_framing["no_view_rect"])

    def test_no_route_falls_back_to_the_whole_network_even_with_a_rect(self):
        """A rect with nothing to frame in it is not "frame the rect"."""
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(-500.0, -500.0), _FakeWaypoint(500.0, 500.0)]
        session_runner._route_view_rect_update(
            {"x": 0.16, "y": 0.19, "w": 0.62, "h": 0.19})
        session = _bare_session(road, [])
        session._compute_preview_camera()

        span = math.hypot(1000.0, 1000.0)
        self.assertAlmostEqual(session.preview_camera["z"],
                               max(60.0, span * 2.2) * 100.0, places=3)
        self.assertEqual(session._preview_framing["source"], "network")
        self.assertTrue(session._preview_framing["no_route"])

    def test_route_plus_rect_frames_the_route_inside_the_rect(self):
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(-1000.0, -1000.0), _FakeWaypoint(1028.0, 1028.0)]
        session_runner._route_view_rect_update(
            {"x": 0.157, "y": 0.190, "w": 0.629, "h": 0.195}, [1920, 1019])
        points = [_FakeLocation(-111.1, -68.7), _FakeLocation(-45.1, 135.5)]
        session = _bare_session(road, points)
        session._compute_preview_camera()

        self.assertEqual(session._preview_framing["source"], "route")
        proj = session._preview_framing["projection"]
        # Inside the reported rect...
        self.assertGreaterEqual(proj["x0"], 0.157 * 1920 - 1e-6)
        self.assertLessEqual(proj["x1"], (0.157 + 0.629) * 1920 + 1e-6)
        self.assertGreaterEqual(proj["y0"], 0.190 * 1019 - 1e-6)
        self.assertLessEqual(proj["y1"], (0.190 + 0.195) * 1019 + 1e-6)
        # ...and clamped no wider than the rect.
        self.assertLessEqual(proj["height_px"], 0.195 * 1019 + 1e-6)
        # And clearly closer than the whole-network pose it replaces.
        self.assertLess(session.preview_camera["z"],
                        max(60.0, math.hypot(2028.0, 2028.0) * 2.2) * 100.0)

    def test_no_map_leaves_no_camera(self):
        session = _bare_session(None, [])
        session._compute_preview_camera()
        self.assertIsNone(session.preview_camera)

    def test_empty_network_and_no_spawn_points_leaves_no_camera(self):
        """The old "nothing to frame" path still returns None, not a crash."""
        session = _bare_session(_FakeMap(), [])
        session._compute_preview_camera()
        self.assertIsNone(session.preview_camera)


class ReframeRequestTest(unittest.TestCase):
    """The reframe handoff: loop states defer, loop-less states apply at once.

    A session with a tick loop (``preview``/``running``) is the only writer of
    the pose, so an HTTP thread must not compute over it -- the flag is set and
    the loop consumes it. A session *without* a loop (``stopped``, which is the
    state the panel returns to when a run ends) has nobody to consume the flag,
    and that is where the config strip was being stored and never applied.
    """

    def test_preview_state_applies_immediately_in_async_preview(self):
        """Async preview has no tick loop, so reframe applies immediately in place."""
        session = _bare_session(None, [])
        session.state = "preview"
        session._preview_reframe_pending = False
        session.request_preview_reframe()
        self.assertFalse(session._preview_reframe_pending)
        # No map -> nothing to recompute, and no exception.
        self.assertIsNone(session.preview_camera)

    def test_running_state_also_defers(self):
        session = _bare_session(None, [])
        session.state = "running"
        session._preview_reframe_pending = False
        session.request_preview_reframe()
        self.assertTrue(session._preview_reframe_pending)

    def test_stopped_state_applies_immediately(self):
        """No tick loop exists after a run: the restore must land here.

        This is the round-15 defect this test was written for: the panel
        republished the config strip on run exit (the log proves it), the backend
        stored it, and the overview stayed framed for the whole screen because
        only the -- now gone -- tick loop ever consumed the flag.
        """
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(-1000.0, -1000.0),
                          _FakeWaypoint(1028.0, 1028.0)]
        session = _bare_session(road, [_FakeLocation(-111.1, -68.7),
                                       _FakeLocation(-45.1, 135.5)])
        session.state = "stopped"
        session._preview_reframe_pending = False
        session.preview_camera = {"x": 0.0, "y": 0.0, "z": 999999.0,
                                  "pitch": -89.5, "yaw": 0.0, "roll": 0.0}
        session_runner._route_view_rect_update(
            {"x": 0.156, "y": 0.162, "w": 0.644, "h": 0.198}, [1280, 720])
        self.addCleanup(session_runner._route_view_rect_update, None)

        session.request_preview_reframe()
        # Applied in place: the pose changed and the flag is consumed.
        self.assertFalse(session._preview_reframe_pending)
        self.assertNotAlmostEqual(session.preview_camera["z"], 999999.0, places=0)
        self.assertEqual(session._preview_framing["source"], "route")

    def test_error_state_also_applies_immediately(self):
        session = _bare_session(None, [])
        session.state = "error"
        session._preview_reframe_pending = False
        session.request_preview_reframe()
        self.assertFalse(session._preview_reframe_pending)

    def test_consumer_is_a_no_op_without_a_request(self):
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(0.0, 0.0), _FakeWaypoint(10.0, 10.0)]
        session = _bare_session(road, [])
        session.preview_camera = {"x": 1.0, "y": 2.0, "z": 3.0,
                                  "pitch": -89.5, "yaw": 0.0, "roll": 0.0}
        session._preview_reframe_pending = False
        session._reframe_preview_if_asked()
        self.assertEqual(session.preview_camera["x"], 1.0)


class OverviewWidthCalibrationTest(_RectTestBase):
    """`racing_drawn_overview_m` must describe what the module actually draws.

    The module converts its pixel floor to centimetres with
    ``PixelsPerCm = RouteHintFocalPx() / depth`` (overview focal = viewport/2),
    so the backend has to divide by that same focal. Both sides then agree; with
    the chase focal the backend under-reported by 1.67x and it read as "the
    render is the wrong width" while the render was exactly as configured.
    """

    def test_default_payload_matches_the_module(self):
        doc = main._route_width_payload()
        # 10 px floor at 676 m with a 960 px focal = 7.04 m, which is what the
        # module logs as `width 704 cm` (round 13 measured 715 cm for the same
        # setting: the 1.5 % is the module's own px->cm rounding).
        self.assertAlmostEqual(doc["racing_drawn_overview_m"], 7.042, places=3)
        self.assertAlmostEqual(doc["derived"]["racing_overview_floor_m"], 7.04,
                               places=2)
        module_cm = doc["derived"]["racing_overview_floor_m"] * 100.0
        self.assertLess(abs(module_cm - 715.0) / 715.0, 0.05)  # < 5 %

    def test_overview_px_uses_the_overview_focal_not_the_chase_one(self):
        doc = main._route_width_payload()
        racing_m = doc["racing_width_m"]
        want = racing_m * 960.0 / session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M
        self.assertAlmostEqual(doc["racing_width_overview_px"], round(want, 1),
                               places=1)
        # And the chase value is a *different* number: proof the two views are
        # calibrated separately rather than sharing one constant.
        self.assertNotAlmostEqual(doc["racing_width_follow_px"],
                                  doc["racing_width_overview_px"], places=1)

    def test_floor_off_still_reports_the_world_width(self):
        doc = asyncio.run(main.post_route_width(
            _FakeRequest({"racing_overview_floor_px": 0})))
        self.assertAlmostEqual(doc["racing_drawn_overview_m"],
                               doc["racing_width_m"], places=2)

    def test_raising_the_world_width_still_wins_over_the_floor(self):
        doc = asyncio.run(main.post_route_width(
            _FakeRequest({"racing_width_m": 12.0, "racing_overview_floor_px": 10})))
        self.assertAlmostEqual(doc["racing_drawn_overview_m"], 12.0, places=3)


if __name__ == "__main__":
    unittest.main()


class RouteSwitchReframeTest(unittest.TestCase):
    """Switching the route has to re-frame the overview.

    The pose that frames the old route's bounds shows the wrong ground, so a
    preset switch must ask for a new one. This is what makes "select a route
    and the map shows exactly that route" true: without the re-frame the
    camera keeps the pose of the route the operator just replaced, and the
    new route is framed by whatever the old pose happened to cover.
    """

    def setUp(self):
        session_runner._route_view_rect_update(
            {"x": 0.157, "y": 0.190, "w": 0.629, "h": 0.195}, [1920, 1019])

    def tearDown(self):
        session_runner._route_view_rect_update(None)

    @staticmethod
    def _session_with_route(points):
        road = _FakeMap()
        road.waypoints = [_FakeWaypoint(-1000.0, -1000.0),
                          _FakeWaypoint(1028.0, 1028.0)]
        session = _bare_session(road, points)
        session.state = "preview"
        session.config = {"route": {}}
        session.route_waypoints = []
        session._plan = []
        session._plan_snapshot = []
        session._route_clear_pending = False
        session._preview_reframe_pending = False
        session._resolve_route = lambda: []
        session._build_plan = lambda: []
        session._route_points_to_cache = list(points)
        session._cache_route_points = lambda: setattr(
            session, "_route_points", list(session._route_points_to_cache))
        session.status = lambda: {}
        return session

    def test_a_preset_switch_reframes_immediately_in_async_preview(self):
        old = [_FakeLocation(-111.1, -68.7)]
        new = [_FakeLocation(300.0, 400.0), _FakeLocation(900.0, 1200.0)]
        session = self._session_with_route(old)
        # The switch installs the new route's points.
        session._route_points_to_cache = new
        session.set_route(preset_id="other")
        # Async preview has no tick loop, so the switch recomputes the overview
        # framing immediately rather than deferring to a background thread.
        self.assertFalse(session._preview_reframe_pending)
        self.assertEqual(session._preview_framing["source"], "route")

    def test_the_new_framing_uses_the_new_routes_points(self):
        """Every point of the new route counts: the bounds are its extent."""
        old = [_FakeLocation(-111.1, -68.7)]
        new = [_FakeLocation(300.0, 400.0), _FakeLocation(900.0, 1200.0)]
        session = self._session_with_route(old)
        # The switch installs the new route's points.
        session._route_points_to_cache = new
        session.set_route(preset_id="other")
        session._reframe_preview_if_asked()
        self.assertEqual(session._preview_framing["source"], "route")
        bounds = session._preview_framing["bounds_m"]
        self.assertAlmostEqual(bounds[0], 300.0, places=3)
        self.assertAlmostEqual(bounds[1], 400.0, places=3)
        self.assertAlmostEqual(bounds[2], 900.0, places=3)
        self.assertAlmostEqual(bounds[3], 1200.0, places=3)


class ViewRectHeartbeatTest(_RectTestBase):
    """The cockpit reports its free band as a heartbeat; only a change re-frames.

    The cockpit's band is a constant of the design, so it reports the same
    rectangle every two seconds. Re-framing on every heartbeat would throw
    away a view the operator had panned or zoomed by hand -- the camera would
    snap back under the pointer. A changed rectangle, or a changed viewport
    size (the fit is a pixel computation), is a real change and does re-frame.
    """

    RECT = {"x": 0.2, "y": 0.2, "w": 0.6, "h": 0.6}

    def test_the_same_rect_twice_reframes_once(self):
        session = _RecordingSession()
        body = dict(self.RECT, viewport_px=[1920, 1080])
        self.post(body, manager=_OneSession(session))
        self.assertEqual(session.reframes, 1)
        self.post(body, manager=_OneSession(session))
        self.assertEqual(session.reframes, 1)

    def test_a_changed_rect_reframes_again(self):
        session = _RecordingSession()
        self.post(dict(self.RECT, viewport_px=[1920, 1080]),
                  manager=_OneSession(session))
        self.post(dict(self.RECT, x=0.3, viewport_px=[1920, 1080]),
                  manager=_OneSession(session))
        self.assertEqual(session.reframes, 2)

    def test_a_changed_viewport_reframes_again(self):
        """The fit is a pixel computation, so a new window size is a change."""
        session = _RecordingSession()
        self.post(dict(self.RECT, viewport_px=[1920, 1080]),
                  manager=_OneSession(session))
        self.post(dict(self.RECT, viewport_px=[1600, 900]),
                  manager=_OneSession(session))
        self.assertEqual(session.reframes, 2)
