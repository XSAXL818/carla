# -*- coding: utf-8 -*-
"""CARLA Holo Cockpit — Project-Exclusive Font Family Generator.

Generates the project's proprietary TrueType fonts from source geometry (no external
binary font authoring required; deterministic and reproducible in git):

1. CarlaHoloDisplay.ttf
   Industrial holographic display font built directly from the cockpit's vetted
   18x24 45-deg chamfered stencil DNA (exact geometric parity with 01-06 module
   numerals), extended to 0-9, A-Z, geometric a-z, and telemetry/UI symbols.

2. CarlaHoloMono.ttf
   Strict tabular-width (600 UPM) industrial geometric monospace for live
   telemetry readouts (50 km/h, 2.0 m, 0 deg, 127.0.0.1:2000, 60 FPS), with
   unbroken strokes and a dotted/slashed zero for unambiguous small-size reading.

3. CarlaHoloCJK-{Regular,Medium,Bold}.ttf
   Static CJK sans-serif font faces instantiated from the open-source variable
   Noto Sans SC (SIL OFL 1.1) at HUD-calibrated dark-UI weights (440 / 540 / 700)
   to replace UE's legacy DroidSansFallback.ttf.

Output directory defaults to:
  <ProjectRoot>/Saved/holo/fonts/
(Override via HOLO_FONTS_OUT env var.)
"""
import math
import os
import sys
from shapely.geometry import Polygon, MultiPolygon, box as sbox
from shapely.ops import unary_union
from shapely.geometry.polygon import orient
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

HERE = os.path.dirname(os.path.abspath(__file__))


def _find_project_root(start):
    cur = os.path.abspath(start)
    for _ in range(10):
        if os.path.isdir(os.path.join(cur, 'Source', 'TestPlatform')):
            return cur
        p = os.path.dirname(cur)
        if p == cur:
            break
        cur = p
    return os.getcwd()


PROJECT_ROOT = _find_project_root(HERE)
OUT_DIR = os.path.abspath(
    os.environ.get('HOLO_FONTS_OUT') or os.path.join(PROJECT_ROOT, 'Saved', 'holo', 'fonts')
)
NOTO_VF_CANDIDATES = [
    os.environ.get('HOLO_NOTO_VF') or '',
    r'C:\Windows\Fonts\NotoSansSC-VF.ttf',
    os.path.join(PROJECT_ROOT, 'Content', 'TestPlatform', 'UI', 'Holo', 'Fonts', 'Source', 'NotoSansSC-VF.ttf'),
]

# ---------------- Shared 18x24 -> 1000 UPM metrics ----------------
UPM = 1000
SCALE = 30.0          # 24 design px -> 720 font units cap height
ASCENDER = 820
DESCENDER = -180
CAP_H = 720
X_H = 516             # 17.2 design px (y=6.8..24.0)


# ---------------- Polygon construction helpers (design coords: y=0 top, y=24 baseline) ----------------
def rect(x0, y0, x1, y1):
    return sbox(x0, y0, x1, y1)


def poly(pts):
    p = Polygon(pts)
    return p.buffer(0) if not p.is_valid else p


def chamfer_box(x0, y0, x1, y1, ctl=0.0, ctr=0.0, cbr=0.0, cbl=0.0):
    pts = []
    if ctl > 0:
        pts += [(x0, y0 + ctl), (x0 + ctl, y0)]
    else:
        pts.append((x0, y0))
    if ctr > 0:
        pts += [(x1 - ctr, y0), (x1, y0 + ctr)]
    else:
        pts.append((x1, y0))
    if cbr > 0:
        pts += [(x1, y1 - cbr), (x1 - cbr, y1)]
    else:
        pts.append((x1, y1))
    if cbl > 0:
        pts += [(x0 + cbl, y1), (x0, y1 - cbl)]
    else:
        pts.append((x0, y1))
    return poly(pts)


def corner_cuts(w, h, tl=0.0, tr=0.0, br=0.0, bl=0.0, y0=0.0):
    cuts = []
    if tl > 0:
        cuts.append(poly([(-1, y0 - 1), (tl, y0 - 1), (tl, y0), (0, y0 + tl), (-1, y0 + tl)]))
    if tr > 0:
        cuts.append(poly([(w - tr, y0 - 1), (w + 1, y0 - 1), (w + 1, y0 + tr), (w, y0 + tr), (w - tr, y0)]))
    if br > 0:
        cuts.append(poly([(w + 1, h - br), (w + 1, h + 1), (w - br, h + 1), (w - br, h), (w, h - br)]))
    if bl > 0:
        cuts.append(poly([(-1, h - bl), (0, h - bl), (bl, h), (bl, h + 1), (-1, h + 1)]))
    return cuts


def stroke_seg(p0, p1, thickness):
    """Thick rectangular bar from p0 to p1 with perpendicular half-width."""
    x0, y0 = p0
    x1, y1 = p1
    dx, dy = x1 - x0, y1 - y0
    L = math.hypot(dx, dy)
    if L < 1e-6:
        return Polygon()
    nx, ny = -dy / L * thickness * 0.5, dx / L * thickness * 0.5
    return poly([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny),
                 (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)])


def build_geom(adds, cuts=()):
    if not adds:
        return Polygon()
    g = unary_union([a for a in adds if a and not a.is_empty])
    if cuts:
        c = unary_union([k for k in cuts if k and not k.is_empty])
        if not c.is_empty:
            g = g.difference(c)
    if not g.is_valid:
        g = g.buffer(0)
    return g


def geom_to_ttglyph(geom, lsb_design=2.0, baseline_y=24.0):
    """Convert Shapely geometry (design coords) into a clean TrueType TTGlyph."""
    pen = TTGlyphPen(None)
    if geom is None or geom.is_empty:
        return pen.glyph()

    polys = []
    if isinstance(geom, Polygon):
        polys = [geom]
    elif isinstance(geom, MultiPolygon):
        polys = list(geom.geoms)
    else:
        for g in getattr(geom, 'geoms', []):
            if isinstance(g, Polygon):
                polys.append(g)

    def emit_ring(coords, want_cw):
        # Convert to font space (Y-up: fy = (baseline_y - y) * SCALE)
        fpts = []
        for x, y in coords[:-1]:
            fx = int(round((x + lsb_design) * SCALE))
            fy = int(round((baseline_y - y) * SCALE))
            if not fpts or fpts[-1] != (fx, fy):
                fpts.append((fx, fy))
        if len(fpts) > 1 and fpts[0] == fpts[-1]:
            fpts.pop()
        if len(fpts) < 3:
            return
        # Signed shoelace area in Y-up space: >0 is CCW, <0 is CW
        area = 0.0
        n = len(fpts)
        for i in range(n):
            x0, y0 = fpts[i]
            x1, y1 = fpts[(i + 1) % n]
            area += (x0 * y1 - x1 * y0)
        is_cw = area < 0.0
        if is_cw != want_cw:
            fpts.reverse()
        pen.moveTo(fpts[0])
        for pt in fpts[1:]:
            pen.lineTo(pt)
        pen.closePath()

    for p in polys:
        if p.area < 0.05:
            continue
        p = orient(p, sign=1.0)
        # TrueType winding: outer contour CW, inner holes CCW
        emit_ring(list(p.exterior.coords), want_cw=True)
        for interior in p.interiors:
            if Polygon(interior).area >= 0.05:
                emit_ring(list(interior.coords), want_cw=False)

    return pen.glyph()


