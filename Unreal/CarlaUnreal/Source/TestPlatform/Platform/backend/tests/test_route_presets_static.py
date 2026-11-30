"""Static check: every shipped preset waypoint resolves against its own .xodr.

This is the cheap, server-free half of the route-preset verification. It applies
the *backend's* judgement -- ``Session._spec_travel_sign`` for the direction,
then a driving lane of that direction at ``(road, s)`` -- to the preset files in
``data/routes/`` and their OpenDRIVE maps, without a CARLA server.

The criterion mirrors ``Session._waypoint_at`` exactly:

* a concrete ``lane_id`` is accepted when that lane exists at ``s``, is
  ``driving`` and travels the route's way;
* otherwise the same ``(1..6, -1..-6)`` probe must find a driving lane on the
  route's side;
* ``lane_id == 0`` is the generator's sentinel and always goes through the probe
  (it is never a real lane).

It also checks that ``index.json`` still lists every map file and that the two
agree on preset ids and waypoint counts -- the failure mode exercised when one
map is regenerated with ``--limit`` and the index is written back.

Runs under stdlib unittest (pytest is not installed here):

    python -m unittest discover -s tests -v
"""
import importlib.util
import json
import unittest
from pathlib import Path

from app import paths
from app.session_runner import Session

_TOOLS = Path(__file__).resolve().parents[2] / "tools"
_PROBE_LANES = (1, 2, 3, 4, 5, 6, -1, -2, -3, -4, -5, -6)

# Documented residuals, not a preset-corruption allowance: the generator emits
# an entry and an exit control point at S_MARGIN (1 m) from both ends, so on a
# connector road shorter than 2 m both points clamp to opposite ends and their
# *ordering* no longer encodes the traversal direction (Town06 road 69 is
# 0.996 m long, traversed -1, lane 3; Town15 road 181 is 0.02 m). The backend
# cannot infer that direction from the points and the only driving lanes there
# face the other way, so those points stay unresolvable. It is a
# tools/gen_route_presets.py edge case, outside this change; every other preset
# must resolve 100%, and a change in these numbers must be re-measured before
# the map is updated.
_KNOWN_PARTIAL = {
    ("Town06", "arterial"): (40, 42),
    ("Town06", "cross"): (72, 74),
    ("Town12", "cross"): (36, 38),      # Town12 is not offered by the picker
    ("Town15", "arterial"): (44, 48),   # Town15 is not offered by the picker
    ("Town15", "cross"): (120, 138),    # Town15 is not offered by the picker
}


def _load_generator():
    spec = importlib.util.spec_from_file_location(
        "gen_route_presets", _TOOLS / "gen_route_presets.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _lane_table(sections, road_id, s):
    """The lane table of the lane section containing ``s`` (same rule as lane_at)."""
    entries = sections.get(road_id) or []
    if not entries:
        return {}
    table = entries[0][1]
    for s0, candidate in entries:
        if s0 <= s:
            table = candidate
        else:
            break
    return table


def _drivable(table, lane_id, sign):
    kind = table.get(lane_id)
    if kind != "driving":
        return False
    return sign is None or (lane_id < 0) == (sign > 0)


def _static_resolves(sections, spec, sign):
    """Would ``Session._waypoint_at`` resolve this spec on this map?"""
    road_id, lane_id, s = int(spec["road_id"]), int(spec["lane_id"]), float(spec["s"])
    table = _lane_table(sections, road_id, s)
    if lane_id not in (0, None) and _drivable(table, lane_id, sign):
        return True
    return any(_drivable(table, lane, sign) for lane in _PROBE_LANES)


def _lane_types(table):
    seen = []
    for lane_id, kind in table.items():
        name = kind.upper()
        if name not in seen:
            seen.append(name)
    return "/".join(seen) if seen else "NONE"


class RoutePresetsStaticTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not paths.MAPS_DIR.is_dir():
            raise unittest.SkipTest(f"no maps root at {paths.MAPS_DIR}")
        cls.gen = _load_generator()
        cls.route_files = sorted(
            p for p in paths.ROUTES_DIR.glob("*.json") if p.name != "index.json")

    def _sections(self, cache, xodr_rel):
        if xodr_rel not in cache:
            cache[xodr_rel] = self.gen.parse_xodr(str(paths.MAPS_DIR / xodr_rel))
        return cache[xodr_rel]

    def test_every_waypoint_resolves_statically(self):
        cache = {}
        failures = []
        totals = []
        for route_file in self.route_files:
            data = json.loads(route_file.read_text(encoding="utf-8"))
            sections = self._sections(cache, data["xodr"])[3]
            for preset in data["presets"]:
                specs = preset["waypoints"]
                resolved = 0
                for i, spec in enumerate(specs):
                    sign = Session._spec_travel_sign(specs, i)
                    if _static_resolves(sections, spec, sign):
                        resolved += 1
                    elif len(failures) < 10:
                        table = _lane_table(
                            sections, int(spec["road_id"]), float(spec["s"]))
                        failures.append(
                            f"{data['map']}/{preset['id']} wp{i} "
                            f"road={spec['road_id']} lane={spec['lane_id']} "
                            f"s={spec['s']} lanes={_lane_types(table)} sign={sign}")
                totals.append(f"{data['map']}/{preset['id']} {resolved}/{len(specs)}")
                known = _KNOWN_PARTIAL.get((data["map"], preset["id"]))
                if known is not None:
                    self.assertEqual(
                        (resolved, len(specs)), known,
                        f"{data['map']}/{preset['id']}: documented partial rate changed; "
                        "update _KNOWN_PARTIAL only after re-measuring")
                else:
                    self.assertEqual(
                        resolved, len(specs),
                        "unresolvable preset waypoints: " + "; ".join(failures))
        self.assertTrue(totals)
        print("\nstatic preset resolution: " + ", ".join(totals))

    def test_index_lists_every_map_and_matches_its_file(self):
        index = json.loads(
            (paths.ROUTES_DIR / "index.json").read_text(encoding="utf-8"))
        maps = index["maps"]
        on_disk = {p.stem for p in self.route_files}
        self.assertEqual(set(maps), on_disk,
                         "index.json and data/routes/*.json disagree")
        for name, entry in maps.items():
            data = json.loads(
                (paths.ROUTES_DIR / f"{name}.json").read_text(encoding="utf-8"))
            self.assertEqual(
                [p["id"] for p in data["presets"]],
                [p["id"] for p in entry["presets"]],
                f"{name}: index.json preset ids are stale")
            self.assertEqual(
                [len(p["waypoints"]) for p in data["presets"]],
                [p["waypoints"] for p in entry["presets"]],
                f"{name}: index.json waypoint counts are stale")


if __name__ == "__main__":
    unittest.main()
