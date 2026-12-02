"""Perpendicular ribbon-width estimate from each PNG, independent of the
implementer's 2*area/perimeter metric.

For a ribbon of width w whose centreline makes an angle theta with the image
x-axis, a horizontal chord through it has length L = w / |sin(theta)|.
Taking the mid-point of the longest cyan run on each row gives the local
centreline; dx_mid/dy there gives cot(theta), hence
    w = L * 1 / sqrt(1 + (dx_mid/dy)^2).
Same camera and route in all five frames, so the angles are near-identical and
the five w values are directly comparable.

Limits: where two strands of the route touch (wide settings) the longest run
spans both, so those rows are skipped by the run-count guard; curved sections
make dx/dy approximate. The estimate is reported with the raw numbers so the
reader can judge it.
"""
import json
import pathlib

import numpy as np
from PIL import Image

EV = pathlib.Path(__file__).resolve().parent
NAMES = ["01_pixels_26_12", "02_pixels_8_4", "03_pixels_60_30",
         "04_lane_ratio_010", "05_lane_ratio_050"]
EXPECTED = {"01_pixels_26_12": 65.11, "02_pixels_8_4": 21.70,
            "03_pixels_60_30": 162.78, "04_lane_ratio_010": 4.51,
            "05_lane_ratio_050": 22.53}
BAND = list(range(600, 701, 2))


def longest_run(row):
    best, start = (0, 0, 0), None
    for i, v in enumerate(row):
        if v and start is None:
            start = i
        elif not v and start is not None:
            if i - start > best[0]:
                best = (i - start, start, i)
            start = None
    if start is not None and len(row) - start > best[0]:
        best = (len(row) - start, start, len(row))
    return best  # length, x0, x1


out = {}
for name in NAMES:
    img = np.asarray(Image.open(EV / f"{name}.png").convert("RGB")).astype(int)
    r, g, b = img[:, :, 0], img[:, :, 1], img[:, :, 2]
    mask = (r <= 110) & (g >= 150) & (b >= 150) & (b >= g)
    mids, lens = {}, {}
    for y in BAND:
        L, x0, x1 = longest_run(mask[y])
        if L:
            mids[y] = (x0 + x1) / 2.0
            lens[y] = L
    est = []
    for y in BAND:
        if y not in mids:
            continue
        dy = 4
        if y - dy in mids and y + dy in mids and lens[y] >= 8:
            dxdy = (mids[y + dy] - mids[y - dy]) / (2 * dy)
            w = lens[y] / np.sqrt(1.0 + dxdy ** 2)
            est.append((y, lens[y], round(dxdy, 3), round(w, 1)))
    ws = [e[3] for e in est]
    out[name] = {"expected_px": EXPECTED[name],
                 "median_w_px": round(float(np.median(ws)), 1) if ws else None,
                 "n_rows": len(ws),
                 "samples": est[:8] + est[-4:] if len(est) > 12 else est}
    print(name, "expected", EXPECTED[name], "median_w", out[name]["median_w_px"],
          "n", len(ws), "first/last samples", out[name]["samples"][:4])

(EV / "accept_width_own.json").write_text(
    json.dumps(out, ensure_ascii=False, indent=2), encoding="utf-8")
