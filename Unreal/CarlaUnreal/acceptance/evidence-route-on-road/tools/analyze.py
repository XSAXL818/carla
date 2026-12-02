"""Quantify how high the drawn route sits above the road.

Projects the session plan points (xfers, metres) at several z lifts into a
captured frame and measures the distance from each projection to the nearest
cyan pixel. The lift whose projections land on the cyan band is the lift the
line is actually drawn at.

Usage: python analyze.py <image.png> <camera-json> <ego-json> [plan.json]
camera-json = {"x","y","z"(cm),"pitch","yaw","roll"}; ego-json = {"x","y","z"(m),...}
"""
import json
import math
import sys

import numpy as np
from PIL import Image

W, H, FOV = 1280, 720, 90.0
F = (W / 2.0) / math.tan(math.radians(FOV / 2.0))


def mask_cyan(path):
    im = np.asarray(Image.open(path).convert("RGB")).astype(np.int16)
    r, g, b = im[:, :, 0], im[:, :, 1], im[:, :, 2]
    return (g > 160) & (b > 160) & (r < 160) & ((g - r) > 40) & ((b - r) > 40)


def project(cam, pts):
    yaw = math.radians(cam["yaw"])
    pitch = math.radians(cam["pitch"])
    cy, sy = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    fwd = np.array([cp * cy, cp * sy, sp])
    right = np.array([-sy, cy, 0.0])
    up = np.cross(fwd, right)
    c = np.array([cam["x"] / 100.0, cam["y"] / 100.0, cam["z"] / 100.0])
    d = pts - c
    z = d @ fwd
    u = W / 2.0 + F * (d @ right) / np.maximum(z, 1e-6)
    v = H / 2.0 - F * (d @ up) / np.maximum(z, 1e-6)
    return u, v, z


def nearest_cyan_dist(mask, u, v):
    ys, xs = np.nonzero(mask)
    pix = np.stack([xs, ys], axis=1).astype(float)
    out = []
    for uu, vv in zip(u, v):
        out.append(np.min(np.hypot(pix[:, 0] - uu, pix[:, 1] - vv)))
    return np.array(out)


def main():
    img, camf, egof = sys.argv[1], sys.argv[2], sys.argv[3]
    planf = sys.argv[4] if len(sys.argv) > 4 else "plan.json"
    cam = json.load(open(camf))
    ego = json.load(open(egof))
    plan = json.load(open(planf))
    pts = np.array([[p["x"], p["y"], p["z"]] for p in plan["points"]], dtype=float)
    mask = mask_cyan(img)
    ex, ey, ez = ego["x"], ego["y"], ego["z"]
    near_ego = np.hypot(pts[:, 0] - ex, pts[:, 1] - ey) < 10.0
    print(f"{img}: cyan px={int(mask.sum())} ego=({ex:.2f},{ey:.2f},{ez:.2f}) "
          f"cam=({cam['x']:.0f},{cam['y']:.0f},{cam['z']:.0f} pitch={cam['pitch']}) "
          f"plan pts={len(pts)} near-ego-excluded={int(near_ego.sum())}")
    for lift in (0.0, 0.10, 0.20, 0.50, 1.00, 1.50):
        q = pts.copy()
        q[:, 2] += lift
        u, v, z = project(cam, q)
        ok = (z > 1.0) & (u >= 0) & (u < W) & (v >= 0) & (v < H) & ~near_ego
        if ok.sum() == 0:
            continue
        d = nearest_cyan_dist(mask, u[ok], v[ok])
        share = float((d < 4.0).mean())
        print(f"  lift={lift:4.2f} n={int(ok.sum()):3d} median={np.median(d):6.1f}px "
              f"p90={np.percentile(d, 90):6.1f}px within4px={share*100:5.1f}%")


if __name__ == "__main__":
    main()
