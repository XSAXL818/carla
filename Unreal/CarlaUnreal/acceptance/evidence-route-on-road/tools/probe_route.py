"""Draw the *old* 1.5 m lift along the exact route path, next to the product line.

The camera is spawned and warmed up first, then the probe is drawn and the very
next frames are saved -- the session redraws (and clears) the route once a
second, so the window is ~1 s.

Usage: python probe_route.py <out-prefix> <lift_m> <color r,g,b> [offset_m]
"""
import json
import math
import os
import sys
import time
import urllib.request

import carla

BASE = "http://127.0.0.1:8765"
PREFIX = sys.argv[1]
LIFT = float(sys.argv[2])
COLOR = tuple(int(c) for c in sys.argv[3].split(","))
SIDE = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0
MODE = sys.argv[5] if len(sys.argv) > 5 else "low"
W, H = 1280, 720


def http(path):
    with urllib.request.urlopen(BASE + path, timeout=60) as r:
        return json.loads(r.read().decode())


def main():
    st = http("/sessions/current")
    ego = st["ego"]
    plan = json.load(open("plan.json"))
    pts = plan["points"]
    # nearest plan index to the ego
    k = min(range(len(pts)),
            key=lambda i: (pts[i]["x"] - ego["x"]) ** 2 + (pts[i]["y"] - ego["y"]) ** 2)
    print(f"ego=({ego['x']:.2f},{ego['y']:.2f}) nearest plan idx={k} of {len(pts)}")

    rad = math.radians(ego["yaw"])
    fx, fy = math.cos(rad), math.sin(rad)
    rx, ry = -fy, fx
    back, up, pitch = (7.0, 1.6, -8.0) if MODE == "low" else (12.0, 18.0, -62.0)
    cam_pose = {
        "x": (ego["x"] - fx * back + rx * SIDE) * 100.0,
        "y": (ego["y"] - fy * back + ry * SIDE) * 100.0,
        "z": (ego["z"] + up) * 100.0,
        "pitch": pitch, "yaw": ego["yaw"], "roll": 0.0,
    }

    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    world = client.get_world()
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", str(W))
    bp.set_attribute("image_size_y", str(H))
    bp.set_attribute("fov", "90")
    tf = carla.Transform(
        carla.Location(x=cam_pose["x"] / 100.0, y=cam_pose["y"] / 100.0,
                       z=cam_pose["z"] / 100.0),
        carla.Rotation(pitch=cam_pose["pitch"], yaw=cam_pose["yaw"],
                       roll=cam_pose["roll"]))
    cam = world.spawn_actor(bp, tf)
    frames = []
    try:
        cam.listen(lambda img: frames.append(img))
        t0 = time.time()
        while len(frames) < 1 and time.time() - t0 < 10:
            time.sleep(0.02)
        # draw the probe along the route path, behind and ahead of the ego
        lo, hi = k + 1, min(len(pts), k + 15)
        drawn = 0
        for i in range(lo, hi - 1):
            a, b = pts[i], pts[i + 1]
            world.debug.draw_line(
                carla.Location(x=a["x"], y=a["y"], z=a["z"] + LIFT),
                carla.Location(x=b["x"], y=b["y"], z=b["z"] + LIFT),
                thickness=0.35, color=carla.Color(*COLOR, 255),
                life_time=10.0, persistent_lines=True)
            drawn += 1
        print(f"drew {drawn} segments at lift={LIFT} idx {lo}..{hi} color={COLOR}")
        start = len(frames)
        t0 = time.time()
        while len(frames) < start + 3 and time.time() - t0 < 10:
            time.sleep(0.02)
        saved = []
        for i, img in enumerate(frames[start:start + 3]):
            p = os.path.abspath(f"{PREFIX}-{i}.png")
            img.save_to_disk(p)
            saved.append((p, img.frame))
        print("saved", saved)
        with open(f"{PREFIX}-cam.json", "w") as f:
            json.dump(cam_pose, f)
        with open(f"{PREFIX}-ego.json", "w") as f:
            json.dump(ego, f)
    finally:
        cam.stop()
        cam.destroy()


if __name__ == "__main__":
    main()
