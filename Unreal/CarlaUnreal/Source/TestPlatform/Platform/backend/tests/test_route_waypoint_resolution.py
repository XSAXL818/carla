"""Regression tests for preset-waypoint resolution and its failure message.

Two defects are pinned here:

* the map-readiness probe only asked "does this lane exist?" while the real
  resolution asks "is it a Driving lane travelling the route's way?" -- so a
  preset whose first lane was a shoulder waited out the whole 30 s readiness
  timeout on every plan;
* when *no* waypoint resolved, the failure surfaced much later as the generic
  "路线计划为空：无法确定主车出生位姿" from ``_spawn_ego()``, which named neither
  the preset nor the broken road.

The tests use a fake map and a fake ``carla.LaneType`` so they need no server
and no engine. Runs under stdlib unittest (pytest is not installed here):

    python -m unittest discover -s tests -v
"""
import types
import unittest
from unittest import mock

from app import session_runner
from app.session_runner import Session, SessionError

_FAKE_CARLA = types.SimpleNamespace(
    LaneType=types.SimpleNamespace(
        Driving="Driving", Shoulder="Shoulder", Sidewalk="Sidewalk",
        NONE="NONE"))


class _Waypoint:
    def __init__(self, lane_id, lane_type):
        self.lane_id = lane_id
        self.lane_type = lane_type


class _FakeMap:
    """``get_waypoint_xodr`` lookup keyed by (road, lane, s)."""

    def __init__(self, lanes):
        self.lanes = lanes
        self.calls = []

    def get_waypoint_xodr(self, road_id, lane_id, s):
        self.calls.append((int(road_id), int(lane_id), round(float(s), 3)))
        return self.lanes.get((int(road_id), int(lane_id), round(float(s), 3)))

    def get_topology(self):
        return [(1, 2)]


def _spec(road=53, lane=-1, s=1.0):
    return {"road_id": road, "lane_id": lane, "s": s}


class RouteWaypointResolutionTest(unittest.TestCase):
    def _session(self, specs, lanes):
        # Bypass __init__: resolution is pure given map + specs + config.
        session = Session.__new__(Session)
        session.id = "test"
        session.sim_time = 0.0
        session.events = []
        session.map = _FakeMap(lanes)
        session.route_waypoints = specs
        session.config = {"route": {"preset_id": "loop"}}
        return session

    def _patch(self, timeout=0.0):
        return mock.patch.multiple(
            session_runner,
            _carla=lambda: _FAKE_CARLA,
            MAP_READY_TIMEOUT_S=timeout,
            MAP_READY_POLL_S=0.0)

    def test_probe_and_full_resolution_share_one_predicate(self):
        """The poll evaluates the *same* call the full walk uses (index 0)."""
        specs = [_spec(s=1.0), _spec(s=9.0)]
        resolved = _Waypoint(-1, "Driving")
        lanes = {(53, -1, 1.0): resolved, (53, -1, 9.0): resolved}
        session = self._session(specs, lanes)
        seen = []
        original = session._resolve_waypoint_spec

        def spy(specs_arg, index):
            seen.append(index)
            return original(specs_arg, index)

        session._resolve_waypoint_spec = spy
        with self._patch():
            got, ready = session._wait_for_map_ready()

        self.assertTrue(ready)
        self.assertEqual(got, [resolved, resolved])
        # One poll (index 0), then the full resolution over both specs.
        self.assertEqual(seen, [0, 0, 1])

    def test_non_driving_first_lane_does_not_satisfy_the_probe(self):
        """A shoulder where the preset expects a driving lane is not "ready".

        Before the fix the raw ``get_waypoint_xodr() is not None`` probe passed
        here and the mismatch only showed up in the full resolution.
        """
        specs = [_spec(s=1.0), _spec(s=9.0)]
        lanes = {(53, -1, 1.0): _Waypoint(-1, "Shoulder"),
                 (53, 1, 1.0): _Waypoint(1, "Sidewalk")}
        session = self._session(specs, lanes)
        with self._patch():
            with self.assertRaises(SessionError) as caught:
                session._wait_for_map_ready()
        self.assertIn("Shoulder", str(caught.exception))
        self.assertIsNone(session._resolve_route_waypoints()[0])

    def test_all_failed_error_names_preset_road_lane_s_and_lane_types(self):
        specs = [_spec(s=1.0)] + [_spec(s=float(s)) for s in range(2, 19)]
        lanes = {(53, -1, 1.0): _Waypoint(-1, "Shoulder"),
                 (53, 1, 1.0): _Waypoint(1, "Sidewalk")}
        session = self._session(specs, lanes)
        with self._patch():
            with self.assertRaises(SessionError) as caught:
                session._wait_for_map_ready()
        message = str(caught.exception)
        self.assertIn("'loop'", message)
        self.assertIn("18 个航点全部无法解析", message)
        self.assertIn("road=53", message)
        self.assertIn("lane=-1", message)
        self.assertIn("s=1.0", message)
        self.assertIn("Shoulder", message)
        self.assertIn("Sidewalk", message)
        self.assertIn("gen_route_presets.py", message)

    def test_partial_failure_returns_the_list_without_raising(self):
        specs = [_spec(s=1.0), _spec(s=9.0)]
        lanes = {(53, -1, 1.0): _Waypoint(-1, "Driving")}
        session = self._session(specs, lanes)
        with self._patch():
            got, ready = session._wait_for_map_ready()
        self.assertTrue(ready)
        self.assertIsNotNone(got[0])
        self.assertIsNone(got[1])

    def test_sentinel_lane_falls_back_to_a_driving_lane_of_the_right_way(self):
        """lane_id 0 (old generator sentinel) still resolves via the probe."""
        # Route travels -s here (s 9 -> 1), so only the left lane (+1) matches.
        specs = [_spec(lane=0, s=9.0), _spec(lane=0, s=1.0)]
        lanes = {(53, 1, 9.0): _Waypoint(1, "Driving"),
                 (53, 1, 1.0): _Waypoint(1, "Driving"),
                 (53, -1, 9.0): _Waypoint(-1, "Driving"),
                 (53, -1, 1.0): _Waypoint(-1, "Driving")}
        session = self._session(specs, lanes)
        with self._patch():
            got, ready = session._wait_for_map_ready()
        self.assertTrue(ready)
        self.assertEqual([wp.lane_id for wp in got], [1, 1])
    def test_missing_map_is_not_reported_as_a_preset_problem(self):
        """No map means a connection problem; the preset message would mislead."""
        specs = [_spec(s=1.0), _spec(s=9.0)]
        session = self._session(specs, {})
        session.map = None
        with self._patch():
            got, ready = session._wait_for_map_ready()
        self.assertFalse(ready)
        self.assertEqual(got, [None, None])


if __name__ == "__main__":
    unittest.main()
