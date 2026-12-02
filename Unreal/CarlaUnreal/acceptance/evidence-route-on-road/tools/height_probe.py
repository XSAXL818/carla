"""Measure the drawn band's height above the road surface, in metres.

For each plan point in view: project it at z (road), then look in the image
column for the cyan run nearest to the expected lift-0.10 projection, and
convert the run's top/centre row back to a height above the road using the
camera's perspective. Reports the distribution of those heights, plus what
1.5 m lift would predict.

Usage: python height_probe.py <image.png> <camera.json> <ego.json> [plan.json]
"""
import json
import math
import sys

import numpy as np
from PIL import Image

W, H, FOV = 1280, 720, 90.0
F = (W / 2.0) / math.tan(math.radians(FOV / 2.0))
RADIUS = 0.175  # ROUTE_LIFT_M=0.10 is a long way from this; band half-thickness


def mask_cyan(path):
    im = np.asarray(Image.open(path).convert("RGB")).astype(np.int16)
    r, g, b = im[:, :, 0], im[:, :, 1], im[:, :, 2]
    return (g > 160) & (b > 160) & (r < 160) & ((g - r) > 40) & ((b - r) > 40)


def basis(cam):
    yaw = math.radians(cam["yaw"])
    pitch = math.radians(cam["pitch"])
    cy, sy = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    fwd = np.array([cp * cy, cp * sy, sp])
    right = np.array([-sy, cy, 0.0])
    up = np.cross(fwd, right)
    c = np.array([cam["x"] / 100.0, cam["y"] / 100.0, cam["z"] / 100.0])
    return fwd, right, up, c


def project(fwd, right, up, c, pts):
    d = pts - c
    z = d @ fwd
    u = W / 2.0 + F * (d @ right) / np.maximum(z, 1e-6)
    v = H / 2.0 - F * (d @ up) / np.maximum(z, 1e-6)
    return u, v, z


def run_at_column(mask, uc, vguess, tol=60):
    col = int(round(uc))
    if col < 2 or col > W - 3:
        return None
    rows = np.nonzero(mask[:, col - 1:col + 2].any(axis=1))[0]
    if len(rows) == 0:
        return None
    # group contiguous rows, keep the run whose centre is closest to vguess
    runs, start = [], rows[0]
    for a, b in zip(rows[:-1], rows[1:]):
        if b - a > 2:
            runs.append((start, a))
            start = b
    runs.append((start, rows[-1]))
    runs = [r for r in runs if r[1] - r[0] >= 2]
    if not runs:
        return None
    best = min(runs, key=lambda r: abs((r[0] + r[1]) / 2.0 - vguess))
    if abs((best[0] + best[1]) / 2.0 - vguess) > tol:
        return None
    return best


def main():
    img, camf, egof = sys.argv[1], sys.argv[2], sys.argv[3]
    planf = sys.argv[4] if len(sys.argv) > 4 else "plan.json"
    cam = json.load(open(camf))
    ego = json.load(open(egof))
    plan = json.load(open(planf))
    pts = np.array([[p["x"], p["y"], p["z"]] for p in plan["points"]], dtype=float)
    mask = mask_cyan(img)
    fwd, right, up, c = basis(cam)

    out = []
    for lift in (0.10, 0.50, 1.00, 1.50):
        heights_top, heights_mid = [], []
        for p in pts:
            if math.hypot(p[0] - ego["x"], p[1] - ego["y"]) < 8.0:
                continue
            q = np.array([p[0], p[1], p[2] + lift])
            u, v, z = project(fwd, right, up, c, q[None, :])
            u, v, z = float(u[0]), float(v[0]), float(z[0])
            if z < 2 or not (40 < u < W - 40) or not (0 < v < H - 1):
                continue
            run = run_at_column(mask, u, v)
            if run is None:
                continue
            ur, vr, zr = project(fwd, right, up, c, p[None, :])
            vr, zr = float(vr[0]), float(zr[0])
            scale = zr / F  # metres per pixel at that depth
            heights_top.append((vr - run[0]) * scale)
            heights_mid.append((vr - (run[0] + run[1]) / 2.0) * scale)
        if heights_top:
            print(f"band drawn at lift={lift:.2f}: n={len(heights_top)} "
                  f"top_above_road median={np.median(heights_top):.2f}m "
                  f"p10={np.percentile(heights_top,10):.2f} p90={np.percentile(heights_top,90):.2f} | "
                  f"centre median={np.median(heights_mid):.2f}m")
        else:
            print(f"band drawn at lift={lift:.2f}: no column hits")
    print(f"(prediction: top ~= lift+{RADIUS:.3f} m, centre ~= lift)")


if __name__ == "__main__":
    main()
