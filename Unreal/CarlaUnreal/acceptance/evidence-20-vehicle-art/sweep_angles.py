"""Pick the camera distance / mask inset from measurements, not impressions.

For each candidate (distance, lateral, height, fov) and each of the 16 turntable
angles, this projects the vehicle's oriented bounding box into the frame. The
projected OBB is an outer bound of the car's silhouette, so:

  * max over angles of the box width  -> how much of the frame the car fills
  * max over angles of the box bounds  -> the smallest inset a mask must leave
    clear so that no car pixel can ever be clipped

Reports a table so the distance and the mask geometry can be chosen from numbers.

    python sweep_angles.py --vehicles vehicle.tesla.model3 vehicle.firetruck.actors
"""
from __future__ import annotations

import argparse
import math
import time

import carla
import numpy as np

WIDTH, HEIGHT = 288, 162


def pose_for(spot, distance, lateral, height, target_z):
    cam_world = spot.transform(carla.Location(x=distance, y=lateral, z=height))
    target = spot.transform(carla.Location(x=0.0, z=target_z))
    d = target - cam_world
    yaw = math.degrees(math.atan2(d.y, d.x))
    pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y)))
    return carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))


def project_obb(vehicle, cam_tf, fov):
    bb = vehicle.bounding_box
    vt = vehicle.get_transform()
    inv = np.array(cam_tf.get_inverse_matrix(), dtype=np.float64).reshape(4, 4)
    focal = (WIDTH * 0.5) / math.tan(math.radians(fov) * 0.5)
    us, vs = [], []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                p = bb.location + carla.Location(x=sx * bb.extent.x, y=sy * bb.extent.y, z=sz * bb.extent.z)
                w = vt.transform(p)
                v = inv @ np.array([w.x, w.y, w.z, 1.0])
                if v[0] <= 1e-3:
                    return None
                us.append(WIDTH * 0.5 + focal * (v[1] / v[0]))
                vs.append(HEIGHT * 0.5 - focal * (v[2] / v[0]))
    return min(us), min(vs), max(us), max(vs)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicles", nargs="*", default=[
        "vehicle.tesla.model3", "vehicle.dodge.charger",
        "vehicle.firetruck.actors", "vehicle.sprinter.mercedes"])
    ap.add_argument("--frames", type=int, default=16)
    args = ap.parse_args(argv)

    client = carla.Client(args.host, args.port)
    client.set_timeout(30.0)
    world = client.get_world()

    lib = world.get_blueprint_library()
    spots = world.get_map().get_spawn_points()
    base = spots[len(spots) // 2]

    candidates = [
        ("d8.0 lat-2.6 h1.45 f36", 8.0, -2.6, 1.45, 0.75, 36),
        ("d7.6 lat-2.5 h1.40 f36", 7.6, -2.5, 1.40, 0.75, 36),
        ("d7.2 lat-2.3 h1.35 f36", 7.2, -2.3, 1.35, 0.74, 36),
        ("d8.4 lat-2.7 h1.50 f34", 8.4, -2.7, 1.50, 0.76, 34),
        ("d8.0 lat-2.6 h1.45 f32", 8.0, -2.6, 1.45, 0.75, 32),
    ]

    for vid in args.vehicles:
        vehicle = None
        for cand in sorted(spots, key=lambda p: p.location.distance(base.location))[:8]:
            vehicle = world.try_spawn_actor(lib.find(vid), cand)
            if vehicle is not None:
                spot = cand
                break
        if vehicle is None:
            print(f"{vid}: spawn failed")
            continue
        vehicle.set_simulate_physics(False)
        time.sleep(0.25)
        print(f"\n=== {vid}  (bbox extent "
              f"{vehicle.bounding_box.extent.x*2:.2f} x {vehicle.bounding_box.extent.y*2:.2f} m)")
        try:
            for label, dist, lat, hgt, tz, fov in candidates:
                cam = pose_for(spot, dist, lat, hgt, tz)
                minx = miny = 1e9
                maxx = maxy = -1e9
                widest = 0.0
                for i in range(args.frames):
                    angle = 360.0 * i / args.frames
                    vehicle.set_transform(carla.Transform(
                        spot.location,
                        carla.Rotation(pitch=0.0, yaw=spot.rotation.yaw + angle, roll=0.0)))
                    b = project_obb(vehicle, cam, fov)
                    if b is None:
                        continue
                    minx = min(minx, b[0]); miny = min(miny, b[1])
                    maxx = max(maxx, b[2]); maxy = max(maxy, b[3])
                    widest = max(widest, b[2] - b[0])
                print(f"  {label}: widest {widest/WIDTH*100:5.1f}% of frame width | "
                      f"x[{minx:6.1f},{maxx:6.1f}] y[{miny:6.1f},{maxy:6.1f}] | "
                      f"margins L{minx:5.1f} R{WIDTH-maxx:5.1f} T{miny:5.1f} B{HEIGHT-maxy:5.1f}")
        finally:
            vehicle.destroy()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
