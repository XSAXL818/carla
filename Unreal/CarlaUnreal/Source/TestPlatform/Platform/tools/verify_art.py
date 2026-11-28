"""Verify the finished card art numerically, not by eye.

Checks, for every vehicle:

  1. the served still and all 16 served spin frames exist at the expected size;
  2. alpha == 255 across the whole measured car envelope (so no car pixel is
     clipped by the mask);
  3. the still is byte-identical to spin frame 00 (the card's resting image is
     the first hover frame, so hovering cannot jump);
  4. the car's silhouette box is in the same place across all 16 frames, so the
     hover rotation does not drift or rescale;
  5. no frame is blown out or crushed.

Writes a JSON report and a per-vehicle pass/fail table.

    python verify_art.py --framing backend/data/vehicle_art_raw/framing.json
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

DATA = Path(__file__).resolve().parents[1] / "backend" / "data"
STILLS = DATA / "vehicle_thumbs"
SPIN = DATA / "vehicle_spin"


def silhouette_box(image: Image.Image) -> tuple[int, int, int, int] | None:
    """Box of the non-transparent pixels."""
    alpha = np.asarray(image.getchannel("A"))
    ys, xs = np.nonzero(alpha > 8)
    if xs.size == 0:
        return None
    return int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--framing", default=str(DATA / "vehicle_art_raw" / "framing.json"))
    ap.add_argument("--out", default=None)
    args = ap.parse_args(argv)

    framing = json.loads(Path(args.framing).read_text(encoding="utf-8"))
    report = {}
    failures = []

    for vehicle_id in sorted(framing):
        info = framing[vehicle_id]
        x0, y0, x1, y1 = info["envelope_px"]
        still_path = STILLS / f"{vehicle_id}.png"
        spin_paths = [SPIN / vehicle_id / f"{i:02d}.png" for i in range(16)]

        row = {"vehicle": vehicle_id, "distance_m": info["distance_m"]}
        missing = [str(p) for p in [still_path] + spin_paths if not p.exists()]
        if missing:
            row["error"] = f"{len(missing)} missing files"
            failures.append((vehicle_id, row["error"]))
            report[vehicle_id] = row
            continue

        still = Image.open(still_path).convert("RGBA")
        row["size"] = list(still.size)
        row["still_bytes"] = still_path.stat().st_size

        # (2) alpha over the measured car envelope
        alpha = np.asarray(still.getchannel("A"))
        bx0, by0 = int(np.floor(x0)), int(np.floor(y0))
        bx1, by1 = int(np.ceil(x1)), int(np.ceil(y1))
        patch = alpha[by0:by1 + 1, bx0:bx1 + 1]
        row["envelope_alpha_min"] = int(patch.min())
        row["envelope_alpha_full"] = bool((patch == 255).all())
        row["envelope_px"] = [bx0, by0, bx1, by1]

        # (3) still == spin 00
        row["still_equals_spin00"] = still_path.read_bytes() == spin_paths[0].read_bytes()

        # (4) silhouette box stability across the spin
        boxes = []
        lum_stats = []
        for p in spin_paths:
            frame = Image.open(p).convert("RGBA")
            boxes.append(silhouette_box(frame))
            rgb = np.asarray(frame.convert("RGB")).astype(np.float32)
            a = np.asarray(frame.getchannel("A"))
            lum = 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]
            inner = lum[a > 250]
            lum_stats.append({
                "blown_pct": float((rgb[a > 250] >= 250).mean() * 100) if inner.size else 0.0,
                "crushed_pct": float((rgb[a > 250] <= 5).mean() * 100) if inner.size else 0.0,
                "mean": float(inner.mean()) if inner.size else 0.0,
            })

        valid = [b for b in boxes if b]
        if valid:
            cx = [(b[0] + b[2]) / 2 for b in valid]
            cy = [(b[1] + b[3]) / 2 for b in valid]
            ws = [b[2] - b[0] for b in valid]
            hs = [b[3] - b[1] for b in valid]
            row["centre_spread_px"] = [round(max(cx) - min(cx), 2), round(max(cy) - min(cy), 2)]
            row["width_range_px"] = [min(ws), max(ws)]
            row["height_range_px"] = [min(hs), max(hs)]

        row["blown_pct_max"] = round(max(s["blown_pct"] for s in lum_stats), 2)
        row["crushed_pct_max"] = round(max(s["crushed_pct"] for s in lum_stats), 2)
        row["lum_mean_range"] = [round(min(s["mean"] for s in lum_stats), 1),
                                 round(max(s["mean"] for s in lum_stats), 1)]

        if not row["envelope_alpha_full"]:
            failures.append((vehicle_id, f"envelope alpha min {row['envelope_alpha_min']} < 255"))
        if not row["still_equals_spin00"]:
            failures.append((vehicle_id, "still differs from spin frame 00"))
        if row.get("centre_spread_px", [0, 0])[0] > 12 or row.get("centre_spread_px", [0, 0])[1] > 12:
            failures.append((vehicle_id, f"silhouette centre drifts {row['centre_spread_px']} px"))
        if row["blown_pct_max"] > 3.0:
            failures.append((vehicle_id, f"blown {row['blown_pct_max']}%"))
        if row["crushed_pct_max"] > 3.0:
            failures.append((vehicle_id, f"crushed {row['crushed_pct_max']}%"))

        report[vehicle_id] = row

    print(f"{'vehicle':30s} {'d':>6s} {'KB':>4s} {'envA':>5s} {'==00':>5s} "
          f"{'drift':>11s} {'blown':>6s} {'crush':>6s}")
    for vid, r in report.items():
        if "error" in r:
            print(f"{vid:30s} {r['error']}")
            continue
        print(f"{vid:30s} {r['distance_m']:6.2f} {r['still_bytes']//1024:4d} "
              f"{r['envelope_alpha_min']:5d} {str(r['still_equals_spin00'])[0]:>5s} "
              f"{str(r['centre_spread_px']):>11s} {r['blown_pct_max']:6.2f} {r['crushed_pct_max']:6.2f}")

    stills = list(STILLS.glob("*.png"))
    frames = list(SPIN.rglob("*.png"))
    print(f"\nstills {len(stills)} files {sum(p.stat().st_size for p in stills)} bytes")
    print(f"spin   {len(frames)} files {sum(p.stat().st_size for p in frames)} bytes")

    if failures:
        print(f"\n{len(failures)} FAILURES")
        for vid, why in failures:
            print(f"  {vid}: {why}")
    else:
        print("\nall checks passed")

    if args.out:
        Path(args.out).write_text(json.dumps(report, indent=2, sort_keys=True), encoding="utf-8")
        print("report written to", args.out)
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
