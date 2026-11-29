"""How many preset waypoints resolve on the map the backend actually loaded? (read-only)

The PM's problem 2 is about cold-start route planning. This probe separates a
route-preset data problem from a cold-start race: it resolves every preset
waypoint of the loaded map with get_waypoint_xodr and counts the None results.
"""
import json
import urllib.request

import carla

MAP = "Town03"


def main():
    routes = json.loads(urllib.request.urlopen(
        f"http://127.0.0.1:8765/maps/{MAP}/routes", timeout=15).read())
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    m = client.get_world().get_map()
    print("map:", m.name)
    for p in routes["presets"]:
        bad = sum(1 for w in p["waypoints"]
                  if m.get_waypoint_xodr(int(w["road_id"]), int(w["lane_id"]), float(w["s"])) is None)
        print(f"preset {p['id']:9s} waypoints={len(p['waypoints']):2d} unresolved={bad}")


if __name__ == "__main__":
    main()
