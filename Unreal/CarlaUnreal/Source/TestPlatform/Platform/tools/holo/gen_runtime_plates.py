"""Generate 2x 45-degree chamfered glowing holographic panel plates for Runtime HUD.

Output directory:
  Content/TestPlatform/UI/Holo/RuntimePlates/
    - T_RuntimeTopBarB.png    (1920x66,  Variant B 轻翼微槽 full-width top bar)
    - T_RuntimeCardLeft.png   (808x1720, 2x for 404x860 left drawer 01/)
    - T_RuntimeCard02.png     (808x536,  2x for 404x268 right card 02/)
    - T_RuntimeCard03.png     (808x692,  2x for 404x346 right card 03/)
    - T_RuntimeCard04.png     (808x440,  2x for 404x220 right card 04/)
    - T_RuntimeBottomDock.png (2064x192, 2x for 1032x96 bottom 7-view dock)
"""

from __future__ import annotations

from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

OUT_DIR = (
    Path(__file__).resolve().parents[5]
    / "Content"
    / "TestPlatform"
    / "UI"
    / "Holo"
    / "RuntimePlates"
)


def chamfer_poly(w: int, h: int, c: int, inset: int = 2) -> list[tuple[int, int]]:
    x0, y0 = inset, inset
    x1, y1 = w - 1 - inset, h - 1 - inset
    return [
        (x0 + c, y0),
        (x1 - c, y0),
        (x1, y0 + c),
        (x1, y1 - c),
        (x1 - c, y1),
        (x0 + c, y1),
        (x0, y1 - c),
        (x0, y0 + c),
    ]


def draw_holo_card(
    w: int,
    h: int,
    chamfer: int = 28,
    fill_top: tuple[int, int, int, int] = (7, 19, 36, 178),
    fill_bot: tuple[int, int, int, int] = (4, 11, 22, 200),
    grid_step: int = 44,
    bracket_len: int = 52,
) -> Image.Image:
    # Vertical gradient fill
    grad = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    px = grad.load()
    for y in range(h):
        t = y / max(1, h - 1)
        r = int(fill_top[0] + (fill_bot[0] - fill_top[0]) * t)
        g = int(fill_top[1] + (fill_bot[1] - fill_top[1]) * t)
        b = int(fill_top[2] + (fill_bot[2] - fill_top[2]) * t)
        a = int(fill_top[3] + (fill_bot[3] - fill_top[3]) * t)
        for x in range(w):
            px[x, y] = (r, g, b, a)

    # Subtle internal tactical grid
    grid = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(grid)
    if grid_step > 0:
        for x in range(grid_step, w, grid_step):
            gd.line([(x, 0), (x, h)], fill=(34, 211, 238, 12), width=1)
        for y in range(grid_step, h, grid_step):
            gd.line([(0, y), (w, y)], fill=(34, 211, 238, 12), width=1)
    grad = Image.alpha_composite(grad, grid)

    # Mask to 45-deg chamfered polygon
    poly = chamfer_poly(w, h, chamfer, inset=5)
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(poly, fill=255)
    card = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    card.paste(grad, (0, 0), mask)

    # Soft cyan outer bloom along chamfered border
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    glow_d = ImageDraw.Draw(glow)
    glow_d.polygon(poly, outline=(34, 211, 238, 135))
    glow = glow.filter(ImageFilter.GaussianBlur(radius=4.0))
    card = Image.alpha_composite(glow, card)

    # Crisp main border (#2DD4BF / #22D3EE)
    d = ImageDraw.Draw(card)
    for i in range(len(poly)):
        p0 = poly[i]
        p1 = poly[(i + 1) % len(poly)]
        d.line([p0, p1], fill=(45, 212, 191, 205), width=3)

    # Top highlight rim (#B4F5FF)
    x0, y0 = 5, 5
    x1, y1 = w - 6, h - 6
    d.line([(x0 + chamfer + 12, y0), (x1 - chamfer - 12, y0)], fill=(180, 245, 255, 220), width=3)

    # Bright cyan L-brackets on all 4 chamfered corners (#67E8F9 + white core)
    bl = bracket_len
    corners = [
        # Top-left chamfer
        [(x0, y0 + chamfer + bl), (x0, y0 + chamfer), (x0 + chamfer, y0), (x0 + chamfer + bl, y0)],
        # Top-right chamfer
        [(x1 - chamfer - bl, y0), (x1 - chamfer, y0), (x1, y0 + chamfer), (x1, y0 + chamfer + bl)],
        # Bottom-right chamfer
        [(x1, y1 - chamfer - bl), (x1, y1 - chamfer), (x1 - chamfer, y1), (x1 - chamfer - bl, y1)],
        # Bottom-left chamfer
        [(x0 + chamfer + bl, y1), (x0 + chamfer, y1), (x0, y1 - chamfer), (x0, y1 - chamfer - bl)],
    ]
    for pts in corners:
        d.line(pts, fill=(103, 232, 249, 245), width=4)
        d.line(pts, fill=(235, 252, 255, 220), width=1)

    return card


