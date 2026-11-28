"""Finish the vehicle card art: punchy colour + a soft rounded-rect cut-out.

The frames come from a real camera in the simulator, but a rectangular photo of
a car sitting on asphalt reads as "grey box" in a card grid. Two cheap, reliable
steps turn it into hero-card art:

* a soft **rounded-rectangle** alpha mask, which lets the car sit on the card's
  dark plate and keeps the frame's corners from looking like a pasted photo;
* a mild saturation/contrast lift.

Why a rounded rectangle rather than the ellipse this used to draw: the ellipse
was smaller than the car. With `ELLIPSE_RADII=(0.42, 0.40)` at
`ELLIPSE_CENTER=(0.47, 0.62)` it allowed only ~38 px of half-height at the car's
front and rear wheel line, while a car filling the card needs ~57 px - so it cut
the nose and tail off ("车超出椭圆部分看不见"). A rounded rectangle follows the
frame's own shape, so its straight edges can be placed outside the car's
envelope by construction, and the rounded corners still soften the plate.

The mask geometry is not hand-tuned: `render_vehicle_turntable.py` records each
vehicle's worst-case projected bounding box across all 16 turntable angles in
data/vehicle_art_raw/framing.json, and this tool refuses to write an image whose
car envelope reaches the opaque region. Every car pixel is therefore inside
alpha == 255 by measurement, not by eye.

The raw set (data/vehicle_art_raw/) is the input and is never modified, so the
whole thing is reproducible: re-render, then re-run this.

    python tools/postprocess_vehicle_art.py
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageEnhance
import numpy as np

DATA = Path(__file__).resolve().parents[1] / "backend" / "data"
STILLS = DATA / "vehicle_thumbs"
SPIN = DATA / "vehicle_spin"
RAW = DATA / "vehicle_art_raw"
RAW_STILLS = RAW / "vehicle_thumbs"
RAW_SPIN = RAW / "vehicle_spin"
FRAMING = RAW / "framing.json"

# Mask geometry, as a fraction of the frame. The opaque plate is inset from the
# frame edge and its corners are rounded; the feather softens the border so the
# card does not look like a sticker.
MASK_INSET = 0.055       # opaque region starts this far inside the frame edge
CORNER_RADIUS = 0.10     # corner rounding, as a fraction of the short side
FEATHER = 0.055          # width of the soft border, as a fraction of the frame


def rounded_rect_mask(size: tuple[int, int]) -> Image.Image:
    """Soft rounded-rectangle alpha: exactly 255 across the plate, 0 at the edge.

    Built from a signed distance to the rounded rectangle rather than from a
    blur, so the interior is provably fully opaque (a blur would leave the
    interior slightly under 255 and leak a faint square into the card's corners).
    """
    width, height = size
    inset = MASK_INSET * min(width, height)
    radius = CORNER_RADIUS * min(width, height)
    feather = max(FEATHER * min(width, height), 1e-6)

    ys, xs = np.mgrid[0:height, 0:width].astype(np.float64)
    # distance to the plate's straight edges
    left = xs - inset
    right = (width - 1 - inset) - xs
    top = ys - inset
    bottom = (height - 1 - inset) - ys
    edge = np.minimum(np.minimum(left, right), np.minimum(top, bottom))

    # rounded corners: distance to the corner circle centre, minus the radius
    cx0, cx1 = inset + radius, (width - 1 - inset) - radius
    cy0, cy1 = inset + radius, (height - 1 - inset) - radius
    corner_x = np.where(xs < cx0, cx0 - xs, np.where(xs > cx1, xs - cx1, 0.0))
    corner_y = np.where(ys < cy0, cy0 - ys, np.where(ys > cy1, ys - cy1, 0.0))
    corner = radius - np.hypot(corner_x, corner_y)

    # signed distance inside the plate (negative outside)
    signed = np.where((corner_x > 0) | (corner_y > 0), np.minimum(edge, corner), edge)

    # 255 where the plate is at least `feather` deep, ramping to 0 at its edge
    t = np.clip(signed / feather, 0.0, 1.0)
    smooth = t * t * (3.0 - 2.0 * t)
    alpha = np.rint(255.0 * smooth).astype(np.uint8)
    return Image.fromarray(alpha)


def mask_boundary(size: tuple[int, int]) -> int:
    """Distance from the frame edge at which alpha first reaches a full 255.

    This is the plate inset *plus* the feather band: inside the plate the mask
    still ramps up over `FEATHER`, so the first fully opaque pixel is further in
    than the plate edge. Anything that has to stay fully opaque - notably the
    car - must clear this, not the plate edge.
    """
    shortest = min(*size)
    return int(math.ceil(MASK_INSET * shortest + FEATHER * shortest))


def load_framing() -> dict:
    if not FRAMING.exists():
        return {}
    try:
        return json.loads(FRAMING.read_text(encoding="utf-8"))
    except Exception:
        return {}


def envelope_clear(info: dict | None, size: tuple[int, int]) -> tuple[bool, str]:
    """Does the car's measured envelope stay clear of the mask's opaque edge?"""
    if not info or "envelope_px" not in info:
        return False, "no framing data"
    x0, y0, x1, y1 = info["envelope_px"]
    width, height = size
    inset = mask_boundary(size)
    ok = x0 >= inset and y0 >= inset and x1 <= width - inset and y1 <= height - inset
    detail = (f"car x[{x0:.1f},{x1:.1f}] y[{y0:.1f},{y1:.1f}] "
              f"vs opaque x[{inset},{width - inset}] y[{inset},{height - inset}]")
    return ok, detail


def process(source: Path, target: Path, saturation: float, contrast: float,
            mask: Image.Image | None) -> bool:
    try:
        image = Image.open(source).convert("RGB")
    except Exception:
        return False

    image = ImageEnhance.Color(image).enhance(saturation)
    image = ImageEnhance.Contrast(image).enhance(contrast)
    if mask is None:
        mask = rounded_rect_mask(image.size)

    # Zero the colour where the mask is fully transparent. Those pixels are
    # invisible on the card, so this costs no quality, but it stops PNG from
    # spending ~11 KB per frame storing street detail nobody can see.
    alpha = np.asarray(mask)
    rgb = np.asarray(image).copy()
    rgb[alpha == 0] = 0
    out = Image.fromarray(rgb).convert("RGBA")
    out.putalpha(mask)

    target.parent.mkdir(parents=True, exist_ok=True)
    out.save(target, format="PNG", optimize=True)
    return True


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--saturation", type=float, default=1.18)
    parser.add_argument("--contrast", type=float, default=1.04)
    parser.add_argument("--allow-clipping", action="store_true",
                        help="write images even if the car envelope reaches the mask edge")
    args = parser.parse_args(argv)

    if not RAW_STILLS.exists():
        print(f"no raw art at {RAW_STILLS}; run render_vehicle_turntable.py first",
              file=sys.stderr)
        return 2

    framing = load_framing()
    masks: dict[tuple[int, int], Image.Image] = {}

    def mask_for(size):
        if size not in masks:
            masks[size] = rounded_rect_mask(size)
        return masks[size]

    done = 0
    clipped = []
    missing = []

    for source in sorted(RAW_STILLS.glob("*.png")):
        vehicle_id = source.stem
        image = Image.open(source)
        ok, detail = envelope_clear(framing.get(vehicle_id), image.size)
        if not ok:
            (clipped if detail != "no framing data" else missing).append((vehicle_id, detail))
            if not args.allow_clipping:
                print(f"  {vehicle_id}: REFUSING to write, {detail}")
                continue
        if process(source, STILLS / source.name, args.saturation, args.contrast,
                   mask_for(image.size)):
            done += 1

    for source in sorted(RAW_SPIN.glob("*/*.png")):
        vehicle_id = source.parent.name
        ok, detail = envelope_clear(framing.get(vehicle_id), Image.open(source).size)
        if not ok and not args.allow_clipping:
            continue
        if process(source, SPIN / vehicle_id / source.name, args.saturation, args.contrast,
                   mask_for(Image.open(source).size)):
            done += 1

    print(f"{done} images processed from {RAW}")
    if clipped:
        print(f"{len(clipped)} vehicles clipped by the mask:")
        for vid, detail in clipped:
            print(f"  {vid}: {detail}")
    if missing:
        print(f"{len(missing)} vehicles have no framing data: "
              f"{', '.join(v for v, _ in missing)}")
    return 0 if (not clipped and not missing) or args.allow_clipping else 1


if __name__ == "__main__":
    raise SystemExit(main())
