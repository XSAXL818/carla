"""Validate `show_only_actor_ids` as an exact per-pixel car silhouette.

If a camera restricted to one actor renders that actor on a black background,
then every non-black pixel IS the car - an exact silhouette with no decoder
guesswork. That is what the mask needs in order to prove it never clips the car.

This renders the same view twice (normal, and car-only) and reports whether the
car-only pass really isolates the car, plus the exact silhouette bbox.

    python probe_isolate.py --vehicle vehicle.tesla.model3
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


def rgb_of(image):
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    return raw.reshape(image.height, image.width, 4)[:, :, 2::-1].astype(np.float32)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicle", default="vehicle.tesla.model3")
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

    cam_world = spot.transform(carla.Location(x=12.2, y=-4.0, z=2.2))
    target = spot.transform(carla.Location(x=0.0, z=0.9))
    d = target - cam_world
    yaw = math.degrees(math.atan2(d.y, d.x))
    pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y)))
    view = carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))

    cams = []
    try:
        def shot(label, extra):
            b = lib.find("sensor.camera.rgb")
            b.set_attribute("image_size_x", "288")
            b.set_attribute("image_size_y", "162")
            b.set_attribute("fov", "36")
            for k, v in extra.items():
                b.set_attribute(k, v)
            c = world.try_spawn_actor(b, view)
            if c is None:
                print(f"{label}: spawn failed")
                return None
            cams.append(c)
            g = Grabber()
            c.listen(g)
            settle(g, 16)
            c.stop(); c.destroy(); cams.remove(c)
            return rgb_of(g.image) if g.image else None

        plain = shot("plain", {})
        only = shot("only", {"show_only_actor_ids": str(vehicle.id)})
        if plain is None or only is None:
            return 3

        lum_only = 0.2126 * only[:, :, 0] + 0.7152 * only[:, :, 1] + 0.0722 * only[:, :, 2]
        mask = lum_only > 6.0
        ys, xs = np.nonzero(mask)
        print(f"vehicle {args.vehicle} id={vehicle.id}")
        print(f"  car-only: {int(mask.sum())} px of {288*162} ({mask.mean()*100:.1f}%)")
        if mask.sum():
            print(f"  bbox x[{xs.min()},{xs.max()}] y[{ys.min()},{ys.max()}] "
                  f"w={(xs.max()-xs.min()+1)/288*100:.1f}% h={(ys.max()-ys.min()+1)/162*100:.1f}%")
            print(f"  touches edges: left={xs.min()==0} right={xs.max()==287} "
                  f"top={ys.min()==0} bottom={ys.max()==161}")

        lum_plain = 0.2126 * plain[:, :, 0] + 0.7152 * plain[:, :, 1] + 0.0722 * plain[:, :, 2]
        inside = lum_plain[mask] if mask.sum() else np.array([0.0])
        print(f"  plain inside silhouette: mean {inside.mean():.1f} p50 {np.percentile(inside,50):.1f} "
              f"p95 {np.percentile(inside,95):.1f} blown {(inside>=250).mean()*100:.1f}% "
              f"crushed {(inside<=5).mean()*100:.1f}%")

        if args.save_prefix:
            from PIL import Image
            Image.fromarray(plain.astype(np.uint8)).save(f"{args.save_prefix}-plain.png")
            Image.fromarray(only.astype(np.uint8)).save(f"{args.save_prefix}-only.png")
            over = plain.astype(np.uint8).copy()
            over[mask] = (over[mask] * 0.45 + np.array([255, 30, 30]) * 0.55).astype(np.uint8)
            Image.fromarray(over).save(f"{args.save_prefix}-silhouette.png")
            print("  saved", args.save_prefix)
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
