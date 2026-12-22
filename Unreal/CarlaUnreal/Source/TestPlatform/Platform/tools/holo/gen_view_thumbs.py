"""Generate 7 static 216x120 (2x) holographic view thumbnail PNGs for Runtime HUD.

Output directory:
  Content/TestPlatform/UI/Holo/ViewThumbs/T_ViewThumb_<Key>.png

Visual craft matches T_MapCard / HOLO_UI_DESIGN_SPEC.md:
  - 216x120 px (2x retina for 108x60 UMG micro-cards)
  - 8px 45-degree chamfered corners (top-left and bottom-right accented)
  - Deep obsidian-navy tactical scene schematic per camera mode
  - Bottom 45% holographic scanline + dark obsidian fade veil for legible labels
"""

from __future__ import annotations

import math
import os
from pathlib import Path
from PIL import Image, ImageDraw

W, H = 216, 120
CHAMFER = 10

OUT_DIR = (
    Path(__file__).resolve().parents[5]
    / "Content"
    / "TestPlatform"
    / "UI"
    / "Holo"
    / "ViewThumbs"
)


def chamfer_polygon(w: int, h: int, c: int) -> list[tuple[int, int]]:
    return [
        (c, 0),
        (w - 1 - c, 0),
        (w - 1, c),
        (w - 1, h - 1 - c),
        (w - 1 - c, h - 1),
        (c, h - 1),
        (0, h - 1 - c),
        (0, c),
    ]


def base_canvas() -> Image.Image:
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    px = img.load()
    for y in range(H):
        t = y / max(1, H - 1)
        r = int(5 + 8 * (1 - t))
        g = int(14 + 20 * (1 - t))
        b = int(28 + 30 * (1 - t))
        for x in range(W):
            px[x, y] = (r, g, b, 255)
    return img


def apply_scanline_veil_and_chamfer(img: Image.Image) -> Image.Image:
    # Bottom 45% holographic scanline & dark fade veil
    veil = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    vpx = veil.load()
    start_y = int(H * 0.55)
    for y in range(start_y, H):
        t = (y - start_y) / max(1, H - 1 - start_y)
        alpha = int(195 * (t ** 1.15))
        scan_boost = 18 if (y % 4 == 0) else 0
        for x in range(W):
            vpx[x, y] = (4, 11, 22, min(235, alpha + scan_boost))
    # Subtle full-card horizontal scanlines
    for y in range(0, start_y, 4):
        for x in range(W):
            vpx[x, y] = (34, 211, 238, 12)
    img = Image.alpha_composite(img, veil)

    # Apply 45-degree chamfer mask
    mask = Image.new("L", (W, H), 0)
    mdraw = ImageDraw.Draw(mask)
    mdraw.polygon(chamfer_polygon(W, H, CHAMFER), fill=255)
    out = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    out.paste(img, (0, 0), mask)

    # Subtle inner border highlight
    draw = ImageDraw.Draw(out)
    draw.polygon(chamfer_polygon(W, H, CHAMFER), outline=(34, 211, 238, 95))
    return out


