"""The route hint must survive "run -> stop -> back to the configuration screen".

Round 17 defect: the teardown emptied ``_route_points``, so ``status().route``
answered ``visible false / points 0`` the instant a run ended. The client reads
exactly that field to decide whether to keep the drawn band, so the racing line
vanished from the configuration screen -- while the comment beside the code said
the opposite ("Keep the committed plan: the configuration screen keeps looking at
it after the run ends").

These tests pin the contract:

* a **finished** run keeps its polyline, and says so with ``from_last_run``;
* that kept route is *not* a live plan: no ego, so no pac-man cut;
* everything that is not a finished run (error, destroy from preview/created)
  still drops the polyline -- only the "back to config" case changed;
* re-selecting a route replaces it, so ``from_last_run`` goes back to false.

Runs under stdlib unittest because pytest is not installed in this environment:

    python -m unittest discover -s tests -v
"""
import threading
import unittest

from app import session_runner
from app.session_runner import Session


class _Vec:
    def __init__(self, x, y, z):
        self.x, self.y, self.z = float(x), float(y), float(z)


def _route_points():
    return [_Vec(0.0, 0.0, 0.5), _Vec(10.0, 0.0, 0.5), _Vec(20.0, 1.0, 0.5)]


def _status_session(state="stopped", points=None, renderer="racing"):
    """A Session that can answer status() *and* _release_carla().

    Only the route block is under test, but status() builds the whole document
    at once and _release_carla() walks the CARLA handles, so the fixture has to
    satisfy both. Everything it sets is the plain-data subset: no world, no
    client, no map -- exactly the state a torn-down session is in.
    """
    session = Session.__new__(Session)
    session.id = "20261205-route17"
    session.state = state
    session.error = None
    session.last_error = None
    session._load_timing = None
    session._tm_port = None
    session._tm_port_report = None
    session.map = None
    session.world = None
    session.ego = None
    session.agent = None
    session.client = None
    session.traffic_manager = None
    session._grp = None
    session.traffic = []
    session._traffic_report = []
    session.walkers = []
    session.tick = 0
    session.sim_time = 12.5
    session.show_route = True
    session._route_points = list(points if points is not None else _route_points())
    session._route_lane_widths = [3.5, 3.5, 3.5]
    session._route_lane_width_avg = 3.5
    session._route_color = None
    session._route_from_last_run = False
    session._route_draw_error = None
    session._route_redraw_pending = False
    session._route_clear_pending = False
    session._plan = []
    session._plan_snapshot = []
    session._plan_stats = {}
    session.route_waypoints = []
    session.spawn_pose = None
    session.preview_degraded = False
    session.run_degraded = False
    session.config = {
        "map": "Town10HD",
        "route": {"source": "custom",
                  "waypoints": [{"road_id": 1, "lane_id": -1, "s": 0.0},
                                {"road_id": 1, "lane_id": -1, "s": 20.0}]},
        "algorithm": {"id": "carla.behavior"},
    }
    session.sync_lost = False
    session.sync_lost_detail = None
    session.sync_reasserts = 0
    session.preview_camera = {}
    session._fixed_delta = None
    session.output_dir = ""
    session.stop_reason = "manual"
    session.max_duration_s = None
    session._arrival_stop_s = None
    session._arrived_reported = False
    session.events = []
    # What _release_carla walks: a dead tick thread and the stop event.
    session._stop_evt = threading.Event()
    session._thread = None
    session._closing = False
    session._ego_pose = lambda: None
    session.follow_camera = lambda ego=None: None
    session.measured_tick_hz = lambda: None
    session._target_pace_hz = lambda: 20.0
    session.actual_tick_interval_seconds = lambda: None
    return session


class RouteAfterStopTest(unittest.TestCase):
    def setUp(self):
        self._saved_width = session_runner._route_width_snapshot()
        session_runner._route_width_update({"renderer": "racing"})

    def tearDown(self):
        session_runner._route_width_update(self._saved_width)

    # -- 1. a finished run keeps the route --------------------------------
    def test_stopped_teardown_keeps_the_polyline(self):
        session = _status_session()
        session._release_carla()
        self.assertEqual(len(session._route_points), 3)
        # The widths belong to those points: a kept line without its lane
        # widths would draw at the session-average fallback for no reason.
        self.assertEqual(session._route_lane_widths, [3.5, 3.5, 3.5])
        self.assertAlmostEqual(session._route_lane_width_avg, 3.5, places=6)

    def test_stopped_status_still_reports_the_route(self):
        session = _status_session()
        session._release_carla()
        route = session.status()["route"]
        self.assertEqual(session.state, "stopped")
        self.assertTrue(route["visible"], "配置界面必须还能看到路线")
        self.assertEqual(route["points"], 3)
        self.assertTrue(route["from_last_run"])

    def test_kept_route_is_not_a_live_plan(self):
        for renderer, expected in (("racing", False), ("mesh", False), ("debug", False)):
            session_runner._route_width_update({"renderer": renderer})
            session = _status_session()
            session._release_carla()
            route = session.status()["route"]
            self.assertTrue(route["from_last_run"])
            self.assertEqual(route["pacman"], expected,
                             f"renderer={renderer}: 没有 ego，不能吃豆人")

    # -- 2. only "stopped" changed ----------------------------------------
    def test_error_still_drops_the_polyline(self):
        session = _status_session(state="error")
        session._release_carla()
        self.assertEqual(session._route_points, [])
        self.assertFalse(session._route_from_last_run)
        route = session.status()["route"]
        self.assertFalse(route["visible"])
        self.assertEqual(route["points"], 0)
        self.assertFalse(route["from_last_run"])

    def test_destroy_from_preview_still_drops_the_polyline(self):
        session = _status_session(state="preview")
        session._release_carla()
        self.assertEqual(session._route_points, [])
        self.assertFalse(session._route_from_last_run)

    def test_empty_route_keeps_the_flag_false(self):
        session = _status_session(points=[])
        session._release_carla()
        self.assertEqual(session._route_points, [])
        self.assertFalse(session._route_from_last_run)

    # -- 3. re-selecting a route replaces it ------------------------------
    def test_set_route_after_stop_clears_from_last_run(self):
        session = _status_session()
        session._release_carla()
        self.assertTrue(session.status()["route"]["from_last_run"])
        # No live map any more, so the new preset cannot be built here; the old
        # line must not be passed off as the new route either.
        route = session.set_route(preset_id="loop")["route"]
        self.assertFalse(route["from_last_run"])
        self.assertEqual(route["points"], 0)
        self.assertFalse(route["visible"])

    def test_reselecting_the_same_preset_keeps_the_line(self):
        session = _status_session()
        session.config["route"]["preset_id"] = "loop"
        session._release_carla()
        route = session.set_route(preset_id="loop")["route"]
        # Nothing was replaced, so the finished run's route is still the route.
        self.assertEqual(route["points"], 3)
        self.assertTrue(route["from_last_run"])

    def test_live_run_is_not_from_last_run(self):
        session = _status_session(state="running")
        route = session.status()["route"]
        self.assertEqual(route["points"], 3)
        self.assertTrue(route["visible"])
        self.assertFalse(route["from_last_run"])
        self.assertTrue(route["pacman"])


if __name__ == "__main__":
    unittest.main()