def draw_top_bar_variant_b(w: int = 1920, h: int = 66) -> Image.Image:
    """Variant B (轻翼微槽): subtle full-width wing rails + centered 45° trapezoid trough."""
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    # Subtle obsidian top wash behind wing bars
    for y in range(h):
        a = int(125 * max(0.0, 1.0 - (y / float(h)) * 1.12))
        d.line([(0, y), (w, y)], fill=(3, 9, 20, a))

    # Centered trapezoid trough (x: 560..1360, bottom chamfered inward by 32px)
    tx0, tx1 = 560, 1360
    ch = 32
    th = 58
    trough = [
        (tx0, 0),
        (tx1, 0),
        (tx1 - ch, th),
        (tx0 + ch, th),
    ]

    # Glow behind trough
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    gd.line([(tx0, 0), (tx0 + ch, th), (tx1 - ch, th), (tx1, 0)], fill=(34, 211, 238, 175), width=4)
    glow = glow.filter(ImageFilter.GaussianBlur(radius=4.5))
    img = Image.alpha_composite(img, glow)

    d = ImageDraw.Draw(img)
    d.polygon(trough, fill=(5, 14, 28, 232))
    d.line([(tx0, 0), (tx0 + ch, th), (tx1 - ch, th), (tx1, 0)], fill=(34, 211, 238, 220), width=2)
    # Bright cyan bottom-center accent core
    d.line([(tx0 + ch + 90, th), (tx1 - ch - 90, th)], fill=(180, 245, 255, 235), width=2)

    # Left & right delicate wing rail lines (y = 50)
    wy = 50
    d.line([(16, wy), (tx0 - 12, wy)], fill=(34, 211, 238, 95), width=2)
    d.line([(tx1 + 12, wy), (w - 16, wy)], fill=(34, 211, 238, 95), width=2)
    # Accent light dashes on wing rails
    d.line([(390, wy), (510, wy)], fill=(103, 232, 249, 225), width=3)
    d.line([(1410, wy), (1530, wy)], fill=(103, 232, 249, 225), width=3)

    return img


