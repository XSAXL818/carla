"""Capture frames from world cameras whose pose is recomputed from the live ego.

The client's get_actors() returns nothing on this server (API-version mismatch),
so cameras cannot be attached to the ego actor; instead each shot re-reads
/sessions/current and shoots within a few frames.

Usage: python shots2.py <outdir>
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


def shoot(world, pose, name, count=1, fov=90):
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", "1280")
    bp.set_attribute("image_size_y", "720")
    bp.set_attribute("fov", str(fov))
    tf = carla.Transform(
        carla.Location(x=pose["x"] / 100.0, y=pose["y"] / 100.0, z=pose["z"] / 100.0),
        carla.Rotation(pitch=pose["pitch"], yaw=pose["yaw"], roll=pose["roll"]))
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
            time.sleep(0.02)
    finally:
        cam.stop()
        cam.destroy()
    print(f"{name}: {len(saved)} frame(s)")
    return saved


def main():
    st = http("/sessions/current")
    if st["state"] not in ("running", "stopping"):
        raise SystemExit(f"session is {st['state']}, not running")
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    world = client.get_world()
    meta = []

    def fresh():
        s = http("/sessions/current")
        e = s["ego"]
        rad = math.radians(e["yaw"])
        fx, fy = math.cos(rad), math.sin(rad)
        rx, ry = -fy, fx
        return e, s, fx, fy, rx, ry

    def at(e, fx, fy, rx, ry, back, side, up, pitch, dyaw=0.0):
        return {"x": (e["x"] - fx * back + rx * side) * 100.0,
                "y": (e["y"] - fy * back + ry * side) * 100.0,
                "z": (e["z"] + up) * 100.0,
                "pitch": pitch, "yaw": e["yaw"] + dyaw, "roll": 0.0}

    for name, (back, side, up, pitch, dyaw, count) in {
        "06-chase": (12.0, 0.0, 18.0, -62.0, 0.0, 2),
        "07-low": (7.0, 0.0, 1.6, -8.0, 0.0, 3),
        "08-side": (0.0, 12.0, 1.2, -6.0, -90.0, 1),
        "09-grazing": (4.0, 0.0, 0.8, 0.0, 0.0, 1),
    }.items():
        e, s, fx, fy, rx, ry = fresh()
        pose = at(e, fx, fy, rx, ry, back, side, up, pitch, dyaw)
        files = shoot(world, pose, name + ".png", count)
        meta.append({"name": name, "files": files, "camera": pose, "ego": e,
                     "follow": s["cameras"]["follow"], "preview": s["cameras"]["preview"],
                     "state": s["state"], "sim_time": s["sim_time"]})

    with open(os.path.join(OUT, "shots2-meta.json"), "w") as f:
        json.dump(meta, f, indent=2)
    print("wrote shots2-meta.json")


if __name__ == "__main__":
    main()
