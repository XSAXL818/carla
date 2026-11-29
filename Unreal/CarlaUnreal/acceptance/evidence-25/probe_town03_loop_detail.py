"""Characterise the Town03 preset mismatch precisely (read-only).

For the 'loop' preset, report each waypoint's road/lane/s, whether that road id
exists in the loaded map at all, and whether some other lane of the same road
resolves at the same s. Tells apart "presets were generated from a different
map" from "presets store a lane id the map does not have".
"""
import json
import urllib.request

import carla

MAP = "Town03"
PRESET = "loop"


def main():
    routes = json.loads(urllib.request.urlopen(
        f"http://127.0.0.1:8765/maps/{MAP}/routes", timeout=15).read())
    preset = [p for p in routes["presets"] if p["id"] == PRESET][0]
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    m = client.get_world().get_map()
    roads = {}
    for wp in m.get_topology():
        roads.setdefault(wp[0].road_id, set()).add(wp[0].lane_id)
    print("map:", m.name, "roads in topology:", len(roads))
    for i, spec in enumerate(preset["waypoints"]):
        rid, lane, s = int(spec["road_id"]), int(spec["lane_id"]), float(spec["s"])
        same = m.get_waypoint_xodr(rid, lane, s) is not None
        lanes = sorted(roads.get(rid, ()))
        other = None
        for alt in lanes:
            if alt != lane and m.get_waypoint_xodr(rid, alt, s) is not None:
                other = alt
                break
        print(f"idx={i:2d} road={rid:5d} lane={lane:2d} s={s:7.2f} "
              f"resolves={same} road_in_topology={rid in roads} lanes={lanes} "
              f"resolves_with_lane={other}")


if __name__ == "__main__":
    main()
