"""Regression tests for the screen-fixed-width route overlay.

The overlay used to be a fixed *world* width (0.35 m), which is sub-pixel from
the map overview and a slab from the chase camera. It is now a constant number
of *screen* pixels: thickness = ROUTE_LINE_PIXELS * distance / ROUTE_FOCAL_PX,
so the projected width does not depend on how far the camera is. These tests pin
the properties the calibration relies on:

* same distance -> same thickness (whatever the segment orientation);
* twice the distance -> twice the thickness (a screen-fixed width is linear in
  distance);
* an unreadable camera pose uses an explicit assumed view height, never the old
  8.5 m constant;
* the clamps keep the result finite and visible.

Runs under stdlib unittest because pytest is not installed in this environment:

    python -m unittest discover -s tests -v
"""
import unittest

from app import session_runner
from app.session_runner import Session


class _Vec:
    def __init__(self, x, y, z):
        self.x, self.y, self.z = float(x), float(y), float(z)


class RouteThicknessTest(unittest.TestCase):
    def setUp(self):
        # Bypass __init__: the width must be pure and must not need a live
        # session, a world or CARLA.
        self.session = Session.__new__(Session)
        # These tests pin the *pixel* formula. The shipped default is now
        # lane_ratio (one ground width in both views), so state the mode under
        # test instead of inheriting whichever default happens to be current.
        self._saved_width = session_runner._route_width_snapshot()
        session_runner._route_width_update({"mode": "pixels"})

    def tearDown(self):
        session_runner._route_width_update(self._saved_width)

    # -- distance -> world thickness ---------------------------------------
    def test_same_distance_same_thickness(self):
        # Two segments at the same distance, different orientations.
        camera = _Vec(0, 0, 0)
        a = self.session._route_thickness(
            camera, _Vec(-100, 0, 0), _Vec(100, 0, 0), follow=False)
        b = self.session._route_thickness(
            camera, _Vec(0, -100, 0), _Vec(0, 100, 0), follow=False)
        self.assertAlmostEqual(a, b, places=9)

    def test_distance_doubles_thickness_doubles(self):
        camera = _Vec(0, 0, 0)
        near = self.session._route_thickness(
            camera, _Vec(100, 0, 0), _Vec(100, 0, 0), follow=False)
        far = self.session._route_thickness(
            camera, _Vec(200, 0, 0), _Vec(200, 0, 0), follow=False)
        # Neither is clamped at 100/200 m (1.6 m / 3.2 m).
        self.assertAlmostEqual(far / near, 2.0, places=9)

    def test_matches_the_pixel_formula_per_view(self):
        camera = _Vec(0, 0, 0)
        seg = 250.0
        begin = end = _Vec(seg, 0, 0)
        for follow, px in ((True, session_runner.ROUTE_LINE_PIXELS),
                           (False, session_runner.ROUTE_OVERVIEW_LINE_PIXELS)):
            got = self.session._route_thickness(camera, begin, end, follow=follow)
            want = px * seg / session_runner.ROUTE_FOCAL_PX
            self.assertAlmostEqual(got, want, places=9)

    def test_chase_reproduces_0_35m_at_26px(self):
        # The chase camera is 21.6 m from the ego (12 m back, 18 m up). The
        # calibration point is 0.35 m there -> the task's 26 px baseline.
        camera = _Vec(0, 0, 0)
        begin = end = _Vec(21.6, 0, 0)
        follow = self.session._route_thickness(camera, begin, end, follow=True)
        self.assertAlmostEqual(follow, 0.35, places=3)
        # The overview target is deliberately thinner than the chase one: at
        # 676 m a 3.5 m lane is only ~4 px wide, so the overview line has to
        # stay under half a lane to read as a line: see the constants.
        preview = self.session._route_thickness(camera, begin, end, follow=False)
        self.assertLess(preview, follow)

    # -- camera None / assumed pose ----------------------------------------
    def test_camera_none_overview_is_screen_scaled_not_8_5(self):
        got = self.session._route_thickness(None, None, None, follow=False)
        want = (session_runner.ROUTE_OVERVIEW_LINE_PIXELS
                * session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M
                / session_runner.ROUTE_FOCAL_PX)
        self.assertAlmostEqual(got, want, places=9)
        self.assertNotAlmostEqual(got, 8.5, places=3)
        self.assertGreater(got, 1.0)   # still a visible line from 676 m
        self.assertLess(got, 3.5)      # but under one lane, or it reads as a band

    def test_camera_none_follow_is_small_not_8_5(self):
        got = self.session._route_thickness(None, None, None, follow=True)
        want = (session_runner.ROUTE_LINE_PIXELS
                * session_runner.ROUTE_DEFAULT_FOLLOW_HEIGHT_M
                / session_runner.ROUTE_FOCAL_PX)
        self.assertAlmostEqual(got, want, places=9)
        self.assertNotAlmostEqual(got, 8.5, places=3)
        self.assertLess(got, 1.0)      # never a slab from up close

    def test_camera_position_uses_real_preview_pose(self):
        self.session.state = "preview"
        self.session.preview_camera = {"x": 100.0, "y": 200.0, "z": 67618.42,
                                       "pitch": -89.5, "yaw": 0.0, "roll": 0.0}
        loc, assumed = self.session._route_camera_position()
        self.assertFalse(assumed)
        self.assertAlmostEqual(loc.x, 1.0, places=6)
        self.assertAlmostEqual(loc.y, 2.0, places=6)
        self.assertAlmostEqual(loc.z, 676.1842, places=4)

    def test_camera_position_falls_back_with_assumed_flag(self):
        self.session.state = "preview"
        self.session.preview_camera = None
        self.session._route_points = [_Vec(10, 20, 0), _Vec(30, 40, 0)]
        loc, assumed = self.session._route_camera_position()
        self.assertTrue(assumed)
        self.assertAlmostEqual(loc.x, 20.0, places=6)
        self.assertAlmostEqual(loc.y, 30.0, places=6)
        self.assertAlmostEqual(
            loc.z, session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M, places=6)

    def test_camera_position_follow_fallback_height(self):
        self.session.state = "running"
        self.session.follow_camera = lambda: None
        self.session._route_points = []
        loc, assumed = self.session._route_camera_position()
        self.assertTrue(assumed)
        self.assertAlmostEqual(
            loc.z, session_runner.ROUTE_DEFAULT_FOLLOW_HEIGHT_M, places=6)

    def test_view_is_follow_matches_panel_states(self):
        for state, want in (("running", True), ("stopping", True),
                            ("preview", False), ("stopped", False),
                            ("finished", False), ("error", False)):
            self.session.state = state
            self.assertEqual(self.session._route_view_is_follow(), want, state)

    # -- clamps ------------------------------------------------------------
    def test_min_clamp(self):
        camera = _Vec(0, 0, 0)
        got = self.session._route_thickness(
            camera, _Vec(0, 0, 0), _Vec(0, 0, 0), follow=False)
        self.assertEqual(got, session_runner.ROUTE_MIN_THICKNESS_M)

    def test_max_clamp(self):
        camera = _Vec(0, 0, 0)
        got = self.session._route_thickness(
            camera, _Vec(1e6, 0, 0), _Vec(1e6, 0, 0), follow=False)
        self.assertEqual(got, session_runner.ROUTE_MAX_THICKNESS_M)

    # -- constants ---------------------------------------------------------
    def test_pixel_calibration_constants(self):
        self.assertEqual(session_runner.ROUTE_LINE_PIXELS, 26.0)
        self.assertAlmostEqual(session_runner.ROUTE_FOCAL_PX, 1604.6, places=1)
        self.assertGreater(session_runner.ROUTE_OVERVIEW_LINE_PIXELS, 0.0)
        self.assertLess(session_runner.ROUTE_OVERVIEW_LINE_PIXELS,
                        session_runner.ROUTE_LINE_PIXELS)
        self.assertLess(session_runner.ROUTE_MIN_THICKNESS_M,
                        session_runner.ROUTE_MAX_THICKNESS_M)

    def test_fixed_world_width_constant_removed(self):
        self.assertFalse(hasattr(session_runner, "ROUTE_WIDTH_M"))

    def test_route_stays_on_the_road_surface(self):
        """路线必须贴地，不能悬空。

        抬升 1.5 m 时线正好在车身中部高度，实测会从车身中间穿过去；抬到
        0.05/0.10 会被车身正常遮挡（0.10 已由独立验收用同帧三色对照线证
        实）。另一头是路面：航点 z 与真实路面有起伏，抬升过小会让线的下缘
        被路面吃掉，实现方实测 0.02 时俯瞰视角断成几段（本轮未独立复验）。
        所以守住一个"贴地但不被路面吞掉"的窄区间，而不是钉死某个具体值。
        """
        self.assertGreaterEqual(session_runner.ROUTE_LIFT_M, 0.03)
        self.assertLessEqual(session_runner.ROUTE_LIFT_M, 0.15)
        self.assertEqual(session_runner.ROUTE_COLOR_RGB, (0, 235, 255))


if __name__ == "__main__":
    unittest.main()
