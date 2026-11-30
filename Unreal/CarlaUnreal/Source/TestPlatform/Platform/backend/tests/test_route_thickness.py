"""Regression tests for the fixed-width route overlay.

Before this change the overlay was sized per view: pixel-adaptive from the map
overview (falling back to 8.5 m when the pose was unreadable) and a fixed world
width in the chase view. The overview and follow cameras must now draw the same
*world* width, so the width must not depend on camera pose, distance or view
state. These tests pin that: every input yields ROUTE_WIDTH_M.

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

    def _assert_fixed(self, *args, **kwargs):
        self.assertEqual(self.session._route_thickness(*args, **kwargs),
                         session_runner.ROUTE_WIDTH_M)

    def test_camera_none(self):
        self._assert_fixed(None, _Vec(0, 0, 0), _Vec(10, 0, 0))

    def test_near_segment_10m(self):
        camera = _Vec(0, 0, 0)
        self._assert_fixed(camera, _Vec(5, 0, 0), _Vec(10, 0, 0))

    def test_far_segment_600m(self):
        camera = _Vec(0, 0, 600)
        self._assert_fixed(camera, _Vec(300, 0, 0), _Vec(600, 0, 0))

    def test_follow_true(self):
        self._assert_fixed(_Vec(0, 0, 20), _Vec(0, 0, 0), _Vec(10, 0, 0),
                           follow=True)

    def test_follow_false(self):
        self._assert_fixed(_Vec(0, 0, 600), _Vec(0, 0, 0), _Vec(10, 0, 0),
                           follow=False)

    def test_width_is_the_agreed_follow_width(self):
        self.assertEqual(session_runner.ROUTE_WIDTH_M, 0.35)

    def test_adaptive_constants_removed(self):
        for name in (
            "ROUTE_LINE_PIXELS", "ROUTE_VIEWPORT_W_PX",
            "ROUTE_MIN_THICKNESS_M", "ROUTE_MAX_THICKNESS_M",
            "ROUTE_FALLBACK_THICKNESS_M", "ROUTE_MAX_LINE_PIXELS",
            "ROUTE_FOLLOW_WIDTH_M",
        ):
            self.assertFalse(hasattr(session_runner, name), name)

    def test_lift_and_color_unchanged(self):
        self.assertEqual(session_runner.ROUTE_LIFT_M, 1.5)
        self.assertEqual(session_runner.ROUTE_COLOR_RGB, (0, 235, 255))


if __name__ == "__main__":
    unittest.main()