def draw_3rd(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # Horizon & road perspective
    d.line([(0, 44), (W, 44)], fill=(34, 211, 238, 70), width=1)
    d.polygon([(94, 44), (122, 44), (190, 120), (26, 120)], fill=(12, 28, 48, 220))
    d.line([(94, 44), (26, 120)], fill=(34, 211, 238, 180), width=2)
    d.line([(122, 44), (190, 120)], fill=(34, 211, 238, 180), width=2)
    # Center dashed lane
    for y0, y1 in [(50, 58), (64, 74), (82, 96)]:
        d.line([(108, y0), (108, y1)], fill=(45, 212, 191, 140), width=2)
    # Ego car rear silhouette
    d.polygon([(82, 74), (134, 74), (144, 88), (142, 102), (74, 102), (72, 88)],
              fill=(14, 42, 68, 240), outline=(103, 232, 249, 230))
    d.rectangle([80, 86, 94, 91], fill=(245, 158, 11, 240))
    d.rectangle([122, 86, 136, 91], fill=(245, 158, 11, 240))
    # Forward trajectory chevrons
    for y in (62, 54):
        d.line([(98, y + 4), (108, y), (118, y + 4)], fill=(34, 211, 238, 190), width=2)


def draw_1st(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # Wide windshield horizon + road
    d.polygon([(86, 48), (130, 48), (210, 118), (6, 118)], fill=(11, 26, 44, 220))
    d.line([(86, 48), (6, 118)], fill=(34, 211, 238, 170), width=2)
    d.line([(130, 48), (210, 118)], fill=(34, 211, 238, 170), width=2)
    # Lead vehicle bounding box
    d.rectangle([94, 42, 122, 60], outline=(245, 158, 11, 220), width=2)
    # Cockpit hood & steering wheel arc
    d.polygon([(0, 94), (62, 84), (154, 84), (216, 94), (216, 120), (0, 120)],
              fill=(7, 17, 30, 240), outline=(45, 212, 191, 130))
    d.arc([74, 76, 142, 142], start=195, end=345, fill=(103, 232, 249, 220), width=3)


def draw_bev(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # Tactical grid
    for x in range(18, W, 24):
        d.line([(x, 0), (x, H)], fill=(34, 211, 238, 28), width=1)
    for y in range(14, H, 24):
        d.line([(0, y), (W, y)], fill=(34, 211, 238, 28), width=1)
    # Crossroad lanes
    d.rectangle([78, 0, 138, H], fill=(10, 25, 44, 210))
    d.rectangle([0, 38, W, 82], fill=(10, 25, 44, 210))
    d.line([(108, 0), (108, H)], fill=(45, 212, 191, 130), width=1)
    d.line([(0, 60), (W, 60)], fill=(45, 212, 191, 130), width=1)
    # Ego vehicle top-down + sensor cone
    d.polygon([(108, 52), (82, 10), (134, 10)], fill=(34, 211, 238, 45))
    d.rectangle([98, 46, 118, 76], fill=(18, 74, 104, 240), outline=(103, 232, 249, 240), width=2)
    # Neighbor actor
    d.rectangle([148, 42, 172, 54], fill=(48, 30, 8, 220), outline=(245, 158, 11, 230), width=2)


def draw_ad120(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # 120-deg wide FOV radial lines
    d.line([(108, 112), (10, 18)], fill=(34, 211, 238, 100), width=1)
    d.line([(108, 112), (206, 18)], fill=(34, 211, 238, 100), width=1)
    d.arc([18, 20, 198, 200], start=210, end=330, fill=(34, 211, 238, 120), width=2)
    d.arc([50, 52, 166, 168], start=210, end=330, fill=(45, 212, 191, 100), width=1)
    # Detected 3D bounding boxes
    d.rectangle([62, 36, 92, 62], outline=(34, 211, 238, 230), width=2)
    d.rectangle([126, 40, 152, 64], outline=(245, 158, 11, 230), width=2)
    # Trajectory corridor
    d.polygon([(94, 112), (122, 112), (114, 48), (102, 48)], fill=(34, 211, 238, 70))


def draw_pip(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # 3-channel split layout (Main top + 2 bottom or 3 equal panels)
    boxes = [(10, 10, 134, 88), (140, 10, 206, 46), (140, 52, 206, 88)]
    for idx, (x0, y0, x1, y1) in enumerate(boxes):
        d.rectangle([x0, y0, x1, y1], fill=(10, 26, 46, 230), outline=(34, 211, 238, 195), width=2)
        cx, cy = (x0 + x1) // 2, (y0 + y1) // 2
        if idx == 0:
            d.polygon([(cx - 10, y0 + 22), (cx + 10, y0 + 22), (x1 - 8, y1 - 2), (x0 + 8, y1 - 2)],
                      fill=(18, 52, 78, 180))
            d.line([(cx - 10, y0 + 22), (x0 + 8, y1 - 2)], fill=(103, 232, 249, 200), width=2)
            d.line([(cx + 10, y0 + 22), (x1 - 8, y1 - 2)], fill=(103, 232, 249, 200), width=2)
        else:
            d.line([(x0 + 8, cy + 8), (cx, cy - 6), (x1 - 8, cy + 8)], fill=(45, 212, 191, 200), width=2)


def draw_lidar(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    cx, cy = W // 2, 58
    # Concentric LiDAR scan rings
    for r, alpha in [(18, 180), (34, 150), (52, 120), (72, 85), (94, 55)]:
        d.ellipse([cx - r, cy - int(r * 0.52), cx + r, cy + int(r * 0.52)],
                  outline=(34, 211, 238, alpha), width=1)
    # Simulated point cloud clusters
    for deg in range(0, 360, 9):
        rad = math.radians(deg)
        for ring in (24, 44, 66):
            jitter = ((deg * 17 + ring * 7) % 9) - 4
            px = int(cx + (ring + jitter) * math.cos(rad))
            py = int(cy + (ring + jitter) * 0.52 * math.sin(rad))
            color = (245, 158, 11, 230) if (ring == 44 and 210 <= deg <= 320) else (103, 232, 249, 210)
            d.rectangle([px, py, px + 2, py + 2], fill=color)
    # Ego marker
    d.rectangle([cx - 5, cy - 3, cx + 5, cy + 3], fill=(238, 248, 255, 255))


def draw_seg(img: Image.Image) -> None:
    d = ImageDraw.Draw(img)
    # Semantic segmentation blocks (sky, buildings, road, sidewalk, vehicle)
    d.rectangle([0, 0, W, 42], fill=(22, 46, 86, 230))
    # Buildings
    d.rectangle([0, 14, 56, 56], fill=(56, 68, 112, 235))
    d.rectangle([156, 10, W, 56], fill=(48, 82, 118, 235))
    # Road polygon (purple/magenta semantic class tinted into holo)
    d.polygon([(78, 46), (138, 46), (206, H), (10, H)], fill=(104, 44, 128, 225))
    # Sidewalks
    d.polygon([(0, 56), (78, 46), (10, H), (0, H)], fill=(45, 168, 156, 185))
    d.polygon([(138, 46), (W, 56), (W, H), (206, H)], fill=(45, 168, 156, 185))
    # Vehicle semantic mask (cyan-blue)
    d.rectangle([86, 54, 130, 82], fill=(24, 148, 218, 240), outline=(180, 245, 255, 230), width=2)


SPECS = [
    ("3RD", draw_3rd),
    ("1ST", draw_1st),
    ("BEV", draw_bev),
    ("AD120", draw_ad120),
    ("PIP", draw_pip),
    ("LiDAR", draw_lidar),
    ("SEG", draw_seg),
]


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for key, fn in SPECS:
        img = base_canvas()
        fn(img)
        out = apply_scanline_veil_and_chamfer(img)
        dst = OUT_DIR / f"T_ViewThumb_{key}.png"
        out.save(dst)
        print(f"wrote {dst} ({W}x{H})")


if __name__ == "__main__":
    main()
