"""Why do 14 of Town03's 48 'turns' preset waypoints not resolve? Ask the map.

Read-only: get_waypoint_xodr for every preset waypoint, and check whether the
road id exists in the loaded map's topology at all.
"""
import json
import urllib.request

import carla


def main():
    routes = json.loads(urllib.request.urlopen(
        "http://127.0.0.1:8765/maps/Town03/routes", timeout=15).read())
    preset = [p for p in routes["presets"] if p["id"] == "turns"][0]
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    world = client.get_world()
    m = world.get_map()
    roads = {}
    for wp in m.get_topology():
        roads.setdefault(wp[0].road_id, wp[0])
    print("map:", m.name, "topology road ids:", len(roads))
    bad = []
    for i, spec in enumerate(preset["waypoints"]):
        wp = m.get_waypoint_xodr(int(spec["road_id"]), int(spec["lane_id"]), float(spec["s"]))
        if wp is None:
            bad.append((i, spec["road_id"], spec["lane_id"], spec["s"]))
    print(f"preset waypoints: {len(preset['waypoints'])}  unresolved: {len(bad)}")
    for row in bad:
        print("   idx=%d road_id=%d lane=%d s=%.2f  road_in_topology=%s"
              % (row[0], row[1], row[2], row[3], row[1] in roads))


if __name__ == "__main__":
    main()
