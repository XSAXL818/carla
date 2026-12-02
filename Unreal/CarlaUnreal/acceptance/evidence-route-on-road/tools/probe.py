"""Draw controlled debug lines through the ego to test occlusion vs lift.

Reads the live ego pose and draws, at the ego's position:
  magenta  transverse, z + 0.05
  orange   transverse, z + 0.10
  yellow   transverse, z + 1.50
  green    longitudinal from ego forward 15 m, z + 0.10
All thickness 0.10 m, life 120 s.
"""
import json
import math
import sys

import carla

client = carla.Client("127.0.0.1", 2000)
client.set_timeout(30.0)
world = client.get_world()

ego = json.loads(sys.argv[1])
yaw = math.radians(ego["yaw"])
fx, fy = math.cos(yaw), math.sin(yaw)
rx, ry = -fy, fx
cx, cy, cz = ego["x"], ego["y"], ego["z"]


def loc(along, side, dz):
    return carla.Location(x=cx + fx * along + rx * side,
                          y=cy + fy * along + ry * side,
                          z=cz + dz)


def line(a, b, color, dz, life=120.0):
    world.debug.draw_line(a, b, thickness=0.10,
                          color=carla.Color(*color, 255),
                          life_time=life, persistent_lines=True)
    print(f"drew dz={dz} color={color}")


line(loc(0.0, -3.2, 0.0), loc(0.0, 3.2, 0.0), (255, 0, 255), 0.05)
line(loc(0.0, -3.2, 0.0), loc(0.0, 3.2, 0.0), (255, 128, 0), 0.10)
line(loc(0.0, -3.2, 0.0), loc(0.0, 3.2, 0.0), (255, 255, 0), 1.50)
line(loc(0.3, 0.0, 0.0), loc(15.0, 0.0, 0.0), (0, 255, 0), 0.10)
