"""Solve a per-vehicle camera distance that frames the car to a target size.

A single fixed camera distance cannot work: the fleet spans a 4.7 m Tesla to an
8.6 m firetruck, so a distance that fills the frame with a Tesla crops the
firetruck. This computes, for each vehicle, the distance at which the car's
projected oriented bounding box (an outer bound of its silhouette) reaches a
target fraction of the frame across all 16 turntable angles, and reports the
resulting margins so a mask can be sized from numbers.

    python fit_camera.py --target-width 0.68 --target-height 0.76
"""
from __future__ import annotations

import argparse
import math
import time

import carla
import numpy as np

WIDTH, HEIGHT = 288, 162
BEARING_DEG = 38.0   # 3/4 front, measured from the car's forward axis


def obb_local(vehicle):
    bb = vehicle.bounding_box
    return bb


def project(bb, cam_local, fov, bearing_rad):
    """Project the car's OBB, seen from a camera at `cam_local`, for one yaw.

    Everything is in the car's own frame, so this is independent of where the
    car happens to be spawned.
    """
    focal = (WIDTH * 0.5) / math.tan(math.radians(fov) * 0.5)
    # camera -> car transform: camera sits at cam_local looking at the body
    tx, ty, tz = bb.location.x, bb.location.y, bb.location.z
    cx, cy, cz = cam_local
    forward = np.array([tx - cx, ty - cy, tz - cz])
    dist = np.linalg.norm(forward)
    if dist < 1e-6:
        return None
    forward /= dist
    world_up = np.array([0.0, 0.0, 1.0])
    right = np.cross(forward, world_up)
    n = np.linalg.norm(right)
    if n < 1e-9:
        return None
    right /= n
    up = np.cross(right, forward)

    # the car is rotated by bearing_rad about its own origin, so rotate the
    # OBB corners in the opposite direction into the camera's frame
    cos_b, sin_b = math.cos(-bearing_rad), math.sin(-bearing_rad)
    us, vs = [], []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                px = bb.location.x + sx * bb.extent.x
                py = bb.location.y + sy * bb.extent.y
                pz = bb.location.z + sz * bb.extent.z
                # rotate about the car's origin (0,0)
                rx = px * cos_b - py * sin_b
                ry = px * sin_b + py * cos_b
                rel = np.array([rx - cx, ry - cy, pz - cz])
                depth = float(np.dot(rel, forward))
                if depth <= 1e-3:
                    return None
                us.append(WIDTH * 0.5 + focal * float(np.dot(rel, right)) / depth)
                vs.append(HEIGHT * 0.5 - focal * float(np.dot(rel, up)) / depth)
    return min(us), min(vs), max(us), max(vs)


def bounds_for(bb, dist, fov, frames):
    """Worst-case frame bounds over every turntable angle, at one distance."""
    half_h = bb.extent.z
    cam_z = bb.location.z + 0.30 * (2.0 * half_h)
    br = math.radians(BEARING_DEG)
    cam = (dist * math.cos(br), -dist * math.sin(br), cam_z)
    minx = miny = 1e9
    maxx = maxy = -1e9
    for i in range(frames):
        b = project(bb, cam, fov, math.radians(360.0 * i / frames))
        if b is None:
            return None
        minx = min(minx, b[0]); miny = min(miny, b[1])
        maxx = max(maxx, b[2]); maxy = max(maxy, b[3])
    return minx, miny, maxx, maxy


def solve(bb, fov, frames, tw, th):
    """Smallest distance whose worst-case projection fits both targets."""
    lo, hi = 2.0, 60.0
    best = None
    for _ in range(40):
        mid = (lo + hi) * 0.5
        b = bounds_for(bb, mid, fov, frames)
        if b is None:
            lo = mid
            continue
        w = (b[2] - b[0]) / WIDTH
        h = (b[3] - b[1]) / HEIGHT
        if w <= tw and h <= th:
            best = (mid, b, w, h)
            hi = mid
        else:
            lo = mid
    return best


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--fov", type=float, default=36.0)
    ap.add_argument("--frames", type=int, default=16)
    ap.add_argument("--target-width", type=float, default=0.68)
    ap.add_argument("--target-height", type=float, default=0.76)
    args = ap.parse_args(argv)

    vehicles = [
        "vehicle.tesla.model3", "vehicle.lincoln.mkz", "vehicle.ue4.audi.tt",
        "vehicle.ue4.mercedes.ccc", "vehicle.nissan.patrol", "vehicle.dodge.charger",
        "vehicle.mini.cooper", "vehicle.kia.niro", "vehicle.fuso.mitsubishi",
        "vehicle.taxi.ford", "vehicle.ue4.ford.mustang", "vehicle.ue4.chevrolet.impala",
        "vehicle.ue4.ford.crown", "vehicle.sprinter.mercedes", "vehicle.ambulance.ford",
        "vehicle.dodgecop.charger", "vehicle.carlacola.actors", "vehicle.firetruck.actors",
    ]

    client = carla.Client(args.host, args.port)
    client.set_timeout(30.0)
    world = client.get_world()
    lib = world.get_blueprint_library()
    spots = world.get_map().get_spawn_points()
    base = spots[len(spots) // 2]

    print(f"fov={args.fov} frames={args.frames} targets w<={args.target_width} h<={args.target_height}")
    print(f"{'vehicle':32s} {'d':>6s} {'W%':>6s} {'H%':>6s}  {'L':>5s} {'R':>5s} {'T':>5s} {'B':>5s}")
    worst = None
    for vid in vehicles:
        vehicle = None
        for cand in sorted(spots, key=lambda p: p.location.distance(base.location))[:8]:
            vehicle = world.try_spawn_actor(lib.find(vid), cand)
            if vehicle is not None:
                break
        if vehicle is None:
            print(f"{vid:32s}  spawn failed")
            continue
        vehicle.set_simulate_physics(False)
        time.sleep(0.15)
        try:
            bb = vehicle.bounding_box
            r = solve(bb, args.fov, args.frames, args.target_width, args.target_height)
            if r is None:
                print(f"{vid:32s}  no solution")
                continue
            d, b, w, h = r
            print(f"{vid:32s} {d:6.2f} {w*100:6.1f} {h*100:6.1f}  "
                  f"{b[0]:5.1f} {WIDTH-b[2]:5.1f} {b[1]:5.1f} {HEIGHT-b[3]:5.1f}")
            if worst is None or b[0] < worst[1][0]:
                worst = (vid, b, d)
        finally:
            vehicle.destroy()

    if worst:
        vid, b, d = worst
        print(f"\nworst left margin: {vid} at d={d:.2f} -> x_min {b[0]:.1f}px, "
              f"y_min {b[1]:.1f}px, x_max {b[2]:.1f}px, y_max {b[3]:.1f}px")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