def draw_runtime_header(w: int = 1920, h: int = 86) -> Image.Image:
    """Panoramic arched cockpit top bar matching Config Cockpit T_HoloHeader (1920x86),
    with ZERO baked button boxes so Runtime HUD's 3+3 ±5° UMG buttons sit cleanly on top."""
    import math

    # Render at 2x and downsample with LANCZOS for crisp anti-aliased ±5° canopy lines
    scale = 2
    W, H = w * scale, h * scale
    CX = W * 0.5
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    def wing_y(d_px: float) -> float:
        s = max(0.0, d_px - 286.0)
        return (48.0 - 0.090 * s + 0.000018 * s * s) * scale

    def wing_curve(side: float, d0: float, d1: float, dy: float = 0.0, n: int = 36):
        pts = []
        for k in range(n + 1):
            dp = d0 + (d1 - d0) * k / n
            pts.append((CX + side * dp * scale, wing_y(dp) + dy * scale))
        return pts

    # 1) Left & right swept curved wing visors + twin guide rails + glowing cyan light bars
    for side in (-1.0, 1.0):
        bot_pts = wing_curve(side, 286.0, 960.0, dy=6.5, n=40)
        bezel_poly = [(CX + side * 286.0 * scale, 0.0), (CX + side * 960.0 * scale, 0.0)] + list(reversed(bot_pts))
        d.polygon(bezel_poly, fill=(5, 15, 30, 228))

        ch_top = wing_curve(side, 286.0, 890.0, dy=-5.0, n=36)
        ch_bot = wing_curve(side, 286.0, 890.0, dy=5.5, n=36)
        d.polygon(ch_top + list(reversed(ch_bot)), fill=(3, 9, 20, 128))

        d.line(wing_curve(side, 286.0, 860.0, dy=-5.0, n=36), fill=(34, 211, 238, 120), width=3)
        lo_rail = wing_curve(side, 286.0, 955.0, dy=6.0, n=40)
        glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        ImageDraw.Draw(glow).line(lo_rail, fill=(34, 211, 238, 90), width=5)
        img = Image.alpha_composite(img, glow.filter(ImageFilter.GaussianBlur(radius=4.0)))
        d = ImageDraw.Draw(img)
        d.line(lo_rail, fill=(56, 224, 246, 210), width=3)

        # Glowing segmented cyan accent bars along the wing channel
        seg_in = wing_curve(side, 316.0, 366.0, dy=0.2, n=10)
        seg_main = wing_curve(side, 384.0, 534.0, dy=0.2, n=18)
        seg_out = wing_curve(side, 552.0, 602.0, dy=0.2, n=10)
        glow_seg = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        gsd = ImageDraw.Draw(glow_seg)
        gsd.line(seg_in, fill=(34, 211, 238, 135), width=7)
        gsd.line(seg_main, fill=(34, 211, 238, 150), width=11)
        gsd.line(seg_out, fill=(34, 211, 238, 85), width=5)
        img = Image.alpha_composite(img, glow_seg.filter(ImageFilter.GaussianBlur(radius=6.0)))
        d = ImageDraw.Draw(img)
        d.line(seg_in, fill=(132, 242, 255, 212), width=3)
        d.line(seg_main, fill=(34, 211, 238, 230), width=5)
        d.line(wing_curve(side, 396.0, 522.0, dy=0.2, n=14), fill=(216, 252, 255, 242), width=2)
        d.line(seg_out, fill=(34, 211, 238, 150), width=3)

    # 2) Center flush inverted trapezoid (bw=644, bh=66, inset=48 — identical to T_HoloHeader)
    bw, bh, inset = 644.0 * scale, 66.0 * scale, 48.0 * scale
    bx0, bx1 = CX - bw * 0.5, CX + bw * 0.5
    trap = [(bx0, 0.0), (bx1, 0.0), (bx1 - inset, bh), (bx0 + inset, bh)]
    trap_u = [(bx0, 0.0), (bx0 + inset, bh), (bx1 - inset, bh), (bx1, 0.0)]

    glow_t = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    gtd = ImageDraw.Draw(glow_t)
    gtd.line(trap_u, fill=(34, 211, 238, 120), width=7)
    gtd.line([(CX - 180.0 * scale, bh - 1.0), (CX + 180.0 * scale, bh - 1.0)], fill=(34, 211, 238, 165), width=8)
    img = Image.alpha_composite(img, glow_t.filter(ImageFilter.GaussianBlur(radius=8.0)))

    d = ImageDraw.Draw(img)
    d.polygon(trap, fill=(7, 20, 38, 238))
    d.line(trap_u, fill=(56, 224, 246, 235), width=4)

    # Smooth cosine-falloff cyan-white center flare along bottom rim
    flare_n = 48
    flare_half = 175.0 * scale
    for k in range(flare_n):
        t0 = -1.0 + 2.0 * k / flare_n
        t1 = -1.0 + 2.0 * (k + 1) / flare_n
        tm = 0.5 * (t0 + t1)
        w_f = 0.5 * (1.0 + math.cos(math.pi * tm))
        w_core = w_f ** 2.2
        r_c = int(round(34 + (248 - 34) * w_core))
        g_c = int(round(211 + (255 - 211) * w_core))
        b_c = int(round(238 + (255 - 238) * w_core))
        a_c = int(round(240 * (w_f ** 0.85)))
        if a_c > 4:
            d.line(
                [(CX + t0 * flare_half, bh - 1.0), (CX + t1 * flare_half, bh - 1.0)],
                fill=(r_c, g_c, b_c, a_c),
                width=int(round(2 + 2 * w_core)),
            )

    return img


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    plates = {
        "T_RuntimeHeader.png": draw_runtime_header(1920, 86),
        "T_RuntimeTopBarB.png": draw_top_bar_variant_b(1920, 66),
        "T_RuntimeCardLeft.png": draw_holo_card(808, 1720, chamfer=30, bracket_len=56),
        "T_RuntimeCard02.png": draw_holo_card(808, 536, chamfer=28, bracket_len=46),
        "T_RuntimeCard03.png": draw_holo_card(808, 692, chamfer=28, bracket_len=46),
        "T_RuntimeCard04.png": draw_holo_card(808, 440, chamfer=28, bracket_len=46),
        "T_RuntimeBottomDock.png": draw_holo_card(
            2064, 192, chamfer=28,
            fill_top=(5, 14, 28, 224), fill_bot=(3, 10, 20, 236),
            grid_step=0, bracket_len=52,
        ),
    }

    for name, img in plates.items():
        dst = OUT_DIR / name
        img.save(dst)
        print(f"wrote {dst} ({img.width}x{img.height})")


if __name__ == "__main__":
    main()
