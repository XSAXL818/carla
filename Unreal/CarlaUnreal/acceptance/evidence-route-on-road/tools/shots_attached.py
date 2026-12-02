"""Capture frames from cameras attached to the ego (stable framing while it drives).

Usage: python shots_attached.py <outdir>

Writes shots plus ego.json / cameras.json so the analysis can project the route.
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


def find_ego(world, pose):
    best, bestd = None, 1e9
    for v in world.get_actors().filter("vehicle.*"):
        t = v.get_transform().location
        d = (t.x - pose["x"]) ** 2 + (t.y - pose["y"]) ** 2
        if d < bestd:
            best, bestd = v, d
    return best, math.sqrt(bestd)


def shoot(world, ego, local, name, count=1, fov=90):
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", "1280")
    bp.set_attribute("image_size_y", "720")
    bp.set_attribute("fov", str(fov))
    tf = carla.Transform(
        carla.Location(x=local["x"], y=local["y"], z=local["z"]),
        carla.Rotation(pitch=local["pitch"], yaw=local["yaw"], roll=local["roll"]))
    saved = []

    def on_image(img):
        if len(saved) >= count:
            return
        p = os.path.join(OUT, name if count == 1 else name.replace(".png", f"-{len(saved)}.png"))
        img.save_to_disk(p)
        saved.append(p)

    cam = world.spawn_actor(bp, tf, attach_to=ego)
    try:
        cam.listen(on_image)
        deadline = time.time() + 30
        while len(saved) < count and time.time() < deadline:
            time.sleep(0.03)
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
    ego, dist = find_ego(world, st["ego"])
    print("ego actor", ego.id, "dist_to_status_pose_m", round(dist, 3))
    bb = ego.bounding_box
    data = {
        "ego_id": ego.id,
        "bbox": {"extent": [bb.extent.x, bb.extent.y, bb.extent.z],
                 "location": [bb.location.x, bb.location.y, bb.location.z],
                 "rotation": [bb.rotation.pitch, bb.rotation.yaw, bb.rotation.roll]},
        "captured": [],
    }

    shots = [
        ("06-chase", {"x": -1200.0, "y": 0.0, "z": 1800.0, "pitch": -62.0, "yaw": 0.0, "roll": 0.0}, 2),
        ("07-low", {"x": -700.0, "y": 0.0, "z": 160.0, "pitch": -8.0, "yaw": 0.0, "roll": 0.0}, 3),
        ("08-side", {"x": 0.0, "y": 1200.0, "z": 120.0, "pitch": -6.0, "yaw": -90.0, "roll": 0.0}, 1),
        ("09-grazing", {"x": -400.0, "y": 0.0, "z": 80.0, "pitch": 0.0, "yaw": 0.0, "roll": 0.0}, 1),
    ]
    for name, local, count in shots:
        saved = shoot(world, ego, local, name + ".png", count)
        tf = ego.get_transform()
        data["captured"].append({
            "name": name,
            "files": saved,
            "local": local,
            "ego_world": {"x": tf.location.x, "y": tf.location.y, "z": tf.location.z,
                          "pitch": tf.rotation.pitch, "yaw": tf.rotation.yaw,
                          "roll": tf.rotation.roll},
        })
    with open(os.path.join(OUT, "capture-meta.json"), "w") as f:
        json.dump(data, f, indent=2)
    print("wrote capture-meta.json")


if __name__ == "__main__":
    main()
