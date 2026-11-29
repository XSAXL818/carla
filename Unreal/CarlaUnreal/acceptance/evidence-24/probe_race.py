"""Acceptance-24 probe: can the pre-gate failure window be reproduced?

Mimics exactly what Session.preview()/_build_plan() did before the readiness gate:
load_world -> world.get_map() -> resolve the loop preset's waypoints from that
map object.  Read-only apart from load_world (which changes the world).

usage: probe_race.py single   # one cold client process, one load_world
       probe_race.py reload   # one cold client process, three load_worlds
"""
from __future__ import annotations

import json
import sys
import time

import carla

HOST, PORT = "127.0.0.1", 2000
MAP = "Town10HD_Opt"
ROUTE_JSON = (r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform"
              r"\Platform\backend\data\routes\Town10HD.json")

with open(ROUTE_JSON, encoding="utf-8") as fh:
    preset = json.load(fh)["presets"][0]
WPS = preset["waypoints"]
print(f"preset '{preset['id']}' {len(WPS)} waypoints, roads {preset['roads']}, "
      f"length {preset['length_m']} m")


def sample(m):
    topo = m.get_topology()
    ok = sum(1 for wp in WPS if m.get_waypoint_xodr(wp["road_id"], wp["lane_id"], wp["s"]) is not None)
    return len(topo), ok, len(WPS)


mode = sys.argv[1] if len(sys.argv) > 1 else "single"
client = carla.Client(HOST, PORT)
client.set_timeout(300.0)
print("server version:", client.get_server_version())

for i in range(1 if mode == "single" else 3):
    t0 = time.time()
    world = client.load_world(MAP)
    load_s = time.time() - t0
    m = world.get_map()
    t1 = time.time()
    topo, ok, n = sample(m)
    first_s = time.time() - t1
    print(f"iter {i}: load_world {load_s:.2f}s | immediately after get_map(): "
          f"roads_in_map={topo} waypoints_ok={ok}/{n} (sample {first_s:.3f}s)")
    t2 = time.time()
    needed = None
    while time.time() - t2 < 10.0:
        topo, ok, n = sample(m)
        if ok == n:
            needed = time.time() - t2
            break
    print(f"        all waypoints resolvable after {needed if needed is not None else '>10 s'} "
          f"(roads={topo}, ok={ok}/{n})")
    time.sleep(1.0)
print("done")
