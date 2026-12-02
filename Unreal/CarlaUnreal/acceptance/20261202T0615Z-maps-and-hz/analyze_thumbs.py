"""Read-only pixel analysis of map thumbnails fetched from the live backend."""
import glob
import json
import os
import sys
from collections import Counter

from PIL import Image

BG = (10, 16, 21)
ROAD = (92, 116, 136)
ROUTE = (0, 235, 255)
START = (34, 211, 166)
END = (255, 180, 84)


def lum(c):
    def ch(v):
        v /= 255.0
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    return 0.2126 * ch(c[0]) + 0.7152 * ch(c[1]) + 0.0722 * ch(c[2])


def contrast(a, b):
    la, lb = lum(a), lum(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def near(px, c, tol):
    return all(abs(px[i] - c[i]) <= tol for i in range(3))


def analyze(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    px = list(im.getdata())
    n = len(px)
    counts = Counter(px)
    exact_bg = counts[BG]
    exact_road = counts[ROAD]
    exact_route = counts[ROUTE]
    # tolerant classes (antialias / LANCZOS)
    tol_route = sum(1 for p in px if p[2] > 180 and p[1] > 150 and p[0] < 90)
    tol_road = sum(1 for p in px if near(p, ROAD, 18))
    tol_start = sum(1 for p in px if near(p, START, 40))
    tol_end = sum(1 for p in px if near(p, END, 40))
    # route mask signature: bbox + centroid + 4x4 occupancy grid, normalised
    xs, ys = [], []
    for i, p in enumerate(px):
        if p[2] > 180 and p[1] > 150 and p[0] < 90:
            xs.append(i % w)
            ys.append(i // w)
    sig = None
    if xs:
        grid = [[0] * 4 for _ in range(4)]
        for x, y in zip(xs, ys):
            grid[min(3, y * 4 // h)][min(3, x * 4 // w)] += 1
        sig = {
            "bbox": [min(xs), min(ys), max(xs), max(ys)],
            "centroid": [round(sum(xs) / len(xs), 1), round(sum(ys) / len(ys), 1)],
            "grid4x4": grid,
        }
    return {
        "file": os.path.basename(path),
        "size": [w, h],
        "unique_colours": len(counts),
        "bg_frac": round(exact_bg / n, 4),
        "road_exact_px": exact_road,
        "road_tol_px": tol_road,
        "route_exact_px": exact_route,
        "route_tol_px": tol_route,
        "start_px": tol_start,
        "end_px": tol_end,
        "contrast_road_vs_bg": round(contrast(ROAD, BG), 2),
        "contrast_route_vs_bg": round(contrast(ROUTE, BG), 2),
        "contrast_route_vs_road": round(contrast(ROUTE, ROAD), 2),
        "route_sig": sig,
    }


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else r"C:\Temp\acc-maps-hz\thumbs"
    out = []
    for p in sorted(glob.glob(os.path.join(root, "*.png"))):
        out.append(analyze(p))
    print(json.dumps(out, ensure_ascii=False, indent=1))