# ---------------- Glyph library (shared parameterized builder for Display & Mono) ----------------
def make_glyph_set(stencil=True, mono=False):
    """Build dict[char] -> (Shapely geom, width_design, lsb_design, adv_design).

    stencil=True  -> CarlaHoloDisplay (01-06 exact 45-deg chamfer + industrial breaks)
    stencil=False -> CarlaHoloMono    (tabular 20.0 design-unit monospace, unbroken strokes)
    """
    H = 24.0
    if mono:
        W0 = 15.6
        vb, hb = 3.1, 2.8
        ch = 3.5
        ich = 1.6
        gap = 0.0
        adv_fixed = 20.0   # 600 UPM
    else:
        W0 = 18.0
        vb, hb = 3.8, 3.4
        ch = 4.5
        ich = 2.0
        gap = 2.5 if stencil else 0.0
        adv_fixed = None

    def pack(g, w, lsb=None, rsb=None):
        if mono:
            l = (adv_fixed - w) * 0.5
            return (g, w, l, adv_fixed)
        l = 1.8 if lsb is None else lsb
        r = 1.8 if rsb is None else rsb
        return (g, w, l, w + l + r)

    out = {}

    # ==================== DIGITS 0-9 ====================
    # Exact geometric parity with gen_textures.py _num_glyph_ops() for Display!
    W = W0
    sx = W / 18.0
    mid_y0, mid_y1 = 10.0, 10.0 + hb
    # 0
    g0_adds = [rect(0, 0, W, H)]
    g0_cuts = [chamfer_box(vb, hb, W - vb, H - hb, ich, ich, ich, ich)] + corner_cuts(W, H, ch, ch, ch, ch)
    if stencil:
        g0_cuts.append(rect(6.7 * sx, -1, 8.9 * sx, hb + 0.5))
    elif mono:
        # Clean industrial diagonal slash inside 0 so 0 vs O is unmistakable in telemetry
        g0_adds.append(stroke_seg((vb + 1.0, H - hb - 1.5), (W - vb - 1.0, hb + 1.5), 2.1))
    out['0'] = pack(build_geom(g0_adds, g0_cuts), W, 2.0, 2.0)

    # 1 (optically centered inside W=18 so 01 and 10 both balance cleanly)
    if not mono:
        g1 = build_geom([
            rect(8.6, 0, 12.4, H),
            poly([(8.6, 0), (12.4, 0), (12.4, 4.2), (4.6, 10.0), (2.4, 6.8)]),
            rect(12.2, 18.4, 15.2, H),
        ], [poly([(12.4, 18.4), (15.8, 18.4), (15.8, 20.6), (12.4, 18.4)])])
        out['1'] = pack(g1, W, 2.0, 2.0)
    else:
        cx = W * 0.54
        g1 = build_geom([
            rect(cx - vb * 0.5, 0, cx + vb * 0.5, H),
            poly([(cx - vb * 0.5, 0), (cx + vb * 0.5, 0), (cx + vb * 0.5, 3.6),
                  (cx - 5.4, 8.6), (cx - 7.0, 5.8)]),
            rect(2.4, H - hb, W - 2.4, H),
        ])
        out['1'] = pack(g1, W)

    # 2
    g2_cuts = corner_cuts(W, H, ch, ch, ch * 0.67, ch)
    g2_adds = [
        rect(0, 0, W, hb),
        rect(W - vb, 0, W, mid_y0 - (gap if stencil else 0.0)),
        rect(0, mid_y0, W, mid_y1),
        rect(0, mid_y0, vb, H),
        rect(0, H - hb, W, H),
    ]
    if stencil:
        g2_cuts.append(rect(W - vb - 0.1, mid_y0 - gap, W + 0.5, mid_y0))
    out['2'] = pack(build_geom(g2_adds, g2_cuts), W, 2.0, 2.0)

    # 3
    g3 = build_geom([
        rect(0, 0, W, hb),
        rect(W - vb, 0, W, H),
        rect(4.0 * sx, mid_y0, W - vb - (gap if stencil else -0.5), mid_y1),
        rect(0, H - hb, W, H),
    ], corner_cuts(W, H, 0, ch, ch, 0))
    out['3'] = pack(g3, W, 2.0, 2.0)

    # 4
    g4 = build_geom([
        rect(W - vb, 0, W, H),
        poly([(10.4 * sx, 0), (14.6 * sx, 0), (4.2 * sx, 16.2), (0, 16.2)]),
        rect(0, 15.8, W - vb - (gap if stencil else -0.5), 15.8 + hb),
    ])
    out['4'] = pack(g4, W, 2.0, 2.0)

    # 5
    g5 = build_geom([
        rect(vb + (gap if stencil else -0.5), 0, W, hb),
        rect(0, 0 if not stencil else hb + gap, vb, mid_y1),
        rect(0, mid_y0, W, mid_y1),
        rect(W - vb, mid_y0, W, H),
        rect(0, H - hb, W, H),
    ], corner_cuts(W, H, 0, ch, ch, ch))
    if not stencil:
        g5 = build_geom([
            rect(0, 0, W, hb),
            rect(0, 0, vb, mid_y1),
            rect(0, mid_y0, W, mid_y1),
            rect(W - vb, mid_y0, W, H),
            rect(0, H - hb, W, H),
        ], corner_cuts(W, H, 0, 0, ch, ch))
    out['5'] = pack(g5, W, 2.0, 2.0)

    # 6
    g6 = build_geom([
        rect(0, 0, W - 2.0 * sx, hb),
        rect(0, 0, vb, H),
        rect(vb + (gap if stencil else -0.5), mid_y0, W, mid_y1),
        rect(W - vb, mid_y0, W, H),
        rect(0, H - hb, W, H),
    ], corner_cuts(W, H, ch, 0, ch, ch))
    out['6'] = pack(g6, W, 2.0, 2.0)

    # 7
    g7 = build_geom([
        rect(0, 0, W, hb),
        rect(0, 0, 3.4 * sx, 7.2),
        poly([(12.2 * sx, hb), (16.4 * sx, hb), (9.2 * sx, H), (5.0 * sx, H)]),
    ], corner_cuts(W, H, 0, ch, 0, 0))
    out['7'] = pack(g7, W, 2.0, 2.0)

    # 8
    w_in = 1.6 * sx
    g8_outer = poly([
        (0, ch), (ch, 0), (W - ch, 0), (W, ch), (W, mid_y0), (W - w_in, mid_y0),
        (W - w_in, mid_y1), (W, mid_y1), (W, H - ch), (W - ch, H), (ch, H), (0, H - ch),
        (0, mid_y1), (w_in, mid_y1), (w_in, mid_y0), (0, mid_y0),
    ])
    g8_cuts = [
        chamfer_box(vb, hb, W - vb, mid_y0, ich, ich, 0, 0),
        chamfer_box(vb, mid_y1, W - vb, H - hb, 0, 0, ich, ich),
    ]
    if stencil:
        g8_cuts.append(rect(W * 0.5 - 1.0, mid_y0 - 0.4, W * 0.5 + 1.0, mid_y1 + 0.4))
    out['8'] = pack(build_geom([g8_outer], g8_cuts), W, 2.0, 2.0)

    # 9 (180-deg companion of 6)
    g9 = build_geom([
        rect(0, 0, W, hb),
        rect(W - vb, 0, W, H),
        rect(0, 0, vb, mid_y1),
        rect(0, mid_y0, W - vb - (gap if stencil else -0.5), mid_y1),
        rect(2.0 * sx, H - hb, W, H),
    ], corner_cuts(W, H, ch, ch, ch, 0))
    out['9'] = pack(g9, W, 2.0, 2.0)

    # ==================== UPPERCASE A-Z ====================
    def cw(display_w):
        return W0 if mono else display_w

    # A
    w = cw(18.0)
    gA = build_geom([
        rect(0, 0, vb, H),
        rect(w - vb, 0, w, H),
        rect(0, 0, w, hb),
        rect(vb + (gap * 0.85 if stencil else -0.5), 13.0, w - vb + 0.5, 13.0 + hb),
    ], corner_cuts(w, H, ch, ch, 0, 0))
    out['A'] = pack(gA, w)

    # B
    w = cw(17.8)
    gB_outer = poly([
        (0, 0), (w - ch, 0), (w, ch), (w, mid_y0 - 0.3), (w - 1.5, mid_y0 + 0.5),
        (w - 1.5, mid_y1 - 0.5), (w, mid_y1 + 0.3), (w, H - ch), (w - ch, H), (0, H),
    ])
    gB_cuts = [
        chamfer_box(vb, hb, w - vb - 0.4, mid_y0, 0, ich, ich * 0.6, 0),
        chamfer_box(vb, mid_y1, w - vb, H - hb, 0, ich * 0.6, ich, 0),
    ]
    if stencil:
        gB_cuts.append(rect(vb - 0.1, mid_y0 - 0.3, vb + gap * 0.85, mid_y1 + 0.3))
    out['B'] = pack(build_geom([gB_outer], gB_cuts), w)

    # C
    w = cw(17.5)
    gC = build_geom([
        rect(0, 0, w, hb),
        rect(0, 0, vb, H),
        rect(0, H - hb, w, H),
        rect(w - vb, 0, w, hb + 2.6),
        rect(w - vb, H - hb - 2.6, w, H),
    ], corner_cuts(w, H, ch, ch * 0.65, ch * 0.65, ch))
    out['C'] = pack(gC, w)

    # D
    w = cw(18.0)
    gD = build_geom([rect(0, 0, w, H)],
                    [chamfer_box(vb, hb, w - vb, H - hb, 0, ich, ich, 0)]
                    + corner_cuts(w, H, 0, ch * 1.15, ch * 1.15, 0))
    if stencil:
        gD = build_geom([gD], [rect(vb - 0.1, -0.5, vb + gap * 0.75, hb + 0.4)])
    out['D'] = pack(gD, w)

    # E
    w = cw(16.2)
    gE = build_geom([
        rect(0, 0, w, hb),
        rect(0, 0, vb, H),
        rect(vb + (gap * 0.85 if stencil else -0.5), mid_y0, w - 2.0, mid_y1),
        rect(0, H - hb, w, H),
    ], corner_cuts(w, H, ch * 0.7, 0, 0, ch * 0.7))
    out['E'] = pack(gE, w)

    # F
    w = cw(15.8)
    gF = build_geom([
        rect(0, 0, w, hb),
        rect(0, 0, vb, H),
        rect(vb + (gap * 0.85 if stencil else -0.5), mid_y0, w - 2.2, mid_y1),
    ], corner_cuts(w, H, ch * 0.7, 0, 0, 0))
    out['F'] = pack(gF, w)

    # G
    w = cw(18.0)
    gG = build_geom([
        rect(0, 0, w, hb),
        rect(0, 0, vb, H),
        rect(0, H - hb, w, H),
        rect(w - vb, mid_y0, w, H),
        rect(w * 0.52, mid_y0, w, mid_y1),
        rect(w - vb, 0, w, hb + 2.2),
    ], corner_cuts(w, H, ch, ch * 0.65, ch, ch)
       + ([rect(w - vb - gap * 0.8, mid_y0 - 0.2, w - vb + 0.1, mid_y1 + 0.2)] if False else []))
    out['G'] = pack(gG, w)

    # H
    w = cw(17.8)
    gH = build_geom([
        rect(0, 0, vb, H),
        rect(w - vb, 0, w, H),
        rect(vb + (gap * 0.85 if stencil else -0.5), mid_y0, w - vb + 0.5, mid_y1),
    ])
    out['H'] = pack(gH, w)

    # I
    if mono:
        w = W0
        cx = w * 0.5
        gI = build_geom([
            rect(cx - vb * 0.5, 0, cx + vb * 0.5, H),
            rect(2.5, 0, w - 2.5, hb),
            rect(2.5, H - hb, w - 2.5, H),
        ])
        out['I'] = pack(gI, w)
    else:
        w = vb + 0.4
        gI = chamfer_box(0.2, 0, 0.2 + vb, H, 0, 1.4, 0, 1.4)
        out['I'] = pack(gI, w, 2.2, 2.2)

    # J
    w = cw(15.6)
    gJ = build_geom([
        rect(w - vb, 0, w, H),
        rect(0, H - hb, w, H),
        rect(0, H - hb - 4.5, vb, H),
        rect(w * 0.45, 0, w, hb),
    ], corner_cuts(w, H, 0, 0, ch, ch))
    out['J'] = pack(gJ, w)

    # K
    w = cw(17.6)
    gK = build_geom([
        rect(0, 0, vb, H),
        poly([(w - vb - 0.6, 0), (w, 0), (vb + (gap * 0.65 if stencil else 0.0), 13.5),
              (vb + (gap * 0.65 if stencil else 0.0), 9.2)]),
        poly([(vb + 3.2, 10.6), (vb + 7.2, 10.6), (w, H), (w - vb - 0.5, H)]),
    ])
    out['K'] = pack(gK, w)

    # L
    w = cw(15.4)
    gL = build_geom([
        rect(0, 0, vb, H),
        rect(0, H - hb, w, H),
    ], corner_cuts(w, H, 0, 0, 0, ch * 0.85))
    out['L'] = pack(gL, w)

    # M (optically thinned in mono so dense diagonals match N/O weight)
    w = cw(20.6)
    cx = w * 0.5
    mvb = vb * 0.80 if mono else vb
    gM = build_geom([
        rect(0, 0, mvb, H),
        rect(w - mvb, 0, w, H),
        poly([(0, 0), (mvb + 0.4, 0), (cx + 0.1, 13.5), (cx - 1.5, 16.5), (0, 4.2)]),
        poly([(w, 0), (w - mvb - 0.4, 0), (cx - 0.1, 13.5), (cx + 1.5, 16.5), (w, 4.2)]),
    ], [rect(-1, H, w + 1, H + 5)])
    out['M'] = pack(gM, w)

    # N
    w = cw(18.0)
    gN = build_geom([
        rect(0, 0, vb, H),
        rect(w - vb, 0, w, H),
        poly([(0, 0), (vb + 0.5, 0), (w, H - 3.5), (w, H), (w - vb - 0.5, H), (0, 3.5)]),
    ])
    out['N'] = pack(gN, w)

    # O
    w = cw(18.0)
    gO_cuts = [chamfer_box(vb, hb, w - vb, H - hb, ich, ich, ich, ich)] + corner_cuts(w, H, ch, ch, ch, ch)
    if stencil:
        gO_cuts.append(rect(w * 0.5 - 1.1, H - hb - 0.5, w * 0.5 + 1.1, H + 0.5))
    out['O'] = pack(build_geom([rect(0, 0, w, H)], gO_cuts), w)

    # P
    w = cw(17.5)
    gP_bowl = build_geom([rect(0, 0, w, mid_y1 + 1.2)],
                         [chamfer_box(vb, hb, w - vb, mid_y1 + 1.2 - hb, 0, ich, ich, 0)]
                         + corner_cuts(w, mid_y1 + 1.2, 0, ch, ch * 0.85, 0))
    gP_cuts = [rect(vb - 0.1, mid_y1 + 1.2 - hb - 0.2, vb + gap * 0.85, mid_y1 + 1.5)] if stencil else []
    out['P'] = pack(build_geom([rect(0, 0, vb, H), gP_bowl], gP_cuts), w)

    # Q
    w = cw(18.0)
    gQ_body = build_geom([rect(0, 0, w, H)],
                         [chamfer_box(vb, hb, w - vb, H - hb, ich, ich, ich, ich)]
                         + corner_cuts(w, H, ch, ch, ch, ch))
    gQ_tail = poly([(w - 6.8, H - 6.2), (w - 3.6, H - 6.2), (w + 0.8, H + 1.8), (w - 2.4, H + 1.8)])
    out['Q'] = pack(build_geom([gQ_body, gQ_tail]), w)

    # R
    w = cw(17.8)
    gR_bowl = build_geom([rect(0, 0, w, mid_y1 + 1.0)],
                         [chamfer_box(vb, hb, w - vb, mid_y1 + 1.0 - hb, 0, ich, ich, 0)]
                         + corner_cuts(w, mid_y1 + 1.0, 0, ch, ch * 0.8, 0))
    gR_leg = poly([(w - vb - 3.6, mid_y1 + 0.6), (w - 3.2, mid_y1 + 0.6), (w, H), (w - vb - 0.4, H)])
    gR_cuts = [rect(vb - 0.1, mid_y1 + 1.0 - hb - 0.2, vb + gap * 0.85, mid_y1 + 1.4)] if stencil else []
    out['R'] = pack(build_geom([rect(0, 0, vb, H), gR_bowl, gR_leg], gR_cuts), w)

    # S
    w = cw(17.6)
    gS = build_geom([
        rect(0, 0, w, hb),
        rect(0, 0, vb, mid_y1),
        rect(0, mid_y0, w, mid_y1),
        rect(w - vb, mid_y0, w, H),
        rect(0, H - hb, w, H),
    ], corner_cuts(w, H, ch, ch * 0.7, ch, ch * 0.7)
       + ([rect(w - vb - 0.1, -0.5, w + 0.5, hb + 0.5)] if False else []))
    if stencil:
        gS = build_geom([gS], [rect(w * 0.5 - 1.1, mid_y0 - 0.3, w * 0.5 + 1.1, mid_y1 + 0.3)])
    out['S'] = pack(gS, w)

    # T
    w = cw(17.2)
    cx = w * 0.5
    gT = build_geom([
        rect(0, 0, w, hb),
        rect(cx - vb * 0.5, hb + (gap * 0.7 if stencil else -0.5), cx + vb * 0.5, H),
    ], corner_cuts(w, H, 1.5, 1.5, 0, 0))
    out['T'] = pack(gT, w)

    # U
    w = cw(18.0)
    gU = build_geom([
        rect(0, 0, vb, H),
        rect(w - vb, 0, w, H),
        rect(0, H - hb, w, H),
    ], corner_cuts(w, H, 0, 0, ch, ch))
    out['U'] = pack(gU, w)

    # V
    w = cw(18.4)
    cx = w * 0.5
    gV = build_geom([
        poly([(0, 0), (vb + 0.4, 0), (cx + vb * 0.45, H), (cx - vb * 0.45, H)]),
        poly([(w - vb - 0.4, 0), (w, 0), (cx + vb * 0.45, H), (cx - vb * 0.45, H)]),
    ], [rect(-2, -2, w + 2, 0), rect(-2, H, w + 2, H + 4)])
    out['V'] = pack(gV, w)

    # W (optically thinned in mono)
    w = cw(21.6)
    q = w * 0.25
    cx = w * 0.5
    wvb = vb * 0.78 if mono else vb
    gW = build_geom([
        poly([(0, 0), (wvb, 0), (q + wvb * 0.48, H), (q - wvb * 0.48, H)]),
        poly([(cx - wvb * 0.42, 7.8), (cx + wvb * 0.42, 7.8), (q + wvb * 0.48, H), (q - wvb * 0.48, H)]),
        poly([(cx - wvb * 0.42, 7.8), (cx + wvb * 0.42, 7.8), (w - q + wvb * 0.48, H), (w - q - wvb * 0.48, H)]),
        poly([(w - wvb, 0), (w, 0), (w - q + wvb * 0.48, H), (w - q - wvb * 0.48, H)]),
    ], [rect(-2, H, w + 2, H + 4)])
    out['W'] = pack(gW, w)

    # X
    w = cw(18.0)
    gX = build_geom([
        poly([(0, 0), (vb + 0.8, 0), (w, H), (w - vb - 0.8, H)]),
        poly([(w - vb - 0.8, 0), (w, 0), (vb + 0.8, H), (0, H)]),
    ])
    out['X'] = pack(gX, w)

    # Y
    w = cw(18.0)
    cx = w * 0.5
    gY = build_geom([
        poly([(0, 0), (vb + 0.7, 0), (cx + vb * 0.5, 13.0), (cx - vb * 0.5, 13.0)]),
        poly([(w - vb - 0.7, 0), (w, 0), (cx + vb * 0.5, 13.0), (cx - vb * 0.5, 13.0)]),
        rect(cx - vb * 0.5, 11.8, cx + vb * 0.5, H),
    ])
    out['Y'] = pack(gY, w)

    # Z
    w = cw(17.2)
    gZ = build_geom([
        rect(0, 0, w, hb),
        rect(0, H - hb, w, H),
        poly([(w - vb - 0.8, hb - 0.3), (w, hb - 0.3), (vb + 0.8, H - hb + 0.3), (0, H - hb + 0.3)]),
    ])
    out['Z'] = pack(gZ, w)

    # ==================== LOWERCASE a-z (geometric chamfered, unbroken) ====================
    # x-height y = 6.8 .. 24.0 (height = 17.2, 71.7% of cap height for crisp HUD reading)
    xy = 6.8
    lvb = 3.2 if not mono else 2.9
    lhb = 2.9 if not mono else 2.6
    lch = 3.2 if not mono else 2.8
    lich = 1.4
    dy = 29.0  # descender bottom (5 design px below baseline = -150 font units)

    def lw(display_w):
        return W0 if mono else display_w

    # a
    w = lw(14.8)
    g_a = build_geom([
        rect(1.0, xy, w, xy + lhb),
        rect(w - lvb, xy, w, H),
        rect(0, 13.6, w, 13.6 + lhb),
        rect(0, 13.6, lvb, H),
        rect(0, H - lhb, w, H),
    ], corner_cuts(w, H, 0, lch, 0, lch, y0=xy)
       + [poly([(-1, 12.5), (lch, 12.5), (lch, 13.6), (0, 13.6 + lch), (-1, 13.6 + lch)])])
    out['a'] = pack(g_a, w, 1.5, 1.5)

    # b
    w = lw(15.0)
    g_b = build_geom([
        rect(0, 0, lvb, H),
        rect(0, xy, w, H),
    ], [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, 0, lich, lich, 0)]
       + corner_cuts(w, H, 0, lch, lch, 0, y0=xy))
    out['b'] = pack(g_b, w, 1.5, 1.5)

    # c
    w = lw(14.2)
    g_c = build_geom([
        rect(0, xy, w, xy + lhb),
        rect(0, xy, lvb, H),
        rect(0, H - lhb, w, H),
    ], corner_cuts(w, H, lch, 0, 0, lch, y0=xy))
    out['c'] = pack(g_c, w, 1.5, 1.5)

    # d
    w = lw(15.0)
    g_d = build_geom([
        rect(w - lvb, 0, w, H),
        rect(0, xy, w, H),
    ], [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, lich, 0, 0, lich)]
       + corner_cuts(w, H, lch, 0, 0, lch, y0=xy))
    out['d'] = pack(g_d, w, 1.5, 1.5)

    # e
    w = lw(14.8)
    g_e = build_geom([
        rect(0, xy, w, xy + lhb),
        rect(0, xy, lvb, H),
        rect(w - lvb, xy, w, 14.5 + lhb),
        rect(0, 14.5, w, 14.5 + lhb),
        rect(0, H - lhb, w, H),
    ], corner_cuts(w, H, lch, lch, 0, lch, y0=xy))
    out['e'] = pack(g_e, w, 1.5, 1.5)

    # f
    w = lw(10.8)
    sx_f = 2.6 if not mono else 4.2
    g_f = build_geom([
        rect(sx_f, 0, sx_f + lvb, H),
        rect(sx_f, 0, w, lhb),
        rect(0.4, xy, w - 0.6, xy + lhb),
    ], [poly([(sx_f - 1, -1), (sx_f + lch, -1), (sx_f + lch, 0), (sx_f, lch), (sx_f - 1, lch)])])
    out['f'] = pack(g_f, w, 1.2, 1.0)

    # g
    w = lw(15.0)
    g_g = build_geom([
        rect(0, xy, w, H),
        rect(w - lvb, xy, w, dy),
        rect(1.0, dy - lhb, w, dy),
    ], [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, lich, 0, 0, lich)]
       + corner_cuts(w, H, lch, 0, 0, lch, y0=xy)
       + corner_cuts(w, dy, 0, 0, lch, 0, y0=xy))
    out['g'] = pack(g_g, w, 1.5, 1.5)

    # h
    w = lw(14.8)
    g_h = build_geom([
        rect(0, 0, lvb, H),
        rect(0, xy, w, xy + lhb),
        rect(w - lvb, xy, w, H),
    ], corner_cuts(w, H, 0, lch, 0, 0, y0=xy))
    out['h'] = pack(g_h, w, 1.5, 1.5)

    # i
    if mono:
        w = W0
        cx = w * 0.5
        g_i = build_geom([
            rect(cx - lvb * 0.5, xy, cx + lvb * 0.5, H),
            rect(cx - lvb * 0.5, 1.2, cx + lvb * 0.5, 1.2 + lvb),
            rect(cx - 4.0, xy, cx + lvb * 0.5, xy + lhb),
            rect(cx - 4.0, H - lhb, cx + 4.0, H),
        ])
        out['i'] = pack(g_i, w)
    else:
        w = lvb + 0.4
        g_i = build_geom([
            rect(0.2, xy, 0.2 + lvb, H),
            chamfer_box(0.2, 1.2, 0.2 + lvb, 1.2 + lvb, 0.6, 0.6, 0.6, 0.6),
        ])
        out['i'] = pack(g_i, w, 1.8, 1.8)

    # j
    w = lw(9.5)
    jx = w - lvb
    g_j = build_geom([
        rect(jx, xy, w, dy),
        rect(0.5, dy - lhb, w, dy),
        chamfer_box(jx, 1.2, w, 1.2 + lvb, 0.6, 0.6, 0.6, 0.6),
    ], corner_cuts(w, dy, 0, 0, lch, 0, y0=xy))
    out['j'] = pack(g_j, w, 1.2, 1.5)

    # k
    w = lw(14.4)
    g_k = build_geom([
        rect(0, 0, lvb, H),
        poly([(w - lvb - 0.5, xy), (w, xy), (lvb, 16.5), (lvb, 12.8)]),
        poly([(lvb + 2.4, 14.0), (lvb + 5.8, 14.0), (w, H), (w - lvb - 0.5, H)]),
    ])
    out['k'] = pack(g_k, w, 1.5, 1.4)

    # l
    if mono:
        w = W0
        cx = w * 0.5
        g_l = build_geom([
            rect(cx - lvb * 0.5, 0, cx + lvb * 0.5, H),
            rect(cx - 4.0, 0, cx + lvb * 0.5, lhb),
            rect(cx - 4.0, H - lhb, cx + 4.0, H),
        ])
        out['l'] = pack(g_l, w)
    else:
        w = lvb + 2.0
        g_l = build_geom([rect(0.2, 0, 0.2 + lvb, H), rect(0.2, H - lhb, w, H)],
                         corner_cuts(w, H, 0, 0, 0, 1.6))
        out['l'] = pack(g_l, w, 1.6, 1.4)

    # m (optically thinned in mono)
    w = lw(19.6)
    cx = w * 0.5
    lmvb = lvb * 0.80 if mono else lvb
    g_m = build_geom([
        rect(0, xy, lmvb, H),
        rect(cx - lmvb * 0.5, xy, cx + lmvb * 0.5, H),
        rect(w - lmvb, xy, w, H),
        rect(0, xy, w, xy + lhb),
    ], corner_cuts(w, H, 0, lch, 0, 0, y0=xy))
    out['m'] = pack(g_m, w, 1.5, 1.5)

    # n
    w = lw(14.8)
    g_n = build_geom([
        rect(0, xy, lvb, H),
        rect(0, xy, w, xy + lhb),
        rect(w - lvb, xy, w, H),
    ], corner_cuts(w, H, 0, lch, 0, 0, y0=xy))
    out['n'] = pack(g_n, w, 1.5, 1.5)

    # o
    w = lw(15.0)
    g_o = build_geom([rect(0, xy, w, H)],
                     [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, lich, lich, lich, lich)]
                     + corner_cuts(w, H, lch, lch, lch, lch, y0=xy))
    out['o'] = pack(g_o, w, 1.5, 1.5)

    # p
    w = lw(15.0)
    g_p = build_geom([
        rect(0, xy, lvb, dy),
        rect(0, xy, w, H),
    ], [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, 0, lich, lich, 0)]
       + corner_cuts(w, H, 0, lch, lch, 0, y0=xy))
    out['p'] = pack(g_p, w, 1.5, 1.5)

    # q
    w = lw(15.0)
    g_q = build_geom([
        rect(w - lvb, xy, w, dy),
        rect(0, xy, w, H),
    ], [chamfer_box(lvb, xy + lhb, w - lvb, H - lhb, lich, 0, 0, lich)]
       + corner_cuts(w, H, lch, 0, 0, lch, y0=xy))
    out['q'] = pack(g_q, w, 1.5, 1.5)

    # r
    w = lw(11.4)
    g_r = build_geom([
        rect(0, xy, lvb, H),
        rect(0, xy, w, xy + lhb),
    ], corner_cuts(w, H, lch * 0.7, 0, 0, 0, y0=xy))
    out['r'] = pack(g_r, w, 1.5, 1.0)

    # s
    w = lw(14.2)
    my = 14.0
    g_s = build_geom([
        rect(0, xy, w, xy + lhb),
        rect(0, xy, lvb, my + lhb),
        rect(0, my, w, my + lhb),
        rect(w - lvb, my, w, H),
        rect(0, H - lhb, w, H),
    ], corner_cuts(w, H, lch, 0, lch, 0, y0=xy))
    out['s'] = pack(g_s, w, 1.5, 1.5)

    # t
    w = lw(11.2)
    tx = 2.6 if not mono else 4.2
    g_t = build_geom([
        rect(tx, 1.8, tx + lvb, H),
        rect(0.4, xy, w - 0.6, xy + lhb),
        rect(tx, H - lhb, w, H),
    ], [poly([(tx - 1, H - lch), (tx, H - lch), (tx + lch, H), (tx + lch, H + 1), (tx - 1, H + 1)])])
    out['t'] = pack(g_t, w, 1.2, 1.2)

    # u
    w = lw(14.8)
    g_u = build_geom([
        rect(0, xy, lvb, H),
        rect(w - lvb, xy, w, H),
        rect(0, H - lhb, w, H),
    ], corner_cuts(w, H, 0, 0, 0, lch, y0=xy))
    out['u'] = pack(g_u, w, 1.5, 1.5)

    # v
    w = lw(14.8)
    cx = w * 0.5
    g_v = build_geom([
        poly([(0, xy), (lvb + 0.4, xy), (cx + lvb * 0.45, H), (cx - lvb * 0.45, H)]),
        poly([(w - lvb - 0.4, xy), (w, xy), (cx + lvb * 0.45, H), (cx - lvb * 0.45, H)]),
    ], [rect(-2, H, w + 2, H + 4)])
    out['v'] = pack(g_v, w, 1.2, 1.2)

    # w (optically thinned in mono)
    w = lw(19.6)
    q = w * 0.25
    cx = w * 0.5
    lwvb = lvb * 0.78 if mono else lvb
    g_w = build_geom([
        poly([(0, xy), (lwvb, xy), (q + lwvb * 0.44, H), (q - lwvb * 0.44, H)]),
        poly([(cx - lwvb * 0.38, xy + 4.8), (cx + lwvb * 0.38, xy + 4.8), (q + lwvb * 0.44, H), (q - lwvb * 0.44, H)]),
        poly([(cx - lwvb * 0.38, xy + 4.8), (cx + lwvb * 0.38, xy + 4.8), (w - q + lwvb * 0.44, H), (w - q - lwvb * 0.44, H)]),
        poly([(w - lwvb, xy), (w, xy), (w - q + lwvb * 0.44, H), (w - q - lwvb * 0.44, H)]),
    ], [rect(-2, H, w + 2, H + 4)])
    out['w'] = pack(g_w, w, 1.2, 1.2)

    # x
    w = lw(14.4)
    g_x = build_geom([
        poly([(0, xy), (lvb + 0.6, xy), (w, H), (w - lvb - 0.6, H)]),
        poly([(w - lvb - 0.6, xy), (w, xy), (lvb + 0.6, H), (0, H)]),
    ])
    out['x'] = pack(g_x, w, 1.3, 1.3)

    # y
    w = lw(14.8)
    cx = w * 0.5
    g_y = build_geom([
        poly([(0, xy), (lvb + 0.5, xy), (cx + lvb * 0.45, H), (cx - lvb * 0.45, H)]),
        poly([(w - lvb - 0.5, xy), (w, xy), (cx - 1.5, dy), (cx - 1.5 - lvb, dy)]),
    ])
    out['y'] = pack(g_y, w, 1.2, 1.2)

    # z
    w = lw(14.0)
    g_z = build_geom([
        rect(0, xy, w, xy + lhb),
        rect(0, H - lhb, w, H),
        poly([(w - lvb - 0.5, xy + lhb - 0.3), (w, xy + lhb - 0.3),
              (lvb + 0.5, H - lhb + 0.3), (0, H - lhb + 0.3)]),
    ])
    out['z'] = pack(g_z, w, 1.5, 1.5)

    # ==================== TELEMETRY & UI SYMBOLS ====================
    out[' '] = (Polygon(), 0.0, 0.0, 20.0 if mono else 9.0)

    # . , : ;
    dw = 4.0 if not mono else 3.8
    out['.'] = pack(chamfer_box(0, H - dw, dw, H, 0.7, 0.7, 0.7, 0.7), dw, 1.8, 1.8)
    out[','] = pack(poly([(0.4, H - dw), (dw, H - dw), (dw, H), (0.8, H + 3.8), (-0.8, H + 3.8), (0.8, H)]), dw, 1.8, 1.8)
    out[':'] = pack(build_geom([
        chamfer_box(0, 8.2, dw, 8.2 + dw, 0.7, 0.7, 0.7, 0.7),
        chamfer_box(0, H - dw, dw, H, 0.7, 0.7, 0.7, 0.7),
    ]), dw, 2.2, 2.2)
    out[';'] = pack(build_geom([
        chamfer_box(0, 8.2, dw, 8.2 + dw, 0.7, 0.7, 0.7, 0.7),
        poly([(0.4, H - dw), (dw, H - dw), (dw, H), (0.8, H + 3.8), (-0.8, H + 3.8), (0.8, H)]),
    ]), dw, 2.2, 2.2)

    # / (72-deg industrial slash matching draw_section_slash) and \
    sw_sl = 11.2
    out['/'] = pack(poly([(sw_sl - 3.0, -0.5), (sw_sl, -0.5), (3.0, H + 0.5), (0.0, H + 0.5)]), sw_sl, 1.6, 1.6)
    out['\\'] = pack(poly([(0.0, -0.5), (3.0, -0.5), (sw_sl, H + 0.5), (sw_sl - 3.0, H + 0.5)]), sw_sl, 1.6, 1.6)

    # - – — _ + =
    out['-'] = pack(rect(0, 11.0, 10.6, 11.0 + hb), 10.6, 1.8, 1.8)
    out['\u2013'] = pack(rect(0, 11.0, 14.0, 11.0 + hb), 14.0, 1.6, 1.6)  # en-dash –
    out['\u2014'] = pack(rect(0, 11.0, 18.0, 11.0 + hb), 18.0, 1.6, 1.6)  # em-dash —
    out['_'] = pack(rect(0, H - 1.0, 14.0, H + 2.0), 14.0, 1.2, 1.2)
    out['+'] = pack(build_geom([rect(0, 11.0, 13.4, 11.0 + hb), rect(5.0, 5.8, 5.0 + vb, 19.6)]), 13.4, 1.8, 1.8)
    out['\u00d7'] = pack(build_geom([
        stroke_seg((1.4, 6.4), (12.0, 17.0), hb),
        stroke_seg((12.0, 6.4), (1.4, 17.0), hb),
    ]), 13.4, 1.8, 1.8)  # multiplication sign ×
    out['='] = pack(build_geom([rect(0, 8.2, 13.4, 8.2 + hb), rect(0, 14.4, 13.4, 14.4 + hb)]), 13.4, 1.8, 1.8)

    # ° (degree symbol — crucial for 0°, solar azimuth)
    dg = 8.4
    out['\u00b0'] = pack(build_geom([chamfer_box(0, 0.2, dg, 0.2 + dg, 2.2, 2.2, 2.2, 2.2)],
                                    [chamfer_box(2.4, 2.6, dg - 2.4, dg - 2.2, 0.9, 0.9, 0.9, 0.9)]),
                         dg, 1.4, 1.8)

    # %
    pw = cw(18.6)
    g_pct = build_geom([
        poly([(pw - 3.6, 0), (pw - 0.6, 0), (3.6, H), (0.6, H)]),
        build_geom([chamfer_box(0, 0.4, 7.6, 8.0, 2.0, 2.0, 2.0, 2.0)],
                   [chamfer_box(2.2, 2.6, 5.4, 5.8, 0.8, 0.8, 0.8, 0.8)]),
        build_geom([chamfer_box(pw - 7.6, H - 8.0, pw, H - 0.4, 2.0, 2.0, 2.0, 2.0)],
                   [chamfer_box(pw - 5.4, H - 5.8, pw - 2.2, H - 2.6, 0.8, 0.8, 0.8, 0.8)]),
    ])
    out['%'] = pack(g_pct, pw, 1.6, 1.6)

    # ( ) [ ] |
    out['('] = pack(build_geom([
        poly([(4.4, -1.0), (8.0, -1.0), (3.4, 4.5), (3.4, H - 3.5), (8.0, H + 2.0), (4.4, H + 2.0),
              (0.0, H - 3.0), (0.0, 4.0)]),
    ]), 8.0, 1.4, 1.4)
    out[')'] = pack(build_geom([
        poly([(0.0, -1.0), (3.6, -1.0), (8.0, 4.0), (8.0, H - 3.0), (3.6, H + 2.0), (0.0, H + 2.0),
              (4.6, H - 3.5), (4.6, 4.5)]),
    ]), 8.0, 1.4, 1.4)
    out['['] = pack(build_geom([rect(0, -1.0, 7.6, 2.0), rect(0, -1.0, 3.0, H + 2.0), rect(0, H - 1.0, 7.6, H + 2.0)]),
                    7.6, 1.6, 1.4)
    out[']'] = pack(build_geom([rect(0, -1.0, 7.6, 2.0), rect(4.6, -1.0, 7.6, H + 2.0), rect(0, H - 1.0, 7.6, H + 2.0)]),
                    7.6, 1.4, 1.6)
    out['|'] = pack(rect(0, -1.5, 2.8, H + 2.0), 2.8, 2.8, 2.8)

    # · • ● (middle dot / status bullet)
    out['\u00b7'] = pack(chamfer_box(0, 10.2, 3.8, 14.0, 1.1, 1.1, 1.1, 1.1), 3.8, 2.4, 2.4)
    out['\u2022'] = pack(chamfer_box(0, 8.6, 6.8, 15.4, 2.0, 2.0, 2.0, 2.0), 6.8, 2.0, 2.0)
    out['\u25cf'] = pack(chamfer_box(0, 7.2, 9.6, 16.8, 2.8, 2.8, 2.8, 2.8), 9.6, 1.8, 1.8)

    # → ← (CTA arrow)
    aw = 17.0
    out['\u2192'] = pack(build_geom([
        rect(0, 10.7, aw - 3.5, 13.7),
        poly([(aw - 7.5, 5.2), (aw - 3.6, 5.2), (aw, 12.2), (aw - 3.6, 19.2), (aw - 7.5, 19.2), (aw - 3.8, 12.2)]),
    ]), aw, 1.6, 1.6)
    out['\u2190'] = pack(build_geom([
        rect(3.5, 10.7, aw, 13.7),
        poly([(7.5, 5.2), (3.6, 5.2), (0, 12.2), (3.6, 19.2), (7.5, 19.2), (3.8, 12.2)]),
    ]), aw, 1.6, 1.6)

    # ! ? # * ' "
    out['!'] = pack(build_geom([rect(0, 0, vb, 16.2), chamfer_box(0, H - dw, vb, H, 0.7, 0.7, 0.7, 0.7)]), vb, 2.2, 2.2)
    out['?'] = pack(build_geom([
        rect(0, 0, 15.0, hb),
        rect(15.0 - vb, 0, 15.0, 12.5),
        rect(6.2, 10.0, 15.0, 10.0 + hb),
        rect(6.2, 10.0, 6.2 + vb, 16.8),
        chamfer_box(6.2, H - dw, 6.2 + vb, H, 0.7, 0.7, 0.7, 0.7),
    ], corner_cuts(15.0, H, ch * 0.8, ch, 0, 0)), 15.0, 1.8, 1.8)
    out['#'] = pack(build_geom([
        rect(3.4, 2.0, 6.4, 22.0), rect(10.6, 2.0, 13.6, 22.0),
        rect(0.4, 7.6, 16.6, 10.4), rect(0.4, 14.0, 16.6, 16.8),
    ]), 17.0, 1.6, 1.6)
    out["'"] = pack(rect(0, 0, 3.2, 7.4), 3.2, 1.8, 1.8)
    out['"'] = pack(build_geom([rect(0, 0, 3.0, 7.4), rect(5.4, 0, 8.4, 7.4)]), 8.4, 1.8, 1.8)
    out['@'] = pack(build_geom([
        rect(0, 0, W, H),
    ], [chamfer_box(2.8, 2.8, W - 2.8, H - 2.8, 1.5, 1.5, 1.5, 1.5)] + corner_cuts(W, H, ch, ch, ch, ch)), W)

    return out


