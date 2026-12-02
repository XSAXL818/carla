"""Independent acceptance measurement of the five route-width PNGs.

Written by the acceptance agent; does NOT import or reuse the implementer's
width_metrics.py. Method:
  * cyan mask: r<=110 and g>=150 and b>=150 and b>=g (deliberately a little
    looser than the implementer's, to test the result is not threshold-tuned);
  * cyan pixel count per image (area is proportional to ribbon width because
    the camera, route and resolution are identical across the five frames);
  * longest horizontal cyan run on a fixed set of rows, and the count of cyan
    pixels per row.
Limitation: the route is a curved ribbon, so a horizontal chord is longer than
the perpendicular width wherever the band is not vertical; the chord is only
comparable across frames at the same row (same geometry, same angle), which is
exactly how it is used here. No absolute width is claimed from a row chord.
"""
import json
import pathlib

import numpy as np
from PIL import Image

EV = pathlib.Path(__file__).resolve().parent
NAMES = ["01_pixels_26_12", "02_pixels_8_4", "03_pixels_60_30",
         "04_lane_ratio_010", "05_lane_ratio_050"]
ROWS = [380, 450, 520, 590, 660, 715]


def runs(row_mask):
    out = []
    start = None
    for i, v in enumerate(row_mask):
        if v and start is None:
            start = i
        elif not v and start is not None:
            out.append(i - start)
            start = None
    if start is not None:
        out.append(len(row_mask) - start)
    return out


def main():
    result = {}
    for name in NAMES:
        img = np.asarray(Image.open(EV / f"{name}.png").convert("RGB")).astype(int)
        r, g, b = img[:, :, 0], img[:, :, 1], img[:, :, 2]
        mask = (r <= 110) & (g >= 150) & (b >= 150) & (b >= g)
        rows = {}
        for y in ROWS:
            rr = runs(mask[y])
            rows[str(y)] = {"cyan_px_on_row": int(mask[y].sum()),
                            "longest_run": max(rr) if rr else 0,
                            "runs": rr}
        result[name] = {"cyan_total": int(mask.sum()),
                        "rows": rows,
                        "shape": list(img.shape)}
        print(f"{name}: cyan_total={int(mask.sum())} " +
              " ".join(f"y{y}:run={rows[str(y)]['longest_run']},n={rows[str(y)]['cyan_px_on_row']}"
                       for y in ROWS))

    groups = {"pixels(8/4,26/12,60/30)": ["02_pixels_8_4", "01_pixels_26_12", "03_pixels_60_30"],
              "lane_ratio(0.10,0.50)": ["04_lane_ratio_010", "05_lane_ratio_050"]}
    checks = {}
    for metric in ["cyan_total"] + [f"y{y}_{k}" for y in ROWS for k in ("longest_run", "cyan_px_on_row")]:
        checks[metric] = {}
        for gname, names in groups.items():
            vals = []
            for n in names:
                if metric == "cyan_total":
                    vals.append(result[n]["cyan_total"])
                else:
                    y, k = metric.split("_", 1)
                    vals.append(result[n]["rows"][y[1:]][k])
            checks[metric][gname] = {"values": vals,
                                     "non_decreasing": all(b >= a for a, b in zip(vals, vals[1:]))}
    payload = {"threshold": "r<=110 and g>=150 and b>=150 and b>=g",
               "rows": ROWS, "frames": result, "checks": checks}
    (EV / "accept_measure_own.json").write_text(
        json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    print("\n== monotonicity ==")
    for metric, by_group in checks.items():
        print(metric, {k: (v["values"], v["non_decreasing"]) for k, v in by_group.items()})


if __name__ == "__main__":
    main()
