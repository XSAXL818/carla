"""Draw transverse reference lines through the ego at known lifts and capture.

magenta z+0.05, orange z+0.10, yellow z+1.50 -- each spanning 3.2 m either side
of the ego, thickness 0.10 m.  Camera: 7 m behind, 1.6 m up, pitch -8.

Usage: python probe_car.py <prefix>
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


def http(path):
    with urllib.request.urlopen(BASE + path, timeout=60) as r:
        return json.loads(r.read().decode())


def main():
    st = http("/sessions/current")
    ego = st["ego"]
    cam_pose = {"x": (ego["x"] - math.cos(math.radians(ego["yaw"])) * 7.0) * 100.0,
                "y": (ego["y"] - math.sin(math.radians(ego["yaw"])) * 7.0) * 100.0,
                "z": (ego["z"] + 1.6) * 100.0,
                "pitch": -8.0, "yaw": ego["yaw"], "roll": 0.0}
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(30.0)
    world = client.get_world()
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", "1280")
    bp.set_attribute("image_size_y", "720")
    bp.set_attribute("fov", "90")
    cam = world.spawn_actor(bp, carla.Transform(
        carla.Location(x=cam_pose["x"] / 100.0, y=cam_pose["y"] / 100.0,
                       z=cam_pose["z"] / 100.0),
        carla.Rotation(pitch=cam_pose["pitch"], yaw=cam_pose["yaw"],
                       roll=cam_pose["roll"])))
    frames = []
    try:
        cam.listen(lambda img: frames.append(img))
        t0 = time.time()
        while len(frames) < 1 and time.time() - t0 < 10:
            time.sleep(0.02)
        yaw = math.radians(ego["yaw"])
        fx, fy = math.cos(yaw), math.sin(yaw)
        rx, ry = -fy, fx

        def pt(along, side, dz):
            return carla.Location(x=ego["x"] + fx * along + rx * side,
                                  y=ego["y"] + fy * along + ry * side,
                                  z=ego["z"] + dz)

        for dz, color in ((0.05, (255, 0, 255)), (0.10, (255, 140, 0)),
                          (1.50, (255, 255, 0))):
            world.debug.draw_line(pt(0.0, -3.2, dz), pt(0.0, 3.2, dz),
                                  thickness=0.10, color=carla.Color(*color, 255),
                                  life_time=10.0, persistent_lines=True)
        world.debug.draw_line(pt(0.3, 0.0, 0.10), pt(12.0, 0.0, 0.10),
                              thickness=0.10, color=carla.Color(0, 255, 0, 255),
                              life_time=10.0, persistent_lines=True)
        print("drew transverse 0.05/0.10/1.50 + longitudinal 0.10")
        start = len(frames)
        t0 = time.time()
        while len(frames) < start + 2 and time.time() - t0 < 10:
            time.sleep(0.02)
        for i, img in enumerate(frames[start:start + 2]):
            p = os.path.abspath(f"{PREFIX}-{i}.png")
            img.save_to_disk(p)
            print(p, img.frame)
        json.dump({"cam": cam_pose, "ego": ego}, open(f"{PREFIX}-meta.json", "w"))
    finally:
        cam.stop()
        cam.destroy()


if __name__ == "__main__":
    main()
