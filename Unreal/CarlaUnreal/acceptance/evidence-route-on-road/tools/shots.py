"""Capture the acceptance shot series from the live session.

Usage: python shots.py <outdir>

Reads /sessions/current for the ego and camera poses, then takes:
  follow x3 (consecutive frames), low x3, side, grazing, overview
The session must already be running for the follow-calibrated line width.
"""
import json
import math
import os
import sys
import time
import urllib.request

import carla

BASE = "http://127.0.0.1:8765"
OUT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")


def http(path):
    with urllib.request.urlopen(BASE + path, timeout=60) as r:
        return json.loads(r.read().decode())


def shoot(world, pose, name, count=1):
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", "1280")
    bp.set_attribute("image_size_y", "720")
    bp.set_attribute("fov", "90")
    tf = carla.Transform(
        carla.Location(x=pose["x"] / 100.0, y=pose["y"] / 100.0,
                       z=pose["z"] / 100.0),
        carla.Rotation(pitch=pose["pitch"], yaw=pose["yaw"],
                       roll=pose["roll"]))
    saved = []

    def on_image(img):
        if len(saved) >= count:
            return
        p = os.path.join(OUT, name if count == 1 else name.replace(".png", f"-{len(saved)}.png"))
        img.save_to_disk(p)
        saved.append(p)

    cam = world.spawn_actor(bp, tf)
    try:
        cam.listen(on_image)
        deadline = time.time() + 30
        while len(saved) < count and time.time() < deadline:
            time.sleep(0.03)
    finally:
        cam.stop()
        cam.destroy()
    print(f"{name}: {len(saved)} frame(s) pose=({pose['x']:.1f},{pose['y']:.1f},{pose['z']:.1f})")
    return saved


def main():
    st = http("/sessions/current")
    if st["state"] != "running":
        raise SystemExit(f"session is {st['state']}, not running")
    ego = st["ego"]
    follow = st["cameras"]["follow"]
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    world = client.get_world()

    shoot(world, follow, "02-follow.png", 3)

    yaw = ego["yaw"]
    rad = math.radians(yaw)
    fx, fy = math.cos(rad), math.sin(rad)
    rx, ry = -fy, fx

    def at(back, side, up):
        return {"x": (ego["x"] - fx * back + rx * side) * 100.0,
                "y": (ego["y"] - fy * back + ry * side) * 100.0,
                "z": (ego["z"] + up) * 100.0,
                "pitch": 0.0, "yaw": yaw, "roll": 0.0}

    low = at(7.0, 0.0, 1.6)
    low["pitch"] = -8.0
    shoot(world, low, "03-low.png", 3)

    graze = at(4.0, 0.0, 0.8)
    graze["pitch"] = 0.0
    shoot(world, graze, "04-grazing.png", 2)

    side = {"x": (ego["x"] + rx * 12.0) * 100.0,
            "y": (ego["y"] + ry * 12.0) * 100.0,
            "z": (ego["z"] + 1.2) * 100.0,
            "pitch": -6.0, "yaw": yaw - 90.0, "roll": 0.0}
    shoot(world, side, "05-side.png", 1)

    print("ego:", {k: round(ego[k], 2) for k in ("x", "y", "z", "yaw", "speed_kmh")})
    print("follow:", {k: round(follow[k], 2) for k in ("x", "y", "z", "pitch")})


if __name__ == "__main__":
    main()