def build_ttf(out_path, family_name, style_name, ps_name, glyph_map, mono=False):
    glyph_order = ['.notdef']
    cmap = {}
    glyphs = {}
    metrics = {}

    # .notdef: clean industrial chamfered hollow box
    nd_geom = build_geom([rect(0, 0, 14.0, 24.0)], [chamfer_box(2.8, 2.8, 11.2, 21.2, 1.2, 1.2, 1.2, 1.2)]
                         + corner_cuts(14.0, 24.0, 3.2, 3.2, 3.2, 3.2))
    glyphs['.notdef'] = geom_to_ttglyph(nd_geom, lsb_design=2.0)
    metrics['.notdef'] = (int(round(18.0 * SCALE)), int(round(2.0 * SCALE)))

    for ch, (geom, w, lsb, adv) in glyph_map.items():
        cp = ord(ch)
        gname = 'space' if ch == ' ' else ('uni%04X' % cp)
        glyph_order.append(gname)
        cmap[cp] = gname
        ttg = geom_to_ttglyph(geom, lsb_design=lsb)
        glyphs[gname] = ttg
        adv_u = int(round(adv * SCALE))
        lsb_u = int(round(lsb * SCALE)) if not geom.is_empty else 0
        metrics[gname] = (adv_u, lsb_u)

    fb = FontBuilder(UPM, isTTF=True)
    fb.setupGlyphOrder(glyph_order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=ASCENDER, descent=DESCENDER)
    fb.setupNameTable({
        'familyName': family_name,
        'styleName': style_name,
        'uniqueFontIdentifier': 'CARLA-TestPlatform-%s-1.0' % ps_name,
        'fullName': '%s %s' % (family_name, style_name),
        'version': 'Version 1.000',
        'psName': ps_name,
        'manufacturer': 'CARLA Autonomous Driving Cloud Simulation Platform',
        'description': 'Industrial holographic cockpit UI typography (45-deg chamfered stencil geometry).',
    })
    fb.setupOS2(
        sTypoAscender=ASCENDER,
        sTypoDescender=DESCENDER,
        sTypoLineGap=0,
        usWinAscent=ASCENDER,
        usWinDescent=abs(DESCENDER),
        sxHeight=X_H,
        sCapHeight=CAP_H,
        usWeightClass=700 if not mono else 500,
        fsType=0,
    )
    fb.setupPost(isFixedPitch=1 if mono else 0)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    fb.save(out_path)
    print('built', out_path, '(%d glyphs, %d bytes)' % (len(glyph_order), os.path.getsize(out_path)))


