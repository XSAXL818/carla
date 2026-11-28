"""Reproduce the shipped turntable loop and measure every frame.

The shipped `render_vehicle_turntable.py` spawns a camera, then for each of 16
turntable angles waits for the *next* frame and saves it. This script runs that
same sequence and prints luminance stats per frame, so the over-exposure can be
attributed to a specific frame index instead of guessed at.

    python probe_loop.py --vehicle vehicle.tesla.model3
"""
from __future__ import annotations

import argparse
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


def wait_frame(g, previous, timeout=4.0):
    deadline = time.time() + timeout
    while g.serial <= previous and time.time() < deadline:
        time.sleep(0.02)
    return g.serial


def stats(image):
    a = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    a = a.reshape(image.height, image.width, 4)[:, :, 2::-1].astype(np.float32)
    lum = 0.2126 * a[:, :, 0] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 2]
    return dict(mean=lum.mean(), p5=np.percentile(lum, 5), p50=np.percentile(lum, 50),
                p95=np.percentile(lum, 95), blown=(a >= 250).mean() * 100,
                crushed=(a <= 5).mean() * 100)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicle", default="vehicle.tesla.model3")
    ap.add_argument("--frames", type=int, default=16)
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

    # exactly the weather the shipped script sets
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

    local = carla.Location(x=6.6, y=-5.2, z=2.6)
    cam_world = spot.transform(local)
    target = spot.transform(carla.Location(x=0.3, z=0.85))
    d = target - cam_world
    import math
    yaw = math.degrees(math.atan2(d.y, d.x))
    pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y)))
    view = carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))

    bp = lib.find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", "288")
    bp.set_attribute("image_size_y", "162")
    bp.set_attribute("fov", "36")
    cam = world.try_spawn_actor(bp, view)
    g = Grabber()
    cam.listen(g)

    print(f"vehicle {args.vehicle}   camera {local}  pitch {pitch:.1f}  yaw {yaw:.1f}")
    serial = 0
    for i in range(args.frames):
        angle = 360.0 * i / args.frames
        vehicle.set_transform(carla.Transform(
            spot.location,
            carla.Rotation(pitch=0.0, yaw=spot.rotation.yaw + angle, roll=0.0)))
        serial = wait_frame(g, serial)
        if g.image is None:
            continue
        st = stats(g.image)
        print(f"  frame {i:02d}  mean {st['mean']:6.1f}  p5 {st['p5']:6.1f}  p50 {st['p50']:6.1f}  "
              f"p95 {st['p95']:6.1f}  blown {st['blown']:5.1f}%  crushed {st['crushed']:5.1f}%")

    cam.stop(); cam.destroy(); vehicle.destroy()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
