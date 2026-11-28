"""Find a silhouette source that actually works in this build.

`postprocess_vehicle_art.py` currently masks with a fixed ellipse, which clips the
car. A real cut-out would be better, so this probes every candidate source and
reports which one yields a usable per-pixel car mask:

  1. instance_segmentation  (id packed in RGB)
  2. semantic_segmentation  (class palette colour)
  3. rgb with show_only_tags (car on a flat background)
  4. normals / depth        (geometry-based)

    python probe_silhouette.py --vehicle vehicle.tesla.model3
"""
from __future__ import annotations

import argparse
import math
import time

import carla
import numpy as np


class Grabber:
    def __init__(self) -> None:
        self.image = None
        self.serial = 0

    def __call__(self, image) -> None:
        self.image = image
        self.serial += 1


def settle(g, frames, timeout=15.0):
    target = g.serial + frames
    deadline = time.time() + timeout
    while g.serial < target and time.time() < deadline:
        time.sleep(0.02)


def rgba_of(image):
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    return raw.reshape(image.height, image.width, 4)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicle", default="vehicle.tesla.model3")
    args = ap.parse_args(argv)

    client = carla.Client(args.host, args.port)
    client.set_timeout(30.0)
    world = client.get_world()
    s = world.get_settings()
    if s.synchronous_mode:
        s.synchronous_mode = False
        s.fixed_delta_seconds = 0.0
        world.apply_settings(s)
        time.sleep(0.5)

    lib = world.get_blueprint_library()
    spots = world.get_map().get_spawn_points()
    spot = spots[len(spots) // 2]
    vehicle = world.try_spawn_actor(lib.find(args.vehicle), spot)
    if vehicle is None:
        print("spawn failed")
        return 2
    vehicle.set_simulate_physics(False)
    time.sleep(0.4)

    cam_world = spot.transform(carla.Location(x=7.0, y=-2.2, z=1.3))
    target = spot.transform(carla.Location(x=0.0, z=0.72))
    d = target - cam_world
    yaw = math.degrees(math.atan2(d.y, d.x))
    pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y)))
    view = carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))

    cams = []
    try:
        def probe(label, kind, extra=None):
            b = lib.find(kind)
            b.set_attribute("image_size_x", "288")
            b.set_attribute("image_size_y", "162")
            if kind == "sensor.camera.rgb":
                b.set_attribute("fov", "36")
            for k, v in (extra or {}).items():
                if b.has_attribute(k):
                    b.set_attribute(k, v)
            c = world.try_spawn_actor(b, view)
            if c is None:
                print(f"\n{label}: SPAWN FAILED")
                return
            cams.append(c)
            g = Grabber()
            c.listen(g)
            settle(g, 16)
            if g.image is None:
                print(f"\n{label}: NO IMAGE")
                return
            a = rgba_of(g.image)
            print(f"\n{label}  ({kind})")
            print(f"  unique per channel: {[len(np.unique(a[:, :, ch])) for ch in range(4)]}")
            print(f"  centre px RGBA {a[81, 144].tolist()}")
            if kind == "sensor.camera.rgb":
                lum = 0.2126 * a[:, :, 2] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 0]
                print(f"  lum mean {lum.mean():.1f}  dark(<12) {(lum < 12).mean()*100:.1f}%  "
                      f"bright(>240) {(lum > 240).mean()*100:.1f}%")
            else:
                packed = a[:, :, 0].astype(np.uint32) | (a[:, :, 1].astype(np.uint32) << 8)
                hits = int((packed == vehicle.id).sum())
                print(f"  actor_id={vehicle.id}  id-hits {hits}")
                # top colours
                flat = a[:, :, :3].reshape(-1, 3)
                uniq, counts = np.unique(flat, axis=0, return_counts=True)
                order = np.argsort(-counts)[:5]
                for i in order:
                    print(f"    colour {uniq[i].tolist()}  {counts[i]} px")
            c.stop(); c.destroy(); cams.remove(c)

        probe("1 instance_segmentation", "sensor.camera.instance_segmentation")
        probe("2 semantic_segmentation", "sensor.camera.semantic_segmentation")
        probe("3 rgb show_only_tags", "sensor.camera.rgb", {"show_only_tags": "vehicle"})
        probe("4 rgb show_only_actor_ids", "sensor.camera.rgb", {"show_only_actor_ids": str(vehicle.id)})
        probe("5 normals", "sensor.camera.normals")
    finally:
        for c in cams:
            try:
                c.stop(); c.destroy()
            except Exception:
                pass
        try:
            vehicle.destroy()
        except Exception:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
