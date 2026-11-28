"""Calibrate the vehicle card camera: framing, exposure, and silhouette mask.

Sweeps candidate camera poses and post-process profiles for one vehicle and
reports, per candidate:

  * the projected oriented bounding box (a guaranteed outer bound of the car)
  * the instance-segmentation silhouette box, once it has actually rendered
  * luminance stats inside the silhouette

Everything is measured after a warm-up, because both the auto exposure and the
segmentation pass return unusable data on the first frames of a new camera.

    python calibrate.py --vehicle vehicle.tesla.model3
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


def settle(g: Grabber, frames: int, timeout: float = 12.0) -> int:
    target = g.serial + frames
    deadline = time.time() + timeout
    while g.serial < target and time.time() < deadline:
        time.sleep(0.02)
    return g.serial


def rgb_of(image) -> np.ndarray:
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    return raw.reshape(image.height, image.width, 4)[:, :, 2::-1].astype(np.float32)


def seg_of(image) -> np.ndarray:
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    return raw.reshape(image.height, image.width, 4).astype(np.uint32)


def silhouette(seg: np.ndarray, actor_id: int) -> np.ndarray | None:
    """Best-effort decode of the instance-segmentation id for one actor."""
    schemes = {
        "r|g<<8": seg[:, :, 0] | (seg[:, :, 1] << 8),
        "b|g<<8": seg[:, :, 2] | (seg[:, :, 1] << 8),
        "r|g<<8|b<<16": seg[:, :, 0] | (seg[:, :, 1] << 8) | (seg[:, :, 2] << 16),
        "b|g<<8|r<<16": seg[:, :, 2] | (seg[:, :, 1] << 8) | (seg[:, :, 0] << 16),
    }
    best = None
    for name, packed in schemes.items():
        m = packed == actor_id
        if best is None or m.sum() > best[1].sum():
            best = (name, m)
    return best[1] if best[1].sum() >= 64 else None


def pose_for(spot, distance, lateral, height, target_z, extra_pitch):
    cam_world = spot.transform(carla.Location(x=distance, y=lateral, z=height))
    target = spot.transform(carla.Location(x=0.0, z=target_z))
    d = target - cam_world
    yaw = math.degrees(math.atan2(d.y, d.x))
    pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y))) + extra_pitch
    return carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))


def project_obb(vehicle, cam_tf, width, height, fov):
    bb = vehicle.bounding_box
    vt = vehicle.get_transform()
    inv = np.array(cam_tf.get_inverse_matrix(), dtype=np.float64).reshape(4, 4)
    focal = (width * 0.5) / math.tan(math.radians(fov) * 0.5)
    us, vs = [], []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                p = bb.location + carla.Location(x=sx * bb.extent.x, y=sy * bb.extent.y, z=sz * bb.extent.z)
                w = vt.transform(p)
                v = inv @ np.array([w.x, w.y, w.z, 1.0])
                if v[0] <= 1e-3:
                    return None
                us.append(width * 0.5 + focal * (v[1] / v[0]))
                vs.append(height * 0.5 - focal * (v[2] / v[0]))
    return min(us), min(vs), max(us), max(vs)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicle", default="vehicle.tesla.model3")
    ap.add_argument("--width", type=int, default=288)
    ap.add_argument("--height", type=int, default=162)
    ap.add_argument("--save-prefix", default=None)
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

    shoot = carla.WeatherParameters()
    shoot.sun_altitude_angle = 26.0
    shoot.sun_azimuth_angle = 130.0
    shoot.cloudiness = 55.0
    shoot.fog_density = 0.0
    shoot.fog_distance = 0.0
    shoot.fog_falloff = 0.0
    shoot.wetness = 0.0
    shoot.precipitation = 0.0
    shoot.precipitation_deposits = 0.0
    shoot.mie_scattering_scale = 0.03
    shoot.rayleigh_scattering_scale = 0.02
    world.set_weather(shoot)
    time.sleep(0.8)

    lib = world.get_blueprint_library()
    spots = world.get_map().get_spawn_points()
    spot = spots[len(spots) // 2]
    vehicle = world.try_spawn_actor(lib.find(args.vehicle), spot)
    if vehicle is None:
        print("spawn failed")
        return 2
    vehicle.set_simulate_physics(False)
    time.sleep(0.4)

    # (label, distance, lateral, height, target_z, extra_pitch, fov, profile)
    candidates = [
        ("A ship-current",   6.6, -5.2, 2.6, 0.85, 0.0, 36, ""),
        ("B 3q-low-8.0",     8.0, -2.6, 1.45, 0.75, 0.0, 36, ""),
        ("C 3q-low-7.0",     7.0, -2.2, 1.30, 0.72, 0.0, 36, ""),
        ("D 3q-low-6.2",     6.2, -1.9, 1.20, 0.70, 0.0, 40, ""),
        ("E 3q-low-7.5-f32", 7.5, -2.4, 1.35, 0.72, 0.0, 32, ""),
        ("F 3q-clean-7.0",   7.0, -2.2, 1.30, 0.72, 0.0, 36, "AutomotiveHDRClean"),
        ("G 3q-clean-7.5",   7.5, -2.4, 1.35, 0.72, 0.0, 34, "AutomotiveHDRClean"),
    ]

    cams = []
    try:
        for label, dist, lat, hgt, tz, ep, fov, profile in candidates:
            view = pose_for(spot, dist, lat, hgt, tz, ep)
            def make(kind):
                b = lib.find(kind)
                b.set_attribute("image_size_x", str(args.width))
                b.set_attribute("image_size_y", str(args.height))
                if kind == "sensor.camera.rgb":
                    b.set_attribute("fov", str(fov))
                    if profile and b.has_attribute("post_process_profile"):
                        b.set_attribute("post_process_profile", profile)
                c = world.try_spawn_actor(b, view)
                if c is not None:
                    cams.append(c)
                return c

            rgb_cam = make("sensor.camera.rgb")
            seg_cam = make("sensor.camera.instance_segmentation")
            rg, sg = Grabber(), Grabber()
            rgb_cam.listen(rg)
            seg_cam.listen(sg)
            settle(rg, 14)
            settle(sg, 14)

            rgb = rgb_of(rg.image)
            mask = silhouette(seg_of(sg.image), vehicle.id)
            obb = project_obb(vehicle, rgb_cam.get_transform(), args.width, args.height, fov)
            lum = 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]

            print(f"\n{label}  d={dist} lat={lat} h={hgt} fov={fov} profile={profile or '(default)'}")
            if obb:
                print(f"  obb  x[{obb[0]:.0f},{obb[2]:.0f}] y[{obb[1]:.0f},{obb[3]:.0f}] "
                      f"w={(obb[2]-obb[0])/args.width*100:.1f}% h={(obb[3]-obb[1])/args.height*100:.1f}% "
                      f"centre ({(obb[0]+obb[2])/2/args.width*100:.1f}%,{(obb[1]+obb[3])/2/args.height*100:.1f}%)")
            if mask is not None:
                ys, xs = np.nonzero(mask)
                inside = lum[mask]
                print(f"  seg  {int(mask.sum())} px  x[{xs.min()},{xs.max()}] y[{ys.min()},{ys.max()}] "
                      f"w={(xs.max()-xs.min()+1)/args.width*100:.1f}% h={(ys.max()-ys.min()+1)/args.height*100:.1f}% "
                      f"centre ({(xs.min()+xs.max())/2/args.width*100:.1f}%,{(ys.min()+ys.max())/2/args.height*100:.1f}%)")
                print(f"  lum  mean {inside.mean():.1f} p50 {np.percentile(inside,50):.1f} "
                      f"p95 {np.percentile(inside,95):.1f} blown {(inside>=250).mean()*100:.1f}% "
                      f"crushed {(inside<=5).mean()*100:.1f}%")
            else:
                print(f"  seg  no silhouette; frame lum mean {lum.mean():.1f} "
                      f"p95 {np.percentile(lum,95):.1f} blown {(rgb>=250).mean()*100:.1f}%")

            if args.save_prefix:
                from PIL import Image
                Image.fromarray(rgb.astype(np.uint8)).save(f"{args.save_prefix}-{label.split()[0]}.png")

            for c in (rgb_cam, seg_cam):
                c.stop(); c.destroy(); cams.remove(c)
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
