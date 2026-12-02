"""Continuity + flicker metrics for the cyan route line.

continuity <image> <cam.json> <ego.json> [plan.json]
    projects the plan at 0.10 m, asks whether a cyan pixel is within 5 px,
    skips the stretch occluded by the ego (25 m arc around it)
flicker <a.png> <b.png> [...]
    cyan-mask IoU and pixel-count ratio between consecutive frames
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


def continuity(img, camf, egof, planf):
    cam = json.load(open(camf))
    ego = json.load(open(egof))
    pts = np.array([[p["x"], p["y"], p["z"] + 0.10]
                    for p in json.load(open(planf))["points"]], dtype=float)
    mask = mask_cyan(img)
    u, v, z = project(cam, pts)
    ok = (z > 2) & (u >= 1) & (u < W - 1) & (v >= 1) & (v < H - 1)
    near = np.hypot(pts[:, 0] - ego["x"], pts[:, 1] - ego["y"]) < 25.0
    hits, gaps, run, longest, start = [], 0, 0, 0, None
    for i in range(len(pts)):
        if not ok[i] or near[i]:
            continue
        ui, vi = int(round(u[i])), int(round(v[i]))
        hit = mask[max(0, vi - 5):vi + 6, max(0, ui - 5):ui + 6].any()
        hits.append((i, hit))
        if hit:
            run = 0
        else:
            run += 1
            if run > longest:
                longest, start = run, i - run + 1
    if not hits:
        print(f"{img}: no samples")
        return
    covered = sum(1 for _, h in hits if h) / len(hits)
    print(f"{img}: sampled={len(hits)} covered={covered*100:.1f}% "
          f"longest_gap={longest} samples ending idx={start}")


def flicker(paths):
    masks = [mask_cyan(p) for p in paths]
    for i in range(len(masks) - 1):
        a, b = masks[i], masks[i + 1]
        inter = np.logical_and(a, b).sum()
        union = np.logical_or(a, b).sum()
        print(f"{paths[i]} vs {paths[i+1]}: px {int(a.sum())} -> {int(b.sum())} "
              f"IoU={inter/max(union,1):.3f}")


if __name__ == "__main__":
    if sys.argv[1] == "continuity":
        continuity(*sys.argv[2:])
    else:
        flicker(sys.argv[2:])