def find_noto_vf():
    for p in NOTO_VF_CANDIDATES:
        if p and os.path.isfile(p):
            return p
    return None


def slice_noto_cjk(out_dir):
    vf_path = find_noto_vf()
    if not vf_path:
        print('WARNING: NotoSansSC-VF.ttf not found; skipping CJK static slicing.')
        return []
    targets = [
        ('CarlaHoloCJK-Regular.ttf', 440, 'Carla Holo CJK', 'Regular'),
        ('CarlaHoloCJK-Medium.ttf',  540, 'Carla Holo CJK', 'Medium'),
        ('CarlaHoloCJK-Bold.ttf',    700, 'Carla Holo CJK', 'Bold'),
    ]
    built = []
    for fname, wght, fam, sty in targets:
        dst = os.path.join(out_dir, fname)
        if os.path.isfile(dst) and os.path.getsize(dst) > 1000000 and os.environ.get('HOLO_FORCE_CJK') != '1':
            print('cached', dst, '(%d bytes)' % os.path.getsize(dst))
            built.append(dst)
            continue
        f = TTFont(vf_path)
        instancer.instantiateVariableFont(f, {'wght': wght}, inplace=True)
        # Stamp clean OS/2 weight class so UE recognises Regular / Medium / Bold cleanly
        if 'OS/2' in f:
            f['OS/2'].usWeightClass = int(wght)
        f.save(dst)
        f.close()
        print('sliced', dst, '(wght=%d, %d bytes)' % (wght, os.path.getsize(dst)))
        built.append(dst)
    return built


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    print('output dir:', OUT_DIR)
    disp_map = make_glyph_set(stencil=True, mono=False)
    build_ttf(
        os.path.join(OUT_DIR, 'CarlaHoloDisplay.ttf'),
        family_name='Carla Holo Display',
        style_name='Bold',
        ps_name='CarlaHoloDisplay-Bold',
        glyph_map=disp_map,
        mono=False,
    )
    mono_map = make_glyph_set(stencil=False, mono=True)
    build_ttf(
        os.path.join(OUT_DIR, 'CarlaHoloMono.ttf'),
        family_name='Carla Holo Mono',
        style_name='Medium',
        ps_name='CarlaHoloMono-Medium',
        glyph_map=mono_map,
        mono=True,
    )
    slice_noto_cjk(OUT_DIR)
    print('ALL_FONTS_DONE')


if __name__ == '__main__':
    main()
