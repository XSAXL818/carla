"""Attach a transient RGB camera at a panel pose and save frames.

Usage: python capture.py '<pose-json>' <out.png> [count] [interval_s]
Pose is in the panel's unit: centimetres, degrees.
"""
import json
import os
import sys
import time

import carla

POSE = json.loads(sys.argv[1])
OUT = sys.argv[2]
COUNT = int(sys.argv[3]) if len(sys.argv) > 3 else 1
INTERVAL = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0
FOV = "90"

client = carla.Client("127.0.0.1", 2000)
client.set_timeout(30.0)
world = client.get_world()

bp = world.get_blueprint_library().find("sensor.camera.rgb")
bp.set_attribute("image_size_x", "1280")
bp.set_attribute("image_size_y", "720")
bp.set_attribute("fov", FOV)

tf = carla.Transform(
    carla.Location(x=POSE["x"] / 100.0, y=POSE["y"] / 100.0, z=POSE["z"] / 100.0),
    carla.Rotation(pitch=POSE["pitch"], yaw=POSE["yaw"], roll=POSE["roll"]),
)

frames = []
err = []


def on_image(image):
    try:
        idx = len(frames)
        path = OUT if COUNT == 1 else OUT.replace(".png", f"-{idx}.png")
        path = os.path.abspath(path)
        image.save_to_disk(path)
        frames.append((image.frame, path))
    except Exception as exc:  # noqa: BLE001
        err.append(f"{type(exc).__name__}: {exc}")


cam = world.spawn_actor(bp, tf)
try:
    cam.listen(on_image)
    deadline = time.time() + 60
    while len(frames) < COUNT and time.time() < deadline:
        time.sleep(0.05)
finally:
    try:
        cam.stop()
    finally:
        cam.destroy()

for f, p in frames:
    print(f"saved {p} frame={f}")
if len(frames) < COUNT:
    print(f"SHORT: got {len(frames)}/{COUNT} err={err}")
    sys.exit(2)
