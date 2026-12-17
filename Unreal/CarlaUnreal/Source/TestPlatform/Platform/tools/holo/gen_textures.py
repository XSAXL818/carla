# -*- coding: utf-8 -*-
# 全息座舱（WBP_CarlaHoloCockpit）的版式真源：
# 一套真正的 6 级字号（每级都有自己的字号与颜色）、更矮的大地图卡、
# 更高的小地图卡，以及一份生成的 C++ 几何头 —— 热区因此不会和它所压着的那张
# 画错位。
#
# 本脚本产出：
#   - 9 张区域贴图 PNG（构建产物，放 Saved/ 下，不入库）
#   - layout_v2.json（当前排版，入库）
#   - hotspots.json / preview_v2.png（构建产物）
#   - Source/TestPlatform/Private/TestPlatformHoloGeometry.h（生成的 C++ 几何头）
#
# 路径全部走环境变量 / 命令行参数，默认值相对脚本位置推导：
#   HOLO_ROOT             工作目录，默认 <工程根>/Saved/holo
#   HOLO_TEX_OUT          贴图输出目录，默认 <HOLO_ROOT>/tex
#   HOLO_LAYOUT_OUT       layout_v2.json 输出路径，默认 <脚本目录>/layout_v2.json
#   HOLO_BASELINE         140 条文本的顺序基线，默认 <脚本目录>/layout.json
#   HOLO_GEOMETRY_HEADER  生成的 C++ 头，默认 <工程根>/Source/TestPlatform/Private/TestPlatformHoloGeometry.h
#   HOLO_HOTSPOTS_OUT     hotspots.json 输出路径，默认 <HOLO_ROOT>/hotspots.json
#   HOLO_PREVIEW_OUT      preview_v2.png 输出路径，默认 <HOLO_ROOT>/preview_v2.png
#   UE_ENGINE_ROOT / TESTPLATFORM_UE_ENGINE / HOLO_FONT_DIR  字体目录（见 gen_common）
import json, math, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_common import *
from PIL import Image, ImageDraw

# gen_common's colour helper C(); the type scale below reuses the name C for the
# caption size, so keep a handle on the function before it is shadowed.
_Ccol = C

# ---------------- 输出路径（环境变量优先，默认相对脚本位置推导） ----------------
# 版式基线（入库）：140 条文本的顺序基准，生成时拿它做 guard。
BASELINE_PATH = os.path.abspath(os.environ.get('HOLO_BASELINE')
                                or os.path.join(HERE, 'layout.json'))
# 当前排版（入库）：生成器写出的 layout_v2.json。
LAYOUT_OUT = os.path.abspath(os.environ.get('HOLO_LAYOUT_OUT')
                             or os.path.join(HERE, 'layout_v2.json'))
# 生成的 C++ 几何头（入库，由本脚本写出，不要手改）。
HEADER_OUT = os.path.abspath(os.environ.get('HOLO_GEOMETRY_HEADER')
                             or os.path.join(PROJECT_ROOT, 'Source', 'TestPlatform',
                                             'Private', 'TestPlatformHoloGeometry.h'))
# 构建产物（不入库）。
HOTSPOTS_OUT = os.path.abspath(os.environ.get('HOLO_HOTSPOTS_OUT')
                               or os.path.join(ROOT, 'hotspots.json'))
PREVIEW_OUT = os.path.abspath(os.environ.get('HOLO_PREVIEW_OUT')
                              or os.path.join(ROOT, 'preview_v2.png'))

# ---------------- type scale ----------------
# 字号（运营方的要求：整体大一点）。UMG 侧按 px*0.75 写入，所以这里是设计稿
# 的字号：H1 26 -> UMG 19.5。
H1, H2, H3, B1, B2, C = 26, 22, 18, 16, 14, 13
H1C = (255, 255, 255)      # page title
H2C = (238, 248, 255)      # section title
H3C = (34, 211, 238)       # card / row title
B1C = (207, 227, 242)      # control body
B2C = (143, 178, 204)      # secondary
CC  = (111, 142, 168)      # caption / mono footnote
DARK = (4, 16, 30)

# 顶栏对称倾角（度）：左翼/左页签向中央下倾 +5°，右翼/右按钮向外上扬 -5°。
HEADER_TILT = 5.0
# 顶栏的三枚页签：第一个是当前页（场景配置），后两个先预留。
TAB_NAMES = ['场景配置', '场景库', 'AI创建']
# 页签的文字登记必须追加在索引末尾（T140..T142），所以先存在这里，
# 由 main() 在所有区域之后统一登记。
TABS = []

# 文本块总数（索引契约）。追加登记时这个数跟着涨，前面的索引一个不动。
EXPECTED_TEXT_COUNT = 140

TEX = {}
HS = {}
BAY_QUADS = {}
LABEL_ANGLES = {}

def save(name, im):
    TEX[name] = im
    im.save(os.path.join(OUT, name + '.png'))
    print('tex', name, im.size)

def hs(name, rx, ry, x, y, w, h):
    HS[name] = [round(rx + x, 2), round(ry + y, 2), round(w, 2), round(h, 2)]

# ---------------- center-clear / edge-fade opacity system ----------------
# 参考图的不透明度纪律：越靠近中央 3D 视口越清晰（不透明度 1.0），越靠近屏幕
# 外缘不透明度越低。只作用在烘焙进贴图的「底板 / 边框 / 网格 / 发光」上，
# 运行时的 UMG 文本不跟着洗灰，保证可读性底线。
# 横向三段（以视口核心 x=420..1450 为清晰区）：
#   x: 0     240    420    1450   1680   1920
#   card/glass: .68  .86    1.0    1.0    .86    .68
#   decor/rim : .50  .78    1.0    1.0    .78    .50
# 纵向上下边缘带（顶 0..64 / 底 980..1080）轻微再收一档。
def _fade_h_panel(x):
    return np.interp(np.asarray(x, dtype=np.float32),
                     [0.0, 240.0, 420.0, 1450.0, 1680.0, 1920.0],
                     [0.68, 0.86, 1.0, 1.0, 0.86, 0.68]).astype(np.float32)


def _fade_h_decor(x):
    return np.interp(np.asarray(x, dtype=np.float32),
                     [0.0, 240.0, 420.0, 1450.0, 1680.0, 1920.0],
                     [0.50, 0.78, 1.0, 1.0, 0.78, 0.50]).astype(np.float32)


def _fade_v_panel(y):
    return np.interp(np.asarray(y, dtype=np.float32),
                     [0.0, 64.0, 980.0, 1080.0],
                     [0.90, 1.0, 1.0, 0.78]).astype(np.float32)


def _fade_v_decor(y):
    return np.interp(np.asarray(y, dtype=np.float32),
                     [0.0, 64.0, 980.0, 1080.0],
                     [0.82, 1.0, 1.0, 0.65]).astype(np.float32)


def _fade_fields(gx, gy, arc=False):
    pf = _fade_h_panel(gx) * _fade_v_panel(gy)
    df = _fade_h_decor(gx) * _fade_v_decor(gy)
    if arc:
        # 侧栏顶/底板块（04 / 06）相对中段 05 再低最多 0.06，形成弧屏纵深。
        af = 1.0 - 0.06 * np.clip(np.abs(np.asarray(gy, dtype=np.float32) - 480.0) / 400.0, 0.0, 1.0)
        pf = pf * af
        df = df * af
    return pf, df


def apply_region_fade(img, ox, oy, arc=False, mode='blend'):
    """按全局坐标 (ox, oy) 给区域贴图的 alpha 乘上中心清晰 / 边缘渐隐场。

    mode='blend'：暗色玻璃底按 panel 曲线、亮色边框/发光按 decor 曲线（按像素亮度混合）；
    mode='panel' / 'decor'：整张图只用一条曲线。
    """
    a = np.asarray(img.convert('RGBA')).astype(np.float32)
    h, w = a.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    pf, df = _fade_fields(ox + xx + 0.5, oy + yy + 0.5, arc=arc)
    if mode == 'blend':
        lum = a[:, :, :3].max(axis=2)
        wgt = np.clip((lum - 45.0) / 110.0, 0.0, 1.0)
        mult = pf * (1.0 - wgt) + df * wgt
    elif mode == 'panel':
        mult = pf
    else:
        mult = df
    a[:, :, 3] = np.clip(a[:, :, 3] * mult, 0.0, 255.0)
    return Image.fromarray(a.astype(np.uint8), 'RGBA')


def apply_card_fade(img, mode='idle'):
    """Map-card artwork follows the same horizontal falloff (card x=30..356).

    idle   : glass fill uses the panel curve, glowing rim uses the decor curve
    active : selected frame stays brighter (0.83 outer -> 0.97 inner) so focus pops
    shot   : map render fades more gently (0.87 outer -> 0.98 inner) keeping legible
    """
    a = np.asarray(img.convert('RGBA')).astype(np.float32)
    h, w = a.shape[:2]
    xx = np.arange(w, dtype=np.float32)[None, :]
    gx = 30.0 + (xx + 0.5) / float(w) * 326.0
    pf = _fade_h_panel(gx)
    if mode == 'shot':
        mult = 0.55 + 0.45 * pf
    elif mode == 'active':
        mult = 0.82 + 0.18 * np.clip((pf - 0.68) / 0.32, 0.0, 1.0)
    else:
        lum = a[:, :, :3].max(axis=2)
        wgt = np.clip((lum - 45.0) / 110.0, 0.0, 1.0)
        df = _fade_h_decor(gx)
        mult = pf * (1.0 - wgt) + df * wgt
    a[:, :, 3] = np.clip(a[:, :, 3] * mult[None, :], 0.0, 255.0)
    return Image.fromarray(a.astype(np.uint8), 'RGBA')


# ---------------- custom section numerals 01..06 ----------------
# 「全息切角模版数字」设计规范（24px 高 × 18px 宽/字，双字间距 3px）：
#   - 字高 24，单字宽 18（宽高比 0.75），竖画 3.8，横画 3.4；
#   - 外拐角 45° 斜切 4.5，内腔/内拐角保留锐利感（孔洞小切角 2.0 保持笔画等宽）；
#   - 统一断笔缺口 2.5px，只在结构转角/横竖衔接处切一刀；
#   - 纵向三段金属渐变 #E6FCFF -> #22D3EE(48%) -> #0B5E7A；
#   - 1px 外轮廓 #22D3EE、左上 1px 白色高光、半径 5px 青色外发光、下移 2px 深底投影；
#   - 编号与中文标题间距 10px，中点放一条 1×18px 竖向渐变青色微线。
NUM_W, NUM_H, NUM_GAP = 18.0, 24.0, 3.0
NUM_VB, NUM_HB, NUM_CH = 3.8, 3.4, 4.5
NUM_BREAK = 2.5


def _nrect(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def _ncbox(x0, y0, x1, y1, tl=0.0, tr=0.0, br=0.0, bl=0.0):
    mx = (x1 - x0) * 0.5
    my = (y1 - y0) * 0.5
    tl, tr = min(tl, mx, my), min(tr, mx, my)
    br, bl = min(br, mx, my), min(bl, mx, my)
    return [(x0 + tl, y0), (x1 - tr, y0), (x1, y0 + tr), (x1, y1 - br),
            (x1 - br, y1), (x0 + bl, y1), (x0, y1 - bl), (x0, y0 + tl)]


def _ncorner_cuts(tl=0.0, tr=0.0, br=0.0, bl=0.0):
    out = []
    if tl > 0:
        out.append([(0.0, 0.0), (tl, 0.0), (0.0, tl)])
    if tr > 0:
        out.append([(NUM_W, 0.0), (NUM_W - tr, 0.0), (NUM_W, tr)])
    if br > 0:
        out.append([(NUM_W, NUM_H), (NUM_W - br, NUM_H), (NUM_W, NUM_H - br)])
    if bl > 0:
        out.append([(0.0, NUM_H), (bl, NUM_H), (0.0, NUM_H - bl)])
    return out


def _num_glyph_ops(d):
    """Return (add_polys, cut_polys) on the 18x24 grid for digit d (0..9)."""
    vb, hb, gap = NUM_VB, NUM_HB, NUM_BREAK
    if d == 0:
        adds = [_nrect(0, 0, NUM_W, NUM_H)]
        cuts = [_ncbox(vb, hb, NUM_W - vb, NUM_H - hb, 2.0, 2.0, 2.0, 2.0),
                _nrect(6.7, -1.0, 8.9, hb - 0.1)]
        cuts += _ncorner_cuts(NUM_CH, NUM_CH, NUM_CH, NUM_CH)
    elif d == 1:
        adds = [_nrect(10.4, 0.0, 14.2, NUM_H),
                [(0.0, 5.2), (5.6, 0.0), (10.4, 0.0), (10.4, 4.2), (4.8, 4.2), (0.0, 9.0)],
                _nrect(14.2, 20.4, 15.8, NUM_H)]
        cuts = []
    elif d == 2:
        adds = [_nrect(0, 0, NUM_W, hb),
                _nrect(NUM_W - vb, 0, NUM_W, 13.4),
                _nrect(0, 10.0, 11.7, 13.4),
                _nrect(0, 10.0, vb, NUM_H),
                _nrect(0, NUM_H - hb, NUM_W, NUM_H)]
        cuts = _ncorner_cuts(NUM_CH, NUM_CH, 3.0, NUM_CH)
    elif d == 3:
        adds = [_nrect(0, 0, NUM_W, hb),
                _nrect(NUM_W - vb, 0, NUM_W, NUM_H),
                _nrect(4.0, 10.0, 11.7, 13.4),
                _nrect(0, NUM_H - hb, NUM_W, NUM_H)]
        cuts = _ncorner_cuts(0.0, NUM_CH, NUM_CH, 0.0)
    elif d == 4:
        adds = [_nrect(NUM_W - vb, 0, NUM_W, NUM_H),
                [(10.4, 0.0), (14.6, 0.0), (4.2, 16.2), (0.0, 16.2)],
                _nrect(0, 15.8, 11.7, 19.2)]
        cuts = []
    elif d == 5:
        adds = [_nrect(0, 0, NUM_W, hb),
                _nrect(0, hb + gap, vb, 13.4),
                _nrect(0, 10.0, NUM_W, 13.4),
                _nrect(NUM_W - vb, 10.0, NUM_W, NUM_H),
                _nrect(0, NUM_H - hb, NUM_W, NUM_H)]
        cuts = _ncorner_cuts(0.0, NUM_CH, NUM_CH, NUM_CH)
    elif d == 6:
        adds = [_nrect(0, 0, 16.0, hb),
                _nrect(0, 0, vb, NUM_H),
                _nrect(vb + gap, 10.0, NUM_W, 13.4),
                _nrect(NUM_W - vb, 10.0, NUM_W, NUM_H),
                _nrect(0, NUM_H - hb, NUM_W, NUM_H)]
        cuts = _ncorner_cuts(NUM_CH, 0.0, NUM_CH, NUM_CH)
    elif d == 7:
        adds = [_nrect(0, 0, NUM_W, hb),
                _nrect(0, 0, 3.4, 7.2),
                [(12.2, hb), (16.4, hb), (9.2, NUM_H), (5.0, NUM_H)]]
        cuts = _ncorner_cuts(0.0, NUM_CH, 0.0, 0.0)
    elif d == 8:
        adds = [[(0, 4.5), (4.5, 0), (13.5, 0), (18, 4.5), (18, 10.0), (16.0, 10.0),
                 (16.0, 13.4), (18, 13.4), (18, 19.5), (13.5, 24), (4.5, 24), (0, 19.5),
                 (0, 13.4), (2.0, 13.4), (2.0, 10.0), (0, 10.0)]]
        cuts = [_ncbox(vb, hb, NUM_W - vb, 10.0, 2.0, 2.0, 0.0, 0.0),
                _ncbox(vb, 13.4, NUM_W - vb, NUM_H - hb, 0.0, 0.0, 2.0, 2.0),
                _nrect(8.0, 9.6, 10.0, 13.8)]
    else:  # 9 (180-degree companion of 6)
        adds = [_nrect(0, 0, NUM_W, hb),
                _nrect(NUM_W - vb, 0, NUM_W, NUM_H),
                _nrect(0, 0, vb, 13.4),
                _nrect(0, 10.0, 11.7, 13.4),
                _nrect(2.0, NUM_H - hb, NUM_W, NUM_H)]
        cuts = _ncorner_cuts(NUM_CH, NUM_CH, NUM_CH, 0.0)
    return adds, cuts


def _num_digit_mask(digit, S):
    gw, gh = int(round(NUM_W * S)), int(round(NUM_H * S))
    m = Image.new('L', (gw, gh), 0)
    dr = ImageDraw.Draw(m)
    adds, cuts = _num_glyph_ops(digit)
    for poly in adds:
        dr.polygon([(x * S, y * S) for x, y in poly], fill=255)
    for poly in cuts:
        dr.polygon([(x * S, y * S) for x, y in poly], fill=0)
    return m


def _paste_rgba_clipped(dst, src, dx, dy):
    sx0, sy0 = max(0, -dx), max(0, -dy)
    ex, ey = min(src.width, dst.width - dx), min(src.height, dst.height - dy)
    if ex > sx0 and ey > sy0:
        dst.alpha_composite(src.crop((sx0, sy0, ex, ey)), dest=(dx + sx0, dy + sy0))


def _section_emit(dst, band, color_rgb, alpha, mode):
    """Alpha-composite one straight-RGBA layer (rgb 0..255, alpha 0..1) onto `dst` (rgb 0..255, a 0..1)."""
    c = np.array(color_rgb, dtype=np.float32)
    if mode == 'body':
        pass
    a_s = np.clip(alpha, 0.0, 1.0)[..., None]
    da = dst[..., 3:4]
    oa = a_s + da * (1.0 - a_s)
    dst[..., :3] = np.where(oa > 1e-6, (c * a_s + dst[..., :3] * da * (1.0 - a_s)) / np.maximum(oa, 1e-6), 0.0)
    dst[..., 3:4] = oa


def draw_section_numeral(L, x, y, num, layer_ox=0.0, layer_oy=0.0):
    if not num or not all(ch.isdigit() for ch in num):
        return
    n = len(num)
    gw = n * NUM_W + (n - 1) * NUM_GAP
    gh = NUM_H
    S4 = SS
    GS = SS * 2                 # 8x glyph supersampling, downsampled to the 4x layer
    pad = 8.0                   # design px padding for bloom + shadow
    pw = int(round((gw + 2.0 * pad) * S4))
    ph = int(round((gh + 2.0 * pad) * S4))
    # ---- glyph union mask at GS, resampled to the layer's 4x grid ----
    mh = Image.new('L', (int(round((gw + 2.0 * pad) * GS)), int(round((gh + 2.0 * pad) * GS))), 0)
    for i, ch in enumerate(num):
        gm = _num_digit_mask(int(ch), GS)
        px = int(round((pad + i * (NUM_W + NUM_GAP)) * GS))
        py = int(round(pad * GS))
        box = (px, py, px + gm.width, py + gm.height)
        mh.paste(ImageChops.lighter(mh.crop(box), gm), (px, py))
    mask4 = mh.resize((pw, ph), Image.LANCZOS)
    m = np.asarray(mask4).astype(np.float32) / 255.0
    # ---- vertical three-stop metallic gradient ----
    yy = np.arange(ph, dtype=np.float32)[:, None]
    t = np.clip((yy / S4 - pad) / gh, 0.0, 1.0)[:, 0]
    c_top = np.array([0xE6, 0xFC, 0xFF], np.float32)
    c_mid = np.array([0x22, 0xD3, 0xEE], np.float32)
    c_bot = np.array([0x0B, 0x5E, 0x7A], np.float32)
    grad = np.zeros((ph, 3), np.float32)
    for c in range(3):
        grad[:, c] = np.where(t <= 0.48,
                              c_top[c] + (c_mid[c] - c_top[c]) * (t / 0.48),
                              c_mid[c] + (c_bot[c] - c_mid[c]) * ((t - 0.48) / 0.52))
    dst = np.zeros((ph, pw, 4), np.float32)       # rgb 0..255, a 0..1
    # outer glow (radius 5 design px, #22D3EE alpha 0.26)
    glow = np.asarray(mask4.filter(ImageFilter.GaussianBlur(5.0 * S4))).astype(np.float32) / 255.0
    _section_emit(dst, None, (34, 211, 238), glow * 0.26, 'glow')
    # drop shadow (offset 0,2; slight blur; #020812 alpha 0.85)
    sh = ImageChops.offset(mask4, 0, int(round(2.0 * S4)))
    sh_a = np.asarray(sh).copy()
    sh_a[:int(round(2.0 * S4)), :] = 0
    sh = Image.fromarray(sh_a).filter(ImageFilter.GaussianBlur(1.2 * S4))
    sh_f = np.asarray(sh).astype(np.float32) / 255.0
    _section_emit(dst, None, (2, 8, 18), sh_f * 0.85, 'shadow')
    # 1px cyan outline
    k = int(round(1.0 * S4)) * 2 + 1
    dil = np.asarray(mask4.filter(ImageFilter.MaxFilter(k))).astype(np.float32) / 255.0
    _section_emit(dst, None, (34, 211, 238), np.clip(dil - m, 0.0, 1.0) * 0.75, 'rim')
    # metallic body
    body_a = m[..., None]
    da = dst[..., 3:4]
    oa = body_a + da * (1.0 - body_a)
    dst[..., :3] = np.where(oa > 1e-6, (grad[:, None, :] * body_a + dst[..., :3] * da * (1.0 - body_a)) / np.maximum(oa, 1e-6), 0.0)
    dst[..., 3:4] = oa
    # top-left 1px highlight (#FFFFFF alpha 0.55)
    d = int(round(1.0 * S4))
    shifted = np.zeros_like(m)
    shifted[d:, d:] = m[:-d, :-d]
    hl = np.clip(m - shifted, 0.0, 1.0) * 0.55
    _section_emit(dst, None, (255, 255, 255), hl, 'hl')
    out = np.zeros((ph, pw, 4), np.uint8)
    out[:, :, :3] = np.clip(dst[:, :, :3], 0.0, 255.0).astype(np.uint8)
    out[:, :, 3] = np.clip(dst[:, :, 3] * 255.0, 0.0, 255.0).astype(np.uint8)
    pim = Image.fromarray(out, 'RGBA')
    dx = int(round((x - layer_ox - pad) * S4))
    dy = int(round((y - layer_oy - pad) * S4))
    _paste_rgba_clipped(L.im, pim, dx, dy)


def draw_section_divider(L, gx, y0, y1, layer_ox=0.0, layer_oy=0.0,
                         rgb=(34, 211, 238), alpha=0.32, thick=1.0):
    pad = 1.0
    w_d = thick + 2.0 * pad
    h_d = max(1.0, y1 - y0)
    pw = max(1, int(round(w_d * SS)))
    ph = max(1, int(round(h_d * SS)))
    xx = (np.arange(pw, dtype=np.float32) + 0.5) / SS - w_d * 0.5
    tt = (np.arange(ph, dtype=np.float32) + 0.5) / (h_d * SS)
    xmask = np.clip((thick * 0.5 + 0.35 - np.abs(xx)) / 0.7, 0.0, 1.0)
    fade = np.sin(np.pi * np.clip(tt, 0.0, 1.0)) ** 0.8
    a = np.clip(xmask[None, :] * fade[:, None] * alpha, 0.0, 1.0)
    arr = np.zeros((ph, pw, 4), np.uint8)
    arr[:, :, 0], arr[:, :, 1], arr[:, :, 2] = rgb
    arr[:, :, 3] = (a * 255.0).astype(np.uint8)
    pim = Image.fromarray(arr, 'RGBA')
    dx = int(round((gx - layer_ox - w_d * 0.5) * SS))
    dy = int(round((y0 - layer_oy) * SS))
    _paste_rgba_clipped(L.im, pim, dx, dy)


# ---------------- coordinated section titles (CJK) ----------------
# 与 01..06 切角数字同源的中文标题材质（经右侧 Neon 顾问评审）：
#   - 同源不同亮：数字底部 #0B5E7A 过暗，汉字笔画密集，改提亮约 1.5 档：
#     0% #FFFFFF -> 44% #D8F7FF -> 52% #96E5FA（金属折光带）-> 100% #45B2CE；
#   - 字重：DroidSansFallback 8× 超采样 + 描边加粗 0.5px/边，横向拉伸 1.04×，
#     字距 +1.0px（比顾问的 1.06×/+2.5px 略收，保证 02 梯形内与指数标签仍留白）；
#   - 左上内高光 0.8px (#FFF α0.55)、0.8px 青色外轮廓 (#22D3EE α0.45)、
#     4.5px 青色外发光 (#22D3EE α0.22)、下移 2px 深底投影 (#020812 α0.88)；
#   - 编号与标题总间距 12px，中点用 72° 右倾单斜杠 (1.6px × 18px, #22D3EE α0.8)
#     加 2px 顶部亮点；标题下方 +3px 处一条 1.5px 底边光带（右端加长 14px 并 45° 斜切，
#     水平渐变 #22D3EE 0.55 -> #2DD4BF 0.18 -> 0）。
TITLE_GAP = 12.0
TITLE_STRETCH = 1.04
TITLE_TRACK = 1.0
TITLE_BOLD = 0.5
_TITLE_GRAD_POS = [0.0, 0.44, 0.52, 1.0]
_TITLE_GRAD_RGB = [(0xFF, 0xFF, 0xFF), (0xD8, 0xF7, 0xFF),
                   (0x96, 0xE5, 0xFA), (0x45, 0xB2, 0xCE)]
_TITLE_MASK_CACHE = {}


def _render_title_mask(text, px):
    """8× supersampled CJK Bold ink mask (tight bbox, horizontally stretched).
    Uses CarlaHoloCJK-Bold (Noto Sans SC 700, genuine bold without faux stroke);
    falls back to DroidSansFallback + TITLE_BOLD when custom fonts are absent."""
    key = (text, float(px))
    if key in _TITLE_MASK_CACHE:
        return _TITLE_MASK_CACHE[key]
    GS = SS * 2
    fp = font_paths()
    cjk_path = fp.get('cjk_bold') or fp['cjk']
    is_custom_bold = os.path.basename(cjk_path).startswith('CarlaHoloCJK')
    font = ImageFont.truetype(cjk_path, int(round(px * GS)))
    track = TITLE_TRACK * GS
    stroke = 0 if is_custom_bold else int(round(TITLE_BOLD * GS))
    advs = [font.getlength(ch) for ch in text]
    W = int(math.ceil(sum(advs) + track * max(0, len(text) - 1) + 4 * stroke + 24))
    H = int(math.ceil(px * GS * 2.6))
    m = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(m)
    baseline = int(round(px * GS * 1.65))
    cx = 2.0 * stroke + 8.0
    for ch, a in zip(text, advs):
        d.text((cx, baseline), ch, font=font, fill=255, anchor='ls',
               stroke_width=stroke, stroke_fill=255)
        cx += a + track
    bbox = m.getbbox()
    if bbox is None:
        crop = Image.new('L', (1, 1), 0)
    else:
        crop = m.crop(bbox)
    nw = max(1, int(round(crop.width * TITLE_STRETCH)))
    if nw != crop.width:
        crop = crop.resize((nw, crop.height), Image.LANCZOS)
    res = (crop, nw / float(GS), crop.height / float(GS), GS)
    _TITLE_MASK_CACHE[key] = res
    return res


def measure_holo_title(text, px):
    """Visual width (design px) of the baked section title."""
    _, dw, _, _ = _render_title_mask(text, px)
    return dw


def draw_section_title_text(L, x, cy, text, px, layer_ox=0.0, layer_oy=0.0):
    """Bake the Chinese section title with the same holographic metal material
    as the 01..06 numerals (slightly brighter so dense CJK strokes stay crisp)."""
    crop, dw, dh, GS = _render_title_mask(text, px)
    pad_l, pad_r, pad_t, pad_b = 12.0, 20.0, 12.0, 14.0
    w4 = max(1, int(round(dw * SS)))
    h4 = max(1, int(round(dh * SS)))
    mask4 = crop.resize((w4, h4), Image.LANCZOS)
    pw = w4 + int(round((pad_l + pad_r) * SS))
    ph = h4 + int(round((pad_t + pad_b) * SS))
    mask = Image.new('L', (pw, ph), 0)
    mask.paste(mask4, (int(round(pad_l * SS)), int(round(pad_t * SS))))
    m = np.asarray(mask).astype(np.float32) / 255.0
    # vertical metallic gradient over ink height
    yy = (np.arange(ph, dtype=np.float32) / SS - pad_t) / max(dh, 1e-3)
    tt = np.clip(yy, 0.0, 1.0)
    grad = np.zeros((ph, 3), np.float32)
    for c in range(3):
        grad[:, c] = np.interp(tt, _TITLE_GRAD_POS, [g[c] for g in _TITLE_GRAD_RGB])
    dst = np.zeros((ph, pw, 4), np.float32)       # rgb 0..255, a 0..1
    # outer glow (4.5px, #22D3EE alpha 0.22)
    glow = np.asarray(mask.filter(ImageFilter.GaussianBlur(4.5 * SS))).astype(np.float32) / 255.0
    _section_emit(dst, None, (34, 211, 238), glow * 0.22, 'glow')
    # drop shadow (0, +2px, blur 1.25px, #020812 alpha 0.88)
    dy = int(round(2.0 * SS))
    sh = np.zeros_like(m)
    sh[dy:, :] = m[:-dy, :]
    sh_im = Image.fromarray(np.clip(sh * 255.0, 0, 255).astype(np.uint8)).filter(
        ImageFilter.GaussianBlur(1.25 * SS))
    sh_f = np.asarray(sh_im).astype(np.float32) / 255.0
    _section_emit(dst, None, (2, 8, 18), sh_f * 0.88, 'shadow')
    # 0.8px cyan outline (alpha 0.45)
    k = int(round(0.8 * SS)) * 2 + 1
    dil = np.asarray(mask.filter(ImageFilter.MaxFilter(k))).astype(np.float32) / 255.0
    _section_emit(dst, None, (34, 211, 238), np.clip(dil - m, 0.0, 1.0) * 0.45, 'rim')
    # metallic body
    body = m[..., None]
    da = dst[..., 3:4]
    oa = body + da * (1.0 - body)
    dst[..., :3] = np.where(oa > 1e-6, (grad[:, None, :] * body + dst[..., :3] * da * (1.0 - body)) / np.maximum(oa, 1e-6), 0.0)
    dst[..., 3:4] = oa
    # top-left inner highlight (offset (+0.5, +0.75) design px, #FFF alpha 0.55)
    sx_, sy_ = int(round(0.5 * SS)), int(round(0.75 * SS))
    shifted = np.zeros_like(m)
    shifted[sy_:, sx_:] = m[:-sy_, :-sx_]
    hl = np.clip(m - shifted, 0.0, 1.0) * 0.55
    _section_emit(dst, None, (255, 255, 255), hl, 'hl')
    out = np.zeros((ph, pw, 4), np.uint8)
    out[:, :, :3] = np.clip(dst[:, :, :3], 0.0, 255.0).astype(np.uint8)
    out[:, :, 3] = np.clip(dst[:, :, 3] * 255.0, 0.0, 255.0).astype(np.uint8)
    pim = Image.fromarray(out, 'RGBA')
    dx0 = int(round((x - layer_ox - pad_l) * SS))
    dy0 = int(round((cy - dh * 0.5 - layer_oy - pad_t) * SS))
    _paste_rgba_clipped(L.im, pim, dx0, dy0)
    # bottom accent light band: +3px under ink, 1.5px high, +14px right extension,
    # 45° cut right end, #22D3EE 0.55 -> #2DD4BF 0.18 -> 0 gradient.
    band_x = x - layer_ox
    band_y = cy + dh * 0.5 + 3.0 - layer_oy
    band_w = dw + 14.0
    band_h = 1.5
    cut = 1.5
    padb = 6.0
    bw = int(round((band_w + 2.0 * padb) * SS))
    bh = int(round((band_h + 2.0 * padb) * SS))
    # supersample band 2× over the layer's 4× grid for a crisp diagonal cut
    bw2 = int(round((band_w + 2.0 * padb) * GS))
    bh2 = int(round((band_h + 2.0 * padb) * GS))
    bm = Image.new('L', (bw2, bh2), 0)
    bd = ImageDraw.Draw(bm)
    bx0 = padb * GS
    by0 = padb * GS
    poly = [(bx0, by0), (bx0 + (band_w - cut) * GS, by0),
            (bx0 + band_w * GS, by0 + band_h * GS),
            (bx0, by0 + band_h * GS)]
    bd.polygon(poly, fill=255)
    bm4 = np.asarray(bm.resize((bw, bh), Image.LANCZOS)).astype(np.float32) / 255.0
    xg = ((np.arange(bw, dtype=np.float32) + 0.5) / SS - padb) / max(band_w, 1e-3)
    xg = np.clip(xg, 0.0, 1.0)
    c0, c1 = np.array([34.0, 211.0, 238.0]), np.array([45.0, 212.0, 191.0])
    a0, a1 = 0.55, 0.18
    # gradient: 0 -> 0.6 color/alpha to teal 0.18, then fade to 0 at right end
    wmix = np.clip(xg / 0.6, 0.0, 1.0)
    color = c0[None, :] * (1.0 - wmix[:, None]) + c1[None, :] * wmix[:, None]
    alpha = np.where(xg <= 0.6, a0 + (a1 - a0) * (xg / 0.6), a1 * (1.0 - (xg - 0.6) / 0.4))
    arr = np.zeros((bh, bw, 4), np.float32)
    arr[:, :, :3] = color[None, :, :]
    arr[:, :, 3] = bm4 * alpha[None, :] * 255.0
    band_im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
    _paste_rgba_clipped(L.im, band_im,
                        int(round((band_x - padb) * SS)),
                        int(round((band_y - padb) * SS)))


def draw_section_slash(L, gx, y0, y1, layer_ox=0.0, layer_oy=0.0):
    """72° right-leaning single slash divider with a tiny white top glint."""
    cx = gx - layer_ox
    ya = y0 - layer_oy
    yb = y1 - layer_oy
    dx = (yb - ya) / math.tan(math.radians(72.0)) * 0.5
    p_bot = (cx - dx, yb)
    p_top = (cx + dx, ya)
    L.glow_line([p_bot, p_top], Q('#6622d3ee'), width=2.6, blur=2.2)
    L.line([p_bot, p_top], Q('#e022d3ee'), 1.7)
    L.line([(p_top[0] - 1.6, p_top[1] + 1.0), (p_top[0] + 0.4, p_top[1] + 1.0)],
           Q('#f2e6fcff'), 2.0)


def bake_tracked_text(L, text, cx, cy, px, color, tracking=0.0, shadow=True):
    """Bake decorative (non-registered) tracked mono text centered at (cx, cy) in region coords."""
    S = SS
    font = fnt(font_paths()['mono'], px * S)
    adv = [font.getlength(ch) for ch in text]
    total = sum(adv) + tracking * S * max(0, len(text) - 1)
    x0 = cx * S - total * 0.5
    base_y = cy * S + 0.36 * px * S
    tmp = Image.new('RGBA', L.im.size, (0, 0, 0, 0))
    td = ImageDraw.Draw(tmp)

    def run(fill, ox, oy, extra=0):
        xx = x0 + ox
        for ch, a in zip(text, adv):
            td.text((xx, base_y + oy), ch, font=font, fill=fill, anchor='ls')
            if extra:
                td.text((xx + extra, base_y + oy), ch, font=font, fill=fill, anchor='ls')
            xx += a + tracking * S

    if shadow:
        run((2, 8, 18, 191), 0.0, 1.0 * S)
    run(color, 0.0, 0.0, extra=1)      # +0.25 design px faux bold
    L.im.alpha_composite(tmp)


def section_title2(L, x, y, num, cn, region, en=None, center_x=None, px_bump=0,
                   layer_ox=0.0, layer_oy=0.0):
    """编号 + 中文标题（+ 可选的英文副标题）。

    **所有带编号的卡片标题都走这一个入口**：编号 01..06 使用专属「全息切角模版
    数字」矢量字形，中文标题使用同源「冰白金属 + 青色外发光」烘焙字形（见上方
    两项规范），一起直接烘进区域贴图；对应文本块仍然登记（140 条索引契约不能
    删/不能换序），但标记 hidden=True 由 apply_layout.py 折叠。标题起点按新数字
    宽度 + 12px 间距（含中间 72° 斜杠分隔）推算。

    英文副标题已不显示，登记保留并 hidden；车辆台 02 那条复用已有两条空登记。
    """
    tpx = H2 + px_bump
    num_w = len(num) * NUM_W + max(0, len(num) - 1) * NUM_GAP
    gap = TITLE_GAP
    cn_w = measure_holo_title(cn, tpx)
    if center_x is not None:
        x = center_x - (num_w + gap + cn_w) / 2.0
    # 编号与中文标题文本块：保留索引契约位置，折叠不显示（已烘进贴图）。
    add_text(region, num, x, y + 12, tpx, H3C, bold=True, mono=True, hidden=True)
    nx = x + num_w + gap
    add_text(region, cn, nx, y + 12, tpx, H2C, bold=True, hidden=True)
    if en is not None:
        add_text(region, en, nx, y + 29, C + px_bump, B2C, mono=True, hidden=True)
    draw_section_numeral(L, x, y, num, layer_ox=layer_ox, layer_oy=layer_oy)
    draw_section_slash(L, x + num_w + gap * 0.5, y + 3.0, y + 21.0,
                       layer_ox=layer_ox, layer_oy=layer_oy)
    draw_section_title_text(L, nx, y + 12.0, cn, tpx,
                            layer_ox=layer_ox, layer_oy=layer_oy)

def seg_ctrl2(L, x, y, w, h, items, sel, region, px=B2, mono=False):
    L.rrect(x, y, w, h, 3, fill=Q('#e6040c18'), outline=Q('#3822d3ee'), width=1)
    n = len(items); iw = (w - 2) / n
    for i, it in enumerate(items):
        ix = x + 1 + i * iw; iy = y + 1; ih = h - 2
        if i == sel:
            L.rrect(ix, iy, iw, ih, 2, fill=Q('#3d22d3ee'), outline=col(CYAN), width=1)
        add_text(region, it, ix, y + h / 2.0, px, H1C if i == sel else B2C,
                 bold=(i == sel), mono=mono, align='C', w=iw)
    return iw

def checkbox2(L, x, yc, label, checked, region, px=B2, mono=False):
    by = yc - 7
    L.rrect(x, by, 14, 14, 2, fill=Q('#2a2dd4bf') if checked else _Ccol('#050e1a'),
            outline=col(TEAL) if checked else col(CC), width=1)
    if checked:
        L.line([(x + 3.0, yc + 0.3), (x + 5.8, yc + 3.0), (x + 11.0, yc - 3.4)], col(TEAL), 1.6)
    add_text(region, label, x + 20, yc, px, B2C, mono=mono)
    return 20 + measure(label, px, False, mono)

def minimap(L, x, y, w, h, variant):
    sx = lambda v: x + v / 90.0 * w
    sy = lambda v: y + v / 42.0 * h
    L.poly([(sx(45), sy(6)), (sx(82), sy(22)), (sx(45), sy(38)), (sx(8), sy(22))], outline=Q('#5522d3ee'), width=1.0)
    if variant == 0:
        L.poly([(sx(28), sy(24)), (sx(28), sy(14)), (sx(42), sy(9)), (sx(42), sy(19)), (sx(28), sy(24)),
                (sx(48), sy(27)), (sx(48), sy(15)), (sx(62), sy(11)), (sx(62), sy(23)), (sx(48), sy(27))],
               fill=Q('#2922d3ee'), outline=col(CYAN), width=1.2)
    elif variant == 1:
        pts = quad((sx(18), sy(22)), (sx(45), sy(12)), (sx(72), sy(22))) + [(sx(32), sy(28)), (sx(58), sy(14))]
        L.line(pts, col(TEAL), 1.3)
    else:
        pts = quad((sx(22), sy(26)), (sx(38), sy(14)), (sx(55), sy(24))) + quad((sx(55), sy(24)), (sx(65), sy(18)), (sx(74), sy(18)))
        L.line(pts, col(CYAN), 1.3)

# ---------------- 视口轮廓（gen_bg 的开洞与 gen_viewport 的边框同源） ----------------
# 视口不是画出来的：底图在这里开一个洞，实时 3D 画面从洞里透出来。所以开洞的
# 多边形和边框的多边形必须同一份 —— 两处一旦不同源，3D 画面就会从框线外面漏
# 出来。参考图的轮廓纪律：左右两条竖边是严格垂直直线（x=2 / x=1010），但上下
# 两边是向中心内凹的弧线 —— 上边从两角向中央标题槽平缓下弯，下边从两角向中央
# 02 梯形平缓上收；四角 45° 切角 20px。弧线用全宽抛物线采样，与内侧描边平行。
VIEW_W, VIEW_H = 1012, 642
VIEW_RX, VIEW_RY = 428, 86
VIEW_BOTTOM_Y = 598.0          # 外轮廓底部两角的 y
TRAP_TOP_Y = 578.0             # 02 梯形上沿（落在下边内凹弧的中央）
TRAP_BOTTOM_Y = 634.0
TRAP_TOP_X = (320.0, 692.0)    # 梯形上沿，中心 x=506
TRAP_BOTTOM_X = (346.0, 666.0) # 梯形下沿，仍以 x=506 为对称轴
TITLE_FOOT_X = (294.0, 718.0)  # 顶边内凹弧与标题槽底边（y=20）的交点
# 全宽二次曲线：x(t)=x0+span*t, y_top=2+4D*t*(1-t), y_bot=598-4D*t*(1-t)
# D 取值让曲线在 x=294 / x=320 处恰好落到标题槽底 y=20 / 梯形上沿 y=578。
_T_TOP_CUT = (TITLE_FOOT_X[0] - 22.0) / 968.0
VIEW_TOP_D = (20.0 - 2.0) / (4.0 * _T_TOP_CUT * (1.0 - _T_TOP_CUT))
_T_BOT_CUT = (TRAP_TOP_X[0] - 22.0) / 968.0
VIEW_BOT_D = (VIEW_BOTTOM_Y - TRAP_TOP_Y) / (4.0 * _T_BOT_CUT * (1.0 - _T_BOT_CUT))
_T_ITOP_CUT = (290.0 - 24.0) / 964.0
VIEW_ITOP_D = (26.0 - 8.0) / (4.0 * _T_ITOP_CUT * (1.0 - _T_ITOP_CUT))


def _view_top_pt(t):
    return (22.0 + 968.0 * t, 2.0 + 4.0 * VIEW_TOP_D * t * (1.0 - t))


def _view_bottom_pt(t):
    return (22.0 + 968.0 * t, VIEW_BOTTOM_Y - 4.0 * VIEW_BOT_D * t * (1.0 - t))


def _view_itop_pt(t):
    return (24.0 + 964.0 * t, 8.0 + 4.0 * VIEW_ITOP_D * t * (1.0 - t))


def _view_ibottom_pt(t):
    return (24.0 + 964.0 * t, 592.0 - 4.0 * VIEW_BOT_D * t * (1.0 - t))


def view_body_polys():
    """Outer / inner closed silhouettes: straight vertical sides (x=2/1010 and
    x=8/1004) + inward-bowed top/bottom curves + top title notch + bottom 02
    trapezoid. Sampled densely so PIL lines/polygons stay smooth at 4x SS."""
    n = 24
    outer = []
    outer += [_view_top_pt(t) for t in np.linspace(0.0, _T_TOP_CUT, n)]
    outer += [(TITLE_FOOT_X[1], 20.0)]
    outer += [_view_top_pt(t) for t in np.linspace(1.0 - _T_TOP_CUT, 1.0, n)]
    outer += [(990.0, 2.0), (1010.0, 22.0), (1010.0, 578.0), (990.0, VIEW_BOTTOM_Y)]
    outer += [_view_bottom_pt(t) for t in np.linspace(1.0, 1.0 - _T_BOT_CUT, n)]
    outer += [(TRAP_TOP_X[1], TRAP_TOP_Y), (TRAP_BOTTOM_X[1], TRAP_BOTTOM_Y),
              (TRAP_BOTTOM_X[0], TRAP_BOTTOM_Y), (TRAP_TOP_X[0], TRAP_TOP_Y)]
    outer += [_view_bottom_pt(t) for t in np.linspace(_T_BOT_CUT, 0.0, n)]
    outer += [(22.0, VIEW_BOTTOM_Y), (2.0, 578.0), (2.0, 22.0)]
    inner = []
    inner += [_view_itop_pt(t) for t in np.linspace(0.0, _T_ITOP_CUT, n)]
    inner += [(722.0, 26.0)]
    inner += [_view_itop_pt(t) for t in np.linspace(1.0 - _T_ITOP_CUT, 1.0, n)]
    inner += [(988.0, 8.0), (1004.0, 24.0), (1004.0, 576.0), (988.0, 592.0)]
    inner += [_view_ibottom_pt(t) for t in np.linspace(1.0, 0.0, 40)]
    inner += [(24.0, 592.0), (8.0, 576.0), (8.0, 24.0)]
    outer = [(float(x), float(y)) for x, y in outer]
    inner = [(float(x), float(y)) for x, y in inner]
    return outer, inner


def view_trap_poly():
    return [(TRAP_TOP_X[0], TRAP_TOP_Y), (TRAP_TOP_X[1], TRAP_TOP_Y),
            (TRAP_BOTTOM_X[1], TRAP_BOTTOM_Y), (TRAP_BOTTOM_X[0], TRAP_BOTTOM_Y)]

# =============== 0. background ===============
def gen_bg():
    w, h = 1920, 1080
    arr = np.zeros((h, w, 4), dtype=np.float32)
    # 黑曜石深蓝基底（#030914 -> #051222，暗黑蓝占比 >85%，避免亮青叠加亮背景发灰）
    stops = [(0.0, _Ccol('#030914')), (0.55, _Ccol('#040d1a')), (1.0, _Ccol('#051222'))]
    ys = np.linspace(0, 1, h, endpoint=False)
    for ch in range(3):
        arr[:, :, ch] = np.interp(ys, [s[0] for s in stops], [s[1][ch] for s in stops])[:, None]
    # 极克制的环境微光（仅作深层氛围，不抢卡片前景）；外围随不透明度场衰减。
    yy, xx = np.mgrid[0:h, 0:w]
    df_bg = _fade_h_decor(xx + 0.5) * _fade_v_decor(yy + 0.5)
    glow_arr = np.zeros((h, w, 3), dtype=np.float32)
    def add_glow_pool(gx, gy, rx, ry, rgb, strength):
        d2 = ((xx - gx) / rx) ** 2 + ((yy - gy) / ry) ** 2
        g = np.exp(-2.4 * d2) * strength
        for ch in range(3):
            glow_arr[:, :, ch] += rgb[ch] * g
    add_glow_pool(930.0, 40.0, 460.0, 110.0, (24.0, 175.0, 215.0), 0.08)
    add_glow_pool(934.0, 420.0, 620.0, 360.0, (20.0, 145.0, 195.0), 0.06)
    arr[:, :, :3] += glow_arr * df_bg[:, :, None]
    # 底层玻璃底板：半透明深色磨砂玻璃（70%~77%），中央挖出地图预览窗口。
    # 越靠屏幕外缘越厚越沉，中间稍薄 —— 背后的实时 3D 画面以「雾面微光」透上来，
    # 而不是被一块纯色板彻底挡死；02/03 等模块坐在同一块玻璃上，不再各自铺底色。
    alpha_stops = [(0.0, 180.0), (0.35, 184.0), (0.70, 189.0), (1.0, 194.0)]
    arr[:, :, 3] = np.interp(ys, [s[0] for s in alpha_stops], [s[1] for s in alpha_stops])[:, None]
    # 磨砂体感三件套：低频厚度不均、斜向受光高光带、上下边缘玻璃反光。
    # 没有这三样，半透明底板在截图里仍然像一块纯色板。
    rng = np.random.default_rng(20261216)
    m = rng.normal(0.0, 1.0, (h // 26 + 2, w // 26 + 2)).astype(np.float32)
    m = np.asarray(Image.fromarray(((m * 18.0) + 128.0).clip(0, 255).astype(np.uint8))
                   .resize((w, h), Image.BICUBIC), dtype=np.float32)
    m = np.clip((m - 128.0) / 18.0, -3.0, 3.0) / 3.0
    arr[:, :, :3] += (m * 2.6)[:, :, None]
    arr[:, :, 3] += m * 3.0
    nlen = math.hypot(0.82, -0.57)
    proj = (xx * 0.82 + yy * -0.57) / nlen
    sheen = (np.exp(-0.5 * ((proj - 560.0) / 250.0) ** 2) * 0.055
             + np.exp(-0.5 * ((proj - 1180.0) / 170.0) ** 2) * 0.030)
    arr[:, :, :3] += sheen[:, :, None] * np.array([130.0, 205.0, 235.0], dtype=np.float32)
    arr[:, :, 3] += sheen * 46.0
    edge_glow = (np.clip(1.0 - yy / 3.0, 0.0, 1.0) * 0.16
                 + np.clip((yy - (h - 3.0)) / 3.0, 0.0, 1.0) * 0.07)
    arr[:, :, :3] += edge_glow[:, :, None] * np.array([120.0, 210.0, 240.0], dtype=np.float32)
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
    ov = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    step = 44; cx = w / 2; cy = h * 0.42; maxR = math.sqrt(cx * cx + cy * cy)
    for x in range(0, w + 1, step):
        a = 0.04 * (1 - abs(x - cx) / maxR) * 0.85
        if a > 0: d.line([(x, 0), (x, h)], fill=col(CYAN, a), width=1)
    for y in range(0, h + 1, step):
        a = 0.04 * (1 - abs(y - cy) / (h / 2)) * 0.85
        if a > 0: d.line([(0, y), (w, y)], fill=col(CYAN, a), width=1)
    # 环境网格同样是「外围装饰」，按 decor 曲线向屏幕外缘渐隐（中心 1.0 -> 边缘 0.5）。
    ova = np.asarray(ov).astype(np.float32)
    ova[:, :, 3] *= df_bg
    ov = Image.fromarray(np.clip(ova, 0, 255).astype(np.uint8), 'RGBA')
    im.alpha_composite(ov)
    arr = np.asarray(im).copy().astype(np.float32)
    # 开洞 + 边缘羽化（8px 高斯羽化，靠近视口柔和过渡至完全透明）
    _, inner = view_body_polys()
    hole_ss = Image.new('L', (w * SS, h * SS), 0)
    ImageDraw.Draw(hole_ss).polygon([((VIEW_RX + x) * SS, (VIEW_RY + y) * SS) for x, y in inner], fill=255)
    hole = hole_ss.resize((w, h), Image.LANCZOS)
    feather = hole.filter(ImageFilter.GaussianBlur(8.0))
    hole_f = np.maximum(np.asarray(hole, dtype=np.float32) / 255.0,
                        np.asarray(feather, dtype=np.float32) / 255.0 * 0.55)
    arr[:, :, 3] = np.clip(arr[:, :, 3] * (1.0 - hole_f), 0.0, 255.0)
    # 切口抛光斜边：玻璃被「挖穿」的那一圈是整块板最亮的地方 —— 厚玻璃的切面。
    # 这条亮边同时把窗口和底板分开，比单纯羽化更像一块被加工过的玻璃。
    hard = np.asarray(hole, dtype=np.float32) / 255.0
    band = np.asarray(hole.filter(ImageFilter.GaussianBlur(3.5)), dtype=np.float32) / 255.0
    rim = np.clip(band * 2.2 * (1.0 - hard), 0.0, 1.0)
    rim_k = (rim * 0.45)[:, :, None]
    rim_col = np.array([70.0, 190.0, 222.0], dtype=np.float32)
    arr[:, :, :3] = arr[:, :, :3] * (1.0 - rim_k) + rim_col * rim_k
    arr[:, :, 3] = np.clip(arr[:, :, 3] + rim * 34.0, 0.0, 255.0)
    im = Image.fromarray(arr.astype(np.uint8), 'RGBA')
    # 架构：T_HoloBg 就是「最下一层不透明深色玻璃底板」，中间按视口 inner 多边形
    # 挖出清晰的地图预览窗口（实时 3D 画面只从这里透出）。02/03 等模块直接坐在
    # 同一块底板上，不再需要单独的深色下垫片，也不各自铺底色。
    # 地图栏暗底面板 + 最左侧全息边线（参考图左侧竖向发光边 + 上下切角卡扣 + 节点菱形）。
    # 位置画在滚动列表外层（全局 x=14..398），卡片本体从 x=30 开始，互不遮挡。
    rail = Layer(w, h)
    panel_pts = [(14.0, 132.0), (22.0, 124.0), (398.0, 124.0),
                 (398.0, 1066.0), (22.0, 1066.0), (14.0, 1058.0)]
    rail.grad_poly(panel_pts, [(0.0, Q('#38081426')), (1.0, Q('#30050e1c'))],
                   yr=(124.0, 1066.0))
    rail.line([(22.0, 124.0), (398.0, 124.0), (398.0, 1066.0), (22.0, 1066.0)],
              Q('#2222d3ee'), 1.0)
    rx = 15.0
    rail_top, rail_bottom = 138.0, 1056.0
    rail.glow_line([(rx, rail_top + 12), (rx, rail_bottom - 12)], Q('#5522d3ee'), width=2.4, blur=4.5)
    rail.glow_line([(rx, rail_top), (rx, 368.0)], Q('#8a22d3ee'), width=2.4, blur=3.4)
    rail.line([(rx, rail_top), (rx, rail_bottom)], col(CYAN, 0.35), 1.0)
    rail.line([(rx, rail_top), (rx, 368.0)], Q('#e622d3ee'), 1.5)
    rail.line([(rx + 5.0, rail_top + 16.0), (rx + 5.0, rail_bottom - 16.0)], Q('#2a2dd4bf'), 1.0)
    rail.line([(rx, rail_top), (rx + 13.0, rail_top), (rx + 13.0, rail_top + 11.0)], Q('#cc22d3ee'), 1.4)
    rail.line([(rx, rail_bottom), (rx + 13.0, rail_bottom), (rx + 13.0, rail_bottom - 11.0)],
              Q('#9922d3ee'), 1.3)
    for yy, a in ((368.0, 0.85), (568.0, 0.45), (792.0, 0.45), (1016.0, 0.55)):
        rail.poly([(rx, yy - 4.0), (rx + 3.0, yy), (rx, yy + 4.0), (rx - 3.0, yy)], fill=col(CYAN, a))
    # 地图栏暗底面板 + 最左侧全息边线：按中心清晰 / 外缘渐隐场衰减
    # （暗底用 panel 曲线，发光边线与卡扣用 decor 曲线）。
    im.alpha_composite(apply_region_fade(rail.finish(), 0, 0, arc=False, mode='blend'))
    save('T_HoloBg', im)
    add_region('Bg', 0, 0, w, h, 'T_HoloBg')

# =============== 1. header ===============
def _rounded_trapezoid_pts(x, y, w, h, inset, r=12.0, seg=8):
    """Top-flush inverted trapezoid with circularly filleted bottom corners.

    Returns (closed_poly, u_border_pts) where u_border_pts traces only the left
    flank, rounded bottom edge and right flank (skipping the flush y=0 top).
    """
    p_tl = (x, y)
    p_tr = (x + w, y)
    p_br = (x + w - inset, y + h)
    p_bl = (x + inset, y + h)

    # Bottom-left corner fillet: incoming along left flank, outgoing rightward
    flank_len = math.hypot(inset, h)
    ux, uy = inset / flank_len, h / flank_len        # unit downward along left flank
    # Interior angle at p_bl between (-u) and (+1, 0)
    cos_a = -ux
    half_a = 0.5 * math.acos(max(-1.0, min(1.0, cos_a)))
    d = min(r / max(1e-4, math.tan(half_a)), flank_len * 0.4, (w - 2 * inset) * 0.25)
    rr = d * math.tan(half_a)

    # Bottom-left arc: tangent on flank t1 -> tangent on bottom t2
    bl_t1 = (p_bl[0] - ux * d, p_bl[1] - uy * d)
    bl_t2 = (p_bl[0] + d, p_bl[1])
    bl_c = (bl_t2[0], p_bl[1] - rr)
    a0 = math.atan2(bl_t1[1] - bl_c[1], bl_t1[0] - bl_c[0])
    a1 = math.pi * 0.5
    if a1 < a0:
        a1 += 2.0 * math.pi
    # Take the shorter arc (downward from flank tangent to bottom tangent)
    da = a1 - a0
    if da > math.pi:
        da -= 2.0 * math.pi
    bl_arc = [(bl_c[0] + rr * math.cos(a0 + da * k / seg),
               bl_c[1] + rr * math.sin(a0 + da * k / seg)) for k in range(seg + 1)]

    # Bottom-right arc: mirror across x + w/2
    cx = x + w * 0.5
    br_arc = [(2.0 * cx - px, py) for (px, py) in reversed(bl_arc)]

    u_pts = [p_tl] + bl_arc + br_arc + [p_tr]
    poly = [p_tr, p_tl] + bl_arc + br_arc
    return poly, u_pts


def gen_header():
    """Panoramic arched cockpit top bar (1920x86, flush y=0).

    Follows the wrap-around canopy silhouette from reference_concept.jpg:
    - Center flush inverted trapezoid (rounded bottom corners + center cyan flare)
    - Symmetric curved left/right wing visors with dark bezel, twin guide rails
      and segmented glowing cyan light bars sweeping down toward the center
    - Left 3 tabs (+5 deg) and right 2 buttons (-5 deg) symmetrically tilted
      along the canopy slope; all 9 header text entries stay at indices T000..T008.
    """
    w, h = 1920, 86
    RX, RY = 0, 0
    CX = w * 0.5
    L = Layer(w, h)

    tilt = HEADER_TILT
    rad = math.radians(tilt)
    ct, st = math.cos(rad), math.sin(rad)

    # ---- 1) 左右弧形翼展檐带 + 双导轨 + 分段发光灯带 ------------------------
    # d = |x - CX|，从梯形腰部 d=286 一直扫到屏幕左右边缘 d=960，向中央下沉收拢。
    def wing_y(d):
        s = max(0.0, d - 286.0)
        return 48.0 - 0.090 * s + 0.000018 * s * s

    def wing_curve(side, d0, d1, dy=0.0, n=28):
        return [(CX + side * (d0 + (d1 - d0) * k / n),
                 wing_y(d0 + (d1 - d0) * k / n) + dy) for k in range(n + 1)]

    for side in (-1.0, 1.0):
        bot_pts = wing_curve(side, 286.0, 960.0, dy=6.5, n=36)
        bezel_poly = [(CX + side * 286.0, 0.0), (CX + side * 960.0, 0.0)] + list(reversed(bot_pts))
        L.grad_poly(bezel_poly, [(0.0, Q('#cc040c18')), (0.65, Q('#d408182a')), (1.0, Q('#dc0a2036'))],
                    yr=(0.0, 56.0))
        # 导光槽暗带（两条细轨之间压深一点，衬出青色灯条）
        ch_top = wing_curve(side, 286.0, 890.0, dy=-5.0, n=32)
        ch_bot = wing_curve(side, 286.0, 890.0, dy=5.5, n=32)
        L.poly(ch_top + list(reversed(ch_bot)), fill=Q('#80030914'))
        # 上下双细轨
        L.line(wing_curve(side, 286.0, 860.0, dy=-5.0, n=32), Q('#4222d3ee'), 1.0)
        lo_rail = wing_curve(side, 286.0, 955.0, dy=6.0, n=36)
        L.glow_line(lo_rail, Q('#3c22d3ee'), width=2.4, blur=2.8)
        L.line(lo_rail, Q('#7a22d3ee'), 1.2)
        # 分段青色发光灯条（近中短段 + 主亮灯条 + 外侧短段 + 远端微光点缀）
        seg_in = wing_curve(side, 316.0, 366.0, dy=0.2, n=10)
        L.glow_line(seg_in, Q('#8822d3ee'), width=3.8, blur=3.0)
        L.line(seg_in, Q('#d484f2ff'), 2.0)

        seg_main = wing_curve(side, 384.0, 534.0, dy=0.2, n=18)
        L.glow_line(seg_main, Q('#8822d3ee'), width=6.5, blur=4.8)
        L.line(seg_main, Q('#e622d3ee'), 3.2)
        seg_core = wing_curve(side, 396.0, 522.0, dy=0.2, n=14)
        L.line(seg_core, Q('#f2d8fcff'), 1.6)

        seg_out = wing_curve(side, 552.0, 602.0, dy=0.2, n=10)
        L.glow_line(seg_out, Q('#5422d3ee'), width=2.8, blur=2.4)
        L.line(seg_out, Q('#9622d3ee'), 1.6)

        seg_far = wing_curve(side, 624.0, 668.0, dy=0.2, n=8)
        L.line(seg_far, Q('#4422d3ee'), 1.2)

    # ---- 2) 顶栏左上角：三枚对称倾斜页签（+5° 沿左翼下沉） ----------------
    # 边框、底划线、点击热区与文字共用同一中心 (cx, cy) 与 +5° 倾角；
    # 边框由座舱运行时 SHoloTabArt 绘制，文字沿用 T000..T002 索引契约。
    tab_anchor_x, tab_anchor_y = 32.0, 32.0
    tab_h, frame_h = 38.0, 34.0
    s_cursor = 0.0
    tab_layout = []
    for i, name in enumerate(TAB_NAMES):
        tw2 = measure(name, H2, True)
        tw_slot = tw2 + 18.0
        fw = tw_slot - 4.0
        s_mid = s_cursor + tw_slot * 0.5
        tcx = tab_anchor_x + s_mid * ct
        tcy = tab_anchor_y + s_mid * st
        TABS.append((name, tcx - fw * 0.5, tw2))
        tab_layout.append((name, tcx, tcy, tw_slot, fw))
        # 点击热区（未旋转的槽位矩形，中心落在 tcx,tcy；C++ 侧挂 +5° RenderTransform）
        hs('HoloTab%d' % i, RX, RY, tcx - tw_slot * 0.5, tcy - tab_h * 0.5, tw_slot, tab_h)
        # 运行时边框盒（内缩 2px，相邻两框沿斜轴留 4px 缝）
        hs('HoloTabFrame%d' % i, RX, RY, tcx - fw * 0.5, tcy - frame_h * 0.5, fw, frame_h)
        # 激活底划线：贴在旋转后的边框底边（局部中心 offset (0, +frame_h/2 - 1)）
        dy_u = frame_h * 0.5 - 1.0
        ucx = tcx - dy_u * st
        ucy = tcy + dy_u * ct
        hs('HoloTabUnderline%d' % i, RX, RY, ucx - fw * 0.5, ucy - 1.0, fw, 2.0)
        # 烘焙页签深色磨砂玻璃底板在 T_HoloHeader 中（位于 T000..T002 文字下方，
        # 4× 超采样抗锯齿，保证亮色 3D 背景下文字也有高对比度；上方 SHoloTabArt 只画
        # 交互态亮青边框与抗锯齿发光底边，不遮挡文字）。
        tx0, ty0 = tcx - fw * 0.5, tcy - frame_h * 0.5
        tpts = rot_pts(rounded_rect_pts(tx0, ty0, fw, frame_h, 3.0), tcx, tcy, tilt)
        L.glow_poly(tpts, Q('#4822d3ee'), width=1.8, blur=3.2)
        L.grad_poly(tpts, [(0.0, Q('#ea0c2238')), (0.55, Q('#ee091a2d')), (1.0, Q('#f2061322'))],
                    yr=(float(ty0 - 10.0), float(ty0 + frame_h + 10.0)))
        L.poly(tpts, outline=Q('#a63f7d9c'), width=1.2)
        L.line(rot_pts([(tx0 + 4.0, ty0 + 1.2), (tx0 + fw - 4.0, ty0 + 1.2)], tcx, tcy, tilt),
               Q('#68b8ecff'), 0.9)
        s_cursor += tw_slot

    # T000..T002：三枚页签文字（居中在各自框内，旋转 +5° 与边框严丝合缝）
    for i, (name, tcx, tcy, _tw_slot, fw) in enumerate(tab_layout):
        add_text('Header', name, tcx - fw * 0.5, tcy, H2, H1C if i == 0 else B2C,
                 bold=(i == 0), align='C', w=fw)
        TEXTS[-1]['rot'] = round(tilt, 2)
    # T003：保留索引契约，隐藏
    sw = measure('场景配置器 · 运行中', C) + 24
    add_text('Header', '场景配置器 · 运行中', 240, 27, C, TEAL, align='C', w=sw, hidden=True)

    # ---- 3) 中央贴顶大斜角圆底梯形（压在左右翼展内端之上） ------------------
    bw, bh, inset = 644.0, 66.0, 48.0
    bx = CX - bw * 0.5
    trap_poly, trap_u = _rounded_trapezoid_pts(bx, 0.0, bw, bh, inset, r=12.0, seg=8)
    L.glow_poly(trap_poly, Q('#5822d3ee'), width=3.4, blur=5.0)
    L.grad_poly(trap_poly, [(0.0, Q('#eb0b1e34')), (0.55, Q('#ef071628')), (1.0, Q('#f4040c18'))],
                yr=(0.0, bh))
    # 梯形底部微青泛光（与参考图底部居中亮芒呼应）
    L.glow_line([(CX - 150.0, bh - 2.0), (CX + 150.0, bh - 2.0)], Q('#4822d3ee'), width=5.0, blur=7.0)
    L.line(trap_u, Q('#b422d3ee'), 1.4)
    # 底边居中强青白亮芒（平滑余弦衰减，无硬接缝）
    L.glow_line([(CX - 180.0, bh - 0.5), (CX + 180.0, bh - 0.5)], Q('#8022d3ee'), width=3.8, blur=5.5)
    L.glow_line([(CX - 110.0, bh - 0.5), (CX + 110.0, bh - 0.5)], Q('#b860e8ff'), width=2.4, blur=3.2)
    flare_n = 48
    flare_half = 175.0
    for k in range(flare_n):
        t0 = -1.0 + 2.0 * k / flare_n
        t1 = -1.0 + 2.0 * (k + 1) / flare_n
        tm = 0.5 * (t0 + t1)
        w_f = 0.5 * (1.0 + math.cos(math.pi * tm))          # 0 at ends -> 1 at center
        w_core = w_f ** 2.2
        r_c = int(round(34 + (248 - 34) * w_core))
        g_c = int(round(211 + (255 - 211) * w_core))
        b_c = int(round(238 + (255 - 238) * w_core))
        a_c = int(round(240 * (w_f ** 0.85)))
        if a_c > 4:
            L.line([(CX + t0 * flare_half, bh - 0.5), (CX + t1 * flare_half, bh - 0.5)],
                   (r_c, g_c, b_c, a_c), 1.3 + 0.7 * w_core)

    # T004..T005：中央主标题（专属 Display + 冰白金属材质）与等宽状态行；T006 保留契约隐藏
    tw_center = bw - 2.0 * inset - 8.0
    add_text('Header', 'CARLA 自动驾驶云端仿真测试中心', CX - tw_center * 0.5, 24.0,
             H1, H1C, bold=True, align='C', w=tw_center, font='display', mat='metallic')
    TEXTS[-1]['ls'] = 1.2
    add_text('Header', '● 后端 — · 会话 — · 同步模式 —', CX - tw_center * 0.5, 49.0,
             C, B2C, mono=True, align='C', w=tw_center)
    add_text('Header', '● 后端目录实时同步', 380, 27, C, CC, mono=True, hidden=True)

    # ---- 4) 右侧两枚按钮（-5° 沿右翼向上抬起，与左侧三页签镜像对称） --------
    w2 = measure('进入 CARLA 世界 →', H3, True, display=True) + 46.0
    h2 = 42.0
    w1 = measure('载入预设', B1, True) + 38.0
    h1 = 32.0
    cx2, cy2 = w - w2 * 0.5 - 22.0, 39.0
    btn_gap = 14.0
    dist_btn = w2 * 0.5 + btn_gap + w1 * 0.5
    cx1 = cx2 - dist_btn * ct
    cy1 = cy2 + dist_btn * st
    x1, y1 = cx1 - w1 * 0.5, cy1 - h1 * 0.5
    x2, y2 = cx2 - w2 * 0.5, cy2 - h2 * 0.5
    para_button(L, x1, y1, w1, h1, False, angle=-tilt)
    para_button(L, x2, y2, w2, h2, True, angle=-tilt)
    # T007..T008：按钮文字旋转 -5° 与按钮框同心对齐（纯白加粗，确保高对比显眼）
    add_text('Header', '载入预设', x1, cy1, B1, H1C, bold=True, align='C', w=w1)
    TEXTS[-1]['rot'] = round(-tilt, 2)
    add_text('Header', '进入 CARLA 世界 →', x2, cy2, H3, H1C, bold=True, align='C', w=w2, font='display')
    TEXTS[-1]['rot'] = round(-tilt, 2)
    hs('HeaderReload', RX, RY, x1, y1, w1, h1)
    hs('HeaderEnterWorld', RX, RY, x2, y2, w2, h2)
    save('T_HoloHeader', L.finish())
    add_region('Header', RX, RY, w, h, 'T_HoloHeader')

# =============== 2. left column ===============
def gen_left():
    """The left column is a scrollable list of map cards now.

    The cards are live widgets: the cockpit builds them in Slate and each one
    shows the level's own screenshot, so this texture is only the panel they
    sit on -- no title, no route strip, no search box, no card art.

    The text entries are still registered, in the same order and with the same
    values as before, because the 140 text blocks are an index contract
    (layout.json -> the UMG tree -> the C++). The 01 number and its Chinese
    title stay visible: every block in this cockpit is a numbered card, and
    the map column is no exception. What is hidden is the English line under
    them (section_title2 marks it itself), the old search box caption and the
    old card captions -- they would sit under the live cards.
    """
    w, h = 368, 972
    RX, RY = 30, 86
    L = Layer(w, h)
    # 方案 B：去掉左栏整列外框，只保留标题行、一条发光青绿细强调线，让下面的地图卡独立悬浮。
    title_start = len(TEXTS)
    section_title2(L, 4, 4, '01', '地图卡片', 'Left', 'MAP CARDS')
    L.glow_line([(4, 40), (220, 40)], Q('#5522d3ee'), width=1.8, blur=2.5)
    L.line([(4, 40), (230, 40)], Q('#9922d3ee'), 1.2)
    L.line([(230, 40), (354, 40)], Q('#2822d3ee'), 1.0)
    keep_visible = {title_start, title_start + 1}

    # the search box's caption (the box itself is gone)
    add_text('Left', '搜索地图 / 标签...', 38, 142, B2, CC)

    # ---- the old big card: captions only ----
    cx0, cy0, cw, ch = 10, 164, 382, 400
    ix, iy, iw = cx0 + 7, cy0 + 7, cw - 14
    add_text('Left', 'Town10HD - 城市环线测试区', ix, iy + 11, H3, H3C, bold=True)
    aw = measure('ACTIVE', B2) + 20
    add_text('Left', 'ACTIVE', ix + iw - aw, iy + 10, B2, H1C, align='C', w=aw)
    gy, gh = iy + 30, 290
    ra = gy + gh + 4
    add_text('Left', '20/30 复杂路口 · 108 车道', ix, ra + 11, B2, B2C)
    # the 2D/3D toggle's two labels (the toggle itself is gone)
    add_text('Left', '2D', ix + iw - 71, ra + 11, B2, B2C, align='C', w=35)
    add_text('Left', '3D', ix + iw - 36, ra + 11, B2, H1C, bold=True, align='C', w=35)
    rb = ra + 26
    add_text('Left', '122 条道路 · 20 个复杂路口 · 108 个车道', ix, rb + 8, C, CC)
    rc = rb + 18
    m1 = add_text('Left', '◎ 高精路网', ix, rc + 8, C, TEAL)
    add_text('Left', '◎ 自动避障', ix + m1 + 12, rc + 8, C, TEAL)

    # ---- the old small cards: captions only ----
    names = ['Town01', 'Town04', 'Town07']
    lw = measure('LIDAR SCAN', C, mono=True) + 20
    for i, nm in enumerate(names):
        y0 = 574 + i * 140
        add_text('Left', nm, 18, y0 + 26, H3, H3C, bold=True, mono=True)
        add_text('Left', '★★★★★', 18, y0 + 50, B2, AMBER)
        add_text('Left', 'LIDAR SCAN', 382 - 14 - lw, y0 + 98, C, B2C, mono=True, align='C', w=lw)

    # 左栏的旧文本里，01 编号与中文标题要留着 —— 每个功能都是一张带编号的卡片，
    # 地图这张也得有编号和标题；标题下的英文副标题由 section_title2 自己标了
    # hidden。其余的（搜索框说明、旧卡片说明）已经被可滚动的地图卡片列表取代，
    # 全部标记 hidden：登记必须留着（140 条文本是索引契约），但它们一个都不该
    # 出现在画面上。C++ 里那段 SetVisible(11..29,false) 是同一件事的运行时兜底，
    # 两者同源。
    for i, item in enumerate(TEXTS):
        if item['r'] == 'Left' and i not in keep_visible:
            item['hidden'] = True

    save('T_HoloLeft', L.finish())
    add_region('Left', RX, RY, w, h, 'T_HoloLeft')


def gen_cards():
    """The frames of the map cards (parallel sheared hologram plates).

    All cards share one identical parallelogram silhouette: vertical left and
    right edges of equal height, with both horizontal edges rising gently to
    the right (shared shear, ~1.75 deg).  Because every card is the same
    shape and stacked straight down, the gap between any two neighbouring
    cards is parallel along its whole width -- no wedge / zigzag gaps.
    Asymmetric chamfered corners, cyan double rim, outer bloom, thickness
    strips and corner clamps keep the floating hologram character.
    """
    w, h = 652, 416   # 2x of the 326x208 card canvas in design space
    k = 20.0 / 652.0  # shared shear: 10 design px rise over the card width

    def edge_pt(x, is_top, off=0.0):
        base = 20.0 - k * x if is_top else 416.0 - k * x
        return (x, base + (off if is_top else -off))

    def plate_points(x0, x1, off, cut_tl, cut_tr, cut_br, cut_bl):
        inv = 1.0 / math.sqrt(1.0 + k * k)
        ux, uy = inv, -k * inv
        ytl, ybl = edge_pt(x0, True, off)[1], edge_pt(x0, False, off)[1]
        ytr, ybr = edge_pt(x1, True, off)[1], edge_pt(x1, False, off)[1]
        return [
            (x0 + ux * cut_tl, ytl + uy * cut_tl),
            (x1 - ux * cut_tr, ytr - uy * cut_tr),
            (x1, ytr + cut_tr),
            (x1, ybr - cut_br),
            (x1 - ux * cut_br, ybr - uy * cut_br),
            (x0 + ux * cut_bl, ybl + uy * cut_bl),
            (x0, ybl - cut_bl),
            (x0, ytl + cut_tl),
        ]

    for name, active in (('T_MapCardIdle', False), ('T_MapCardActive', True)):
        L = Layer(w, h)
        outer = plate_points(4.0, w - 4.0, 0.0, 24.0, 10.0, 24.0, 10.0)
        inner = plate_points(12.0, w - 12.0, 4.0, 16.0, 6.0, 16.0, 6.0)
        inv = 1.0 / math.sqrt(1.0 + k * k)
        ux, uy = inv, -k * inv
        tl0 = (6.0, edge_pt(6.0, True, 1.0)[1] + 46.0)
        tl_path = [
            tl0,
            (6.0, edge_pt(6.0, True, 1.0)[1] + 24.0),
            (6.0 + ux * 24.0, edge_pt(6.0, True, 1.0)[1] + uy * 24.0),
            (6.0 + ux * 24.0 + 32.0, edge_pt(6.0 + ux * 24.0 + 32.0, True, 1.0)[1]),
        ]
        br0 = (w - 6.0, edge_pt(w - 6.0, False, 1.0)[1] - 46.0)
        br_path = [
            br0,
            (w - 6.0, edge_pt(w - 6.0, False, 1.0)[1] - 24.0),
            (w - 6.0 - ux * 24.0, edge_pt(w - 6.0, False, 1.0)[1] + uy * 24.0),
            (w - 6.0 - ux * 24.0 - 32.0,
             edge_pt(w - 6.0 - ux * 24.0 - 32.0, False, 1.0)[1]),
        ]
        # 厚度侧边（右缘玻璃切面 + 下缘厚度条）先画，后面的描边压在最上层，
        # 避免暗色侧面盖住底边/右边描边造成断断续续的观感。厚度条在切角起点
        # 处收住，不越过右下切角（之前越界会在拐角处留下毛糙的暗刺）。
        ytre = edge_pt(w - 4.0, True, 0.0)[1]
        ybre = edge_pt(w - 4.0, False, 0.0)[1]
        y_end_r = ybre - 24.0
        x_end_b = (w - 4.0) - 24.0 * ux - 2.0
        rf = [(w - 4.0, ytre + 12.0), (w - 1.4, ytre + 13.0),
              (w - 1.4, y_end_r), (w - 4.0, y_end_r)]
        L.poly(rf, fill=Q('#e6030a14'), outline=None)
        bf = [edge_pt(22.0, False, 0.0), edge_pt(x_end_b, False, 0.0),
              edge_pt(x_end_b, False, -2.8), edge_pt(22.0, False, -2.8)]
        L.poly(bf, fill=Q('#dc040d1b'), outline=None)
        if active:
            L.glow_poly(outer, Q('#b038e8ff'), width=5.0, blur=3.2)
            L.grad_poly(outer, [(0.0, Q('#e80a223a')), (0.5, Q('#ee061426')), (1.0, Q('#f0040d1a'))],
                        yr=(4.0, float(h - 4.0)))
            L.poly(outer, outline=Q('#f522d3ee'), width=3.6)
            L.poly(inner, outline=Q('#b62dd4bf'), width=1.5)
            L.line([(36.0, edge_pt(36.0, True, 2.0)[1]), (w - 36.0, edge_pt(w - 36.0, True, 2.0)[1])],
                   Q('#ffb4f5ff'), 1.6)
            L.glow_line(tl_path, Q('#d022d3ee'), width=4.6, blur=2.6)
            L.line(tl_path, Q('#ffffffff'), 2.6)
            L.glow_line(br_path, Q('#d02dd4bf'), width=4.6, blur=2.6)
            L.line(br_path, Q('#e0e8fbff'), 2.6)
        else:
            L.glow_poly(outer, Q('#7022d3ee'), width=4.0, blur=4.2)
            L.glow_poly(outer, Q('#8a22d3ee'), width=3.0, blur=2.0)
            L.grad_poly(outer, [(0.0, Q('#e0071528')), (1.0, Q('#e604101e'))],
                        yr=(4.0, float(h - 4.0)))
            # Idle rim: 3.2px at 2x (1.6px design) + brighter cyan/teal so the
            # sloped edges do not break into dashes after engine scaling.
            L.poly(outer, outline=Q('#e222d3ee'), width=3.2)
            L.poly(inner, outline=Q('#702dd4bf'), width=1.8)
            L.line([(32.0, edge_pt(32.0, True, 2.0)[1]), (w - 36.0, edge_pt(w - 36.0, True, 2.0)[1])],
                   Q('#6a22d3ee'), 1.8)
            L.line(tl_path, Q('#b022d3ee'), 2.4)
            L.line(br_path, Q('#b02dd4bf'), 2.4)
        L.line([(w - 1.6, ytre + 13.0), (w - 1.6, y_end_r)],
               Q('#6a22d3ee') if active else Q('#4a22d3ee'), 1.2)
        L.line([edge_pt(22.0, False, -2.6), edge_pt(x_end_b, False, -2.6)],
               Q('#7a2dd4bf') if active else Q('#4a2dd4bf'), 1.2)
        # 左栏卡片按中心清晰 / 外缘渐隐：外缘（屏幕左侧）最低，靠视口内缘最清晰。
        save(name, apply_card_fade(L.finish(), 'active' if active else 'idle'))


def _perspective_coeffs(dst_pts, src_pts):
    """Homography for PIL Image.transform(PERSPECTIVE) (dst -> src)."""
    matrix = []
    rhs = []
    for (x, y), (u, v) in zip(dst_pts, src_pts):
        matrix.append([x, y, 1.0, 0.0, 0.0, 0.0, -u * x, -u * y])
        rhs.append(u)
        matrix.append([0.0, 0.0, 0.0, x, y, 1.0, -v * x, -v * y])
        rhs.append(v)
    return tuple(np.linalg.solve(np.float64(matrix), np.float64(rhs)))


def gen_card_shots():
    """Scheme A full-bleed perspective-warped map shots with bottom glass scrim.

    Preserves the card's exact irregular sheared chamfered octagon (652x416,
    shear k=20/652): the aerial render fills 100% of the inner bevelled cavity
    (no abrupt black bottom strip), clipped cleanly at 4x supersampling, with a
    silky transparent-to-deep-glass bottom scrim aligned to the card's slope so
    floating title/subtitle text reads effortlessly.
    """
    out_dir = os.path.join(ROOT, 'card_shots')
    os.makedirs(out_dir, exist_ok=True)
    w, h = 652, 416
    k = 20.0 / 652.0
    inv = 1.0 / math.sqrt(1.0 + k * k)
    ux, uy = inv, -k * inv

    def edge_pt(x, is_top, off=0.0):
        base = 20.0 - k * x if is_top else 416.0 - k * x
        return (x, base + (off if is_top else -off))

    # Full-bleed warp quad matching the inner bevel cavity (x 14..638)
    dst = [
        edge_pt(14.0, True, 6.0),
        edge_pt(w - 14.0, True, 6.0),
        edge_pt(w - 14.0, False, 6.0),
        edge_pt(14.0, False, 6.0),
    ]

    # Exact 8-point irregular chamfered inner clip mask (4x supersampled AA)
    x0, x1, off = 14.0, w - 14.0, 6.0
    cut_tl, cut_tr, cut_br, cut_bl = 15.0, 5.5, 15.0, 5.5
    ytl, ybl = edge_pt(x0, True, off)[1], edge_pt(x0, False, off)[1]
    ytr, ybr = edge_pt(x1, True, off)[1], edge_pt(x1, False, off)[1]
    clip_pts = [
        (x0 + ux * cut_tl, ytl + uy * cut_tl),
        (x1 - ux * cut_tr, ytr - uy * cut_tr),
        (x1, ytr + cut_tr),
        (x1, ybr - cut_br),
        (x1 - ux * cut_br, ybr - uy * cut_br),
        (x0 + ux * cut_bl, ybl + uy * cut_bl),
        (x0, ybl - cut_bl),
        (x0, ytl + cut_tl),
    ]
    ms = 4
    m_hi = Image.new('L', (w * ms, h * ms), 0)
    ImageDraw.Draw(m_hi).polygon([(px * ms, py * ms) for (px, py) in clip_pts], fill=255)
    clip_mask = np.asarray(m_hi.resize((w, h), Image.LANCZOS), dtype=np.float32) / 255.0

    # Precompute Scheme A + Scheme E hybrid bottom holographic scanline veil:
    # - Starts at the sloped inner bottom edge (d_in = 0) and fades smoothly upward
    #   to 0% at veil_h = 188px (48.9% of the 384px inner height — strictly < 50%,
    #   comfortably past the map title + subtitle height ~86px).
    # - Reproduces Scheme E's moody dark cyan-teal holographic veil + crisp slope-aligned
    #   horizontal scanlines sized to survive 1600x900 / 1080p bilinear sampling,
    #   leaving the upper >51% of the aerial map completely crisp & unobstructed.
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    y_top_in = (20.0 - k * xx) + off
    y_bot_in = (416.0 - k * xx) - off
    d_in = y_bot_in - yy                   # distance above sloped inner bottom edge
    d_top = yy - y_top_in                  # distance below sloped inner top edge
    veil_h = 188.0                         # 188 / 384 = 48.9% (< half height, > title top)
    u = np.clip(d_in / veil_h, 0.0, 1.0)
    # C1-smooth bottom-to-top opacity falloff with fuller text-band coverage:
    # 1.00 at bottom -> ~0.94 at subtitle -> ~0.73 at title top -> 0.00 at 48.9%
    veil_w = (0.5 * (1.0 + np.cos(np.pi * u))) ** 0.72
    # Deep-navy text legibility darkening behind the title/subtitle band
    deep_w = (np.clip(1.0 - u / 0.80, 0.0, 1.0) ** 1.40) * 0.52

    # Crisp slope-aligned horizontal scanlines (period = 9px at 2x = 4.5 design px,
    # cleanly visible after engine downscaling without moire)
    scan_wave = np.cos(2.0 * np.pi * d_in / 9.0)
    scan_bright = np.clip((scan_wave - 0.20) / 0.80, 0.0, 1.0)
    scan_trough = 1.0 - 0.34 * (1.0 - scan_bright)
    scan_fade = veil_w ** 1.15

    # Subtle top-right dark halo so the floating ACTIVE badge stays crisp over bright roofs
    tr_x = np.clip((xx - 410.0) / 170.0, 0.0, 1.0)
    tr_y = np.clip((88.0 - d_top) / 88.0, 0.0, 1.0)
    tr_halo = 0.42 * (tr_x ** 1.4) * (tr_y ** 1.4)

    for map_id in ('Town10HD', 'Town01', 'Town02', 'Town04', 'Town06', 'Town07'):
        raw = os.path.join(ROOT, 'shots', 'T_Map_%s.png' % map_id)
        if not os.path.isfile(raw):
            print('card shot skip (missing raw):', map_id)
            continue
        shot = Image.open(raw).convert('RGBA')
        sw, sh = shot.size
        src = [(0.0, 0.0), (float(sw), 0.0), (float(sw), float(sh)), (0.0, float(sh))]
        coeffs = _perspective_coeffs(dst, src)
        warped = shot.transform((w, h), Image.PERSPECTIVE, coeffs, Image.BICUBIC,
                                fillcolor=(0, 0, 0, 0))
        arr = np.asarray(warped, dtype=np.float32)
        orig_rgb = arr[:, :, :3]

        # Synthesize Scheme E moody dark-cyan holographic veil from map luminance
        lum = (0.299 * orig_rgb[:, :, 0]
               + 0.587 * orig_rgb[:, :, 1]
               + 0.114 * orig_rgb[:, :, 2])
        lum_c = np.clip((lum - 128.0) * 1.18 + 128.0, 0.0, 255.0) * 0.38
        holo_rgb = np.empty_like(orig_rgb)
        holo_rgb[:, :, 0] = 4.0 + lum_c * 0.18
        holo_rgb[:, :, 1] = 24.0 + lum_c * 0.72
        holo_rgb[:, :, 2] = 38.0 + lum_c * 0.86
        # Deepen lower text band toward #030D1B so white/cyan titles pop cleanly
        dw = deep_w[:, :, None]
        holo_rgb[:, :, 0] = holo_rgb[:, :, 0] * (1.0 - dw[:, :, 0]) + 3.0 * dw[:, :, 0]
        holo_rgb[:, :, 1] = holo_rgb[:, :, 1] * (1.0 - dw[:, :, 0]) + 13.0 * dw[:, :, 0]
        holo_rgb[:, :, 2] = holo_rgb[:, :, 2] * (1.0 - dw[:, :, 0]) + 27.0 * dw[:, :, 0]
        # Apply Scheme E horizontal scanlines (dark trough + unmistakable cyan sheen)
        holo_rgb *= scan_trough[:, :, None]
        cyan_sheen = (0.125 * scan_bright * scan_fade)
        holo_rgb[:, :, 0] += 34.0 * cyan_sheen
        holo_rgb[:, :, 1] += 211.0 * cyan_sheen
        holo_rgb[:, :, 2] += 238.0 * cyan_sheen

        # Composite bottom-to-top fading holo veil over full-color map
        va = veil_w[:, :, None]
        blended = orig_rgb * (1.0 - va) + holo_rgb * va
        # Top-right badge halo
        ha = tr_halo[:, :, None]
        blended[:, :, 0] = blended[:, :, 0] * (1.0 - ha[:, :, 0]) + 4.0 * ha[:, :, 0]
        blended[:, :, 1] = blended[:, :, 1] * (1.0 - ha[:, :, 0]) + 15.0 * ha[:, :, 0]
        blended[:, :, 2] = blended[:, :, 2] * (1.0 - ha[:, :, 0]) + 28.0 * ha[:, :, 0]

        arr[:, :, :3] = np.clip(blended, 0.0, 255.0)
        # Clip cleanly to the 8-point chamfered irregular card cavity
        arr[:, :, 3] = np.clip(arr[:, :, 3] * clip_mask, 0.0, 255.0)
        warped = Image.fromarray(arr.astype(np.uint8), 'RGBA')
        warped = apply_card_fade(warped, 'shot')
        warp_path = os.path.join(out_dir, 'T_Map_%s.png' % map_id)
        warped.save(warp_path)
        print('card shot', map_id, warped.size)


def gen_viewport():
    # 视口比原来矮 38px：地图预览让出空间，车辆卡才有地方挂一整档标题带
    # （运营方的要求：车辆卡的标题要和其它卡片标题同样大小）。
    w, h = VIEW_W, VIEW_H
    RX, RY = VIEW_RX, VIEW_RY
    base = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    L = Layer(w, h)
    outer, inner = view_body_polys()
    # 左右直边 + 上下内凹弧线的双线全息框：左右严格垂直直线（x=2/1010），
    # 上下两边从两角向中央标题槽 / 02 梯形平缓内凹（参考图轮廓），四角 45° 切角；
    # 与 T_HoloBg 的开洞（inner 多边形）完全同源。
    # L0 远外发光 / L1 近外发光
    L.glow_poly(outer, Q('#1222d3ee'), width=8.0, blur=7.0)
    L.glow_poly(outer, Q('#2e22d3ee'), width=4.0, blur=4.0)
    # L2 顶部标题条 + 底部 02 梯形玻璃底
    title_plate = [(280.0, 0.0), (732.0, 0.0), (716.0, 20.0), (296.0, 20.0)]
    L.grad_poly(title_plate, [(0.0, Q('#f00a1a2c')), (1.0, Q('#e6050e1c'))], yr=(0.0, 20.0))
    trap = view_trap_poly()
    L.grad_poly(trap, [(0.0, Q('#e60a182a')), (1.0, Q('#f0040b16'))], yr=(TRAP_TOP_Y, TRAP_BOTTOM_Y))
    # L3 外层主描边 / L4 内层细描边
    L.poly(outer, outline=Q('#e622d3ee'), width=2.0)
    L.poly(inner, outline=Q('#4d2dd4bf'), width=1.2)
    # L6 底部梯形顶部分隔线（清晰分隔 3D 视口与 02 标题底板）+ 标题条底边高光
    L.line([(324.0, TRAP_TOP_Y), (688.0, TRAP_TOP_Y)], Q('#4722d3ee'), 1.0)
    L.glow_line([(296.0, 20.0), (716.0, 20.0)], Q('#6622d3ee'), width=1.6, blur=2.0)
    L.line([(296.0, 20.0), (716.0, 20.0)], Q('#d922d3ee'), 1.4)
    # 顶部凹槽内嵌的英文视口铭牌（参考图：3D HOLOGRAPHIC DIGITAL TWIN SIMULATION VIEWPORT）
    bake_tracked_text(L, '3D HOLOGRAPHIC DIGITAL TWIN SIMULATION VIEWPORT', 506.0, 10.0, 10,
                      Q('#eb22d3ee'), tracking=1.15, shadow=True)
    # L5 四角 L 形加粗卡扣：沿上下弧线贴合（直臂 36px + 20px 斜切 + 直臂 36px）
    _t58 = (58.0 - 22.0) / 968.0
    _t954 = 1.0 - _t58
    bracket_paths = [
        [(2.0, 58.0), (2.0, 22.0)] + [_view_top_pt(t) for t in np.linspace(0.0, _t58, 12)],
        [_view_top_pt(t) for t in np.linspace(_t954, 1.0, 12)] + [(1010.0, 22.0), (1010.0, 58.0)],
        [(1010.0, 540.0), (1010.0, 578.0)] + [_view_bottom_pt(t) for t in np.linspace(1.0, _t954, 12)],
        [_view_bottom_pt(t) for t in np.linspace(_t58, 0.0, 12)] + [(2.0, 578.0), (2.0, 540.0)],
    ]
    for path in bracket_paths:
        path = [(float(x), float(y)) for x, y in path]
        L.glow_line(path, Q('#b067e8f9'), width=4.4, blur=3.0)
        L.line(path, Q('#ff67e8f9'), 2.6)
        L.line(path, Q('#73b4f5ff'), 1.0)
    # 左右直边中段 y=264..334 的 2×70px 居中校准条（紧贴外缘，直边科技细节）
    for bx in (2.0, 1010.0):
        L.glow_line([(bx, 264.0), (bx, 334.0)], Q('#7322d3ee'), width=3.2, blur=3.2)
        L.line([(bx, 264.0), (bx, 334.0)], Q('#d080f2ff'), 2.0)
    # 「地图预览口」按用户要求移除，保留 T030 索引契约并标记 hidden=True。
    t = '地图预览口'
    tw = measure(t, H3, True) + 30
    add_text('Viewport', t, 16 + 15, 20, H3, H2C, bold=True, align='C', w=tw - 30, hidden=True)
    def row(y, items, x0=26, tag=None):
        x = x0; out = []
        for it in items:
            # A chip that is gone from the row: the text keeps its registration
            # (the 140 blocks are an index contract) but it is marked hidden,
            # so none of it reaches the screen and it takes no room.
            if isinstance(it, tuple) and len(it) == 3 and it[2] == 'hidden':
                add_text('Viewport', it[0], x, y + 13, B1, H2C, align='C', hidden=True)
                continue
            txt, kw = (it, {}) if isinstance(it, str) else it
            pw2 = measure(txt, B1) + 20
            c = pill(L, x, y, pw2, 26, **kw)
            add_text('Viewport', txt, x, y + 13, B1, c, align='C', w=pw2)
            out.append((x, pw2))
            x += pw2 + 6
        if tag:
            for i, nm in enumerate(tag):
                hs(nm, RX, RY, out[i][0], y, out[i][1], 26)
        return x
    # The four route chips share one deep background. The selected one used
    # to be the only chip with a pale cyan fill, and that fill was baked into
    # the first chip only -- so switching routes moved the bright label while
    # the pale background stayed behind, and white text on that pale fill was
    # hard to read. The selection is now drawn at runtime (a cyan frame and a
    # cyan bold label on the chosen chip), so every chip keeps the same deep
    # background and every label stays legible.
    row(38, ['▶ 城市环线 0.40 km', '干道直行 0.63 km', '跨图长途 0.75 km', '路口穿行 0.91 km'],
        tag=['RouteChip0', 'RouteChip1', 'RouteChip2', 'RouteChip3'])
    # The row keeps the route hint and the renderer chip. The racing width's
    # value chip and the two width-mode chips are gone: their registrations stay
    # (hidden) so the 140 text blocks keep their indices, and the renderer chip
    # offers only the two renderers the cockpit can paint. Both chips get the
    # same deep background for the same reason as the route chips above.
    row(69, ['◉ 路径提示 · 显示中', ('35', {}, 'hidden'),
             '渲染：赛车线', ('宽度：世界尺寸', {}, 'hidden'),
             ('宽度：按车道比例', {}, 'hidden')],
        tag=['RouteHint', 'RouteRenderer'])
    row(100, ['◎ 自定义 road / lane / s'])
    # 视口底部那组图例（可行驶道路 / 规划路线 / 主车 / 水域）和右下角的
    # 「视角：俯视 / 跟随 / 驾驶员」芯片都去掉了（运营方的要求）：它们压在
    # 3D 画面上，并不说明任何操作状态。登记保留（索引契约），只打 hidden。
    row(636, [('可行驶道路', {}, 'hidden'), ('规划路线', {}, 'hidden'),
              ('主车', {}, 'hidden'), ('水域', {}, 'hidden')])
    vt = '视角：俯视 / 跟随 / 驾驶员'
    vw = measure(vt, B1) + 20
    add_text('Viewport', vt, w - 16 - vw, 649, B1, H2C, align='C', w=vw, hidden=True)
    # FreeView = 芯片行下面、视口内凹内框以内的那条自由 3D 热带区。
    hs('FreeView', 0, 0, 452, 238, 964, 420)
    hs('StatusLine', 0, 0, 454, 218, 700, 18)
    base.alpha_composite(L.finish())
    save('T_HoloViewport', base)
    add_region('Viewport', RX, RY, w, h, 'T_HoloViewport')

# =============== 4. pedestal ===============
def gen_pedestal():
    # 进一步放大展台与车体（h=202, y=678..880，与下方 Weather y=902 保留 22px 呼吸间距），
    # 让车体相对扇形平台更饱满。
    w, h = 1012, 202
    RX, RY = 428, 678
    L = Layer(w, h)
    names = ['Tesla Model 3', 'Lincoln MKZ', 'Audi TT', 'Mercedes Coupé', 'Nissan Patrol', 'Dodge Charger', 'MINI Cooper', 'Kia Niro']
    PIC_H = 110.0

    # 真实 3D 圆环（16 等分取前侧 8 份）+ 俯仰 45° 透视投影：
    # A 面 = 圆环顶面（8 块透视扇形基地，铺满车辆）；
    # B 面 = 加厚后的外弧正立面（8 块各自按弧线切向倾斜的车名铭牌区）。
    R_in, R_out = 2.46, 2.84
    span_deg = 22.2
    yc, zc = 1.35, 4.18
    pitch_deg = 45.0
    fov = 1000.0
    thk = 0.072
    p_rad = math.radians(pitch_deg)

    def raw_proj(r, th_deg, y=0.0):
        th = math.radians(th_deg)
        X, Y, Z = r * math.sin(th), y, r * math.cos(th)
        dx, dy, dz = X, Y - yc, Z - zc
        cam_x = dx
        cam_y = dy * math.cos(p_rad) - dz * math.sin(p_rad)
        cam_z = -dy * math.sin(p_rad) - dz * math.cos(p_rad)
        return w * 0.5 + fov * cam_x / cam_z, -fov * cam_y / cam_z

    dy_off = (h - 4.0) - raw_proj(R_out, 0.0, -thk)[1]
    def P(r, th_deg, y=0.0):
        sx, sy = raw_proj(r, th_deg, y)
        return (sx, sy + dy_off)

    arc_ths = [-span_deg + 2.0 * span_deg * k / 64.0 for k in range(65)]
    ths = [-span_deg + 2.0 * span_deg * k / 8.0 for k in range(9)]

    in_top_lr = [P(R_in, t, 0.0) for t in arc_ths]
    out_top_lr = [P(R_out, t, 0.0) for t in arc_ths]
    out_bot_lr = [P(R_out, t, -thk) for t in arc_ths]
    out_top_rl = list(reversed(out_top_lr))
    out_bot_rl = list(reversed(out_bot_lr))

    # 1) B 面底缘柔和向下投影 + 霓虹微光（拉开悬浮展台与下方 03 控制仓的 Z 轴层次）
    shadow_lr = [(x, y + 6.5) for x, y in out_bot_lr]
    L.glow_line(shadow_lr, Q('#8a000000'), width=10.0, blur=7.0)
    glow_lr = [(x, y + 2.2) for x, y in out_bot_lr]
    L.line(glow_lr, Q('#2622d3ee'), 4.0)

    # 2) 左右两侧 3D 剖切端面（把圆环的厚度立起来）
    for end_th in (ths[0], ths[-1]):
        end_quad = [
            P(R_in, end_th, 0.0),
            P(R_out, end_th, 0.0),
            P(R_out, end_th, -thk),
            P(R_in, end_th, -thk),
        ]
        L.poly(end_quad, fill=Q('#40104960'), outline=Q('#7822d3ee'), width=1.15)

    # 3) B 面连续弧形正立面（高约 24px 的深青玻璃铭牌带）
    L.grad_poly(
        out_top_lr + out_bot_rl,
        [(0.0, Q('#400c2e48')), (0.5, Q('#48071d32')), (1.0, Q('#50051324'))],
        yr=(out_top_lr[0][1], out_bot_lr[32][1]),
    )
    # 8 块 B 面铭牌内部微弱透视框
    for i in range(8):
        tl, tr = ths[i] + 0.30, ths[i + 1] - 0.30
        b_ths = [tl + (tr - tl) * (k / 8.0) for k in range(9)]
        b_top = [P(R_out, t, -0.008) for t in b_ths]
        b_bot = [P(R_out, t, -thk + 0.008) for t in reversed(b_ths)]
        b_poly = b_top + b_bot
        L.grad_poly(
            b_poly,
            [(0.0, Q('#2422d3ee')), (0.5, Q('#1022d3ee')), (1.0, Q('#182dd4bf'))],
            yr=(min(p[1] for p in b_poly), max(p[1] for p in b_poly)),
        )
        L.poly(b_poly, outline=Q('#3822d3ee'), width=0.8)

    L.glow_line(out_top_lr, Q('#9622d3ee'), width=3.0, blur=3.5)
    L.line(out_top_lr, Q('#f080f2ff'), 2.2)
    L.glow_line(out_bot_lr, Q('#602dd4bf'), width=2.4, blur=3.0)
    L.line(out_bot_lr, Q('#a02dd4bf'), 1.3)

    # 4) A 面圆环连续顶面（深色全息玻璃基座 + 内弧亮边 + 内侧同心引导线）
    L.grad_poly(
        in_top_lr + out_top_rl,
        [(0.0, Q('#380b2742')), (0.55, Q('#40081b30')), (1.0, Q('#4805101e'))],
        yr=(in_top_lr[0][1], out_top_lr[32][1]),
    )
    L.line(in_top_lr, Q('#7022d3ee'), 1.3)
    r_guide = R_in + 0.07 * (R_out - R_in)
    L.line([P(r_guide, t, 0.0) for t in arc_ths], Q('#3622d3ee'), 0.8)

    # 5) 8 块 A 面透视扇形基地面板（去掉车前横线，让车完整占据整个扇形平台）
    r_pad = 0.011
    th_pad = 0.28
    r_bay_in = R_in + r_pad
    r_bay_out = R_out - r_pad
    for i in range(8):
        th_l = ths[i] + th_pad
        th_r = ths[i + 1] - th_pad
        b_ths = [th_l + (th_r - th_l) * (k / 8.0) for k in range(9)]
        bay_in_pts = [P(r_bay_in, t, 0.0) for t in b_ths]
        bay_out_pts = [P(r_bay_out, t, 0.0) for t in reversed(b_ths)]
        bay_poly = bay_in_pts + bay_out_pts
        L.grad_poly(
            bay_poly,
            [(0.0, Q('#2022d3ee')), (0.48, Q('#1022d3ee')), (1.0, Q('#0608182a'))],
            yr=(min(p[1] for p in bay_poly), max(p[1] for p in bay_poly)),
        )
        L.poly(bay_poly, outline=Q('#6822d3ee'), width=1.05)

    # 6) 7 条放射状分割缝，A 面斜线 + B 面垂线贯通
    for k in range(1, 8):
        tk = ths[k]
        L.line([P(R_in, tk, 0.0), P(R_out, tk, 0.0)], Q('#7822d3ee'), 1.3)
        L.line([P(R_out, tk, 0.0), P(R_out, tk, -thk)], col(CYAN), 1.6)

    # 车辆铺满 A 面；车名搬到 B 面并随各自扇区前缘切向旋转。
    r_car_x = R_in + 0.54 * (R_out - R_in)
    r_car_y = R_in + 0.86 * (R_out - R_in)
    q_r_pad = 0.015
    q_th_pad = 0.32
    bw2 = measure('Selected', C, True, True) + 12

    for i, nm in enumerate(names):
        sel = (i == 0)
        th_l, th_r = ths[i], ths[i + 1]
        th_m = 0.5 * (th_l + th_r)
        cx = P(r_car_x, th_m, 0.0)[0]
        cy_car = P(r_car_y, th_m, 0.0)[1]
        bw_mid = P(r_car_x, th_r, 0.0)[0] - P(r_car_x, th_l, 0.0)[0]
        top2 = cy_car - PIC_H
        slotW_i = bw_mid - 2.0
        slotX = cx - slotW_i * 0.5
        y_bot_max = max(P(R_out, th_l, -thk)[1], P(R_out, th_r, -thk)[1], P(R_out, th_m, -thk)[1])
        slotH_i = max(y_bot_max - top2, PIC_H + 24.0)
        pw2 = slotW_i * 0.72
        px = slotX + (slotW_i - pw2) / 2.0

        # 车辆实际绘制高度（受宽高比 170/102 与放大后槽宽限制），让 Selected 徽章紧贴车顶
        vis_h = min(PIC_H, (slotW_i * 1.28) / (170.0 / 102.0))
        badge_y = cy_car - vis_h - 10.0

        # B 面铭牌中心与斜率：按外弧段 [th_l, th_r] 切向旋转文字
        btl, btr = P(R_out, th_l, 0.0), P(R_out, th_r, 0.0)
        b_len = math.hypot(btr[0] - btl[0], btr[1] - btl[1])
        b_ang = math.degrees(math.atan2(btr[1] - btl[1], btr[0] - btl[0]))
        bm_x, bm_y = P(R_out, th_m, -0.50 * thk)

        if sel:
            # 第 0 格这两条登记就地改成车辆台的编号与标题：「02 主车模型配置」。
            # 140 条文本是索引契约：不能新增、不能删除，只能改内容与顺序位置。
            # 原来右侧的「01-08 / 18」页码药丸已整体删除，标题组直接以梯形对称轴
            # （局部 x=506，TRAP_TOP_X / TRAP_BOTTOM_X 共用）居中。
            # 数字字形烘在 Pedestal 贴图（它覆盖视口底部 592..642 这段并叠在 Viewport
            # 之上），layer_oy=592 把 Viewport 坐标换算回 Pedestal 局部坐标。
            cn02 = '主车模型配置'
            section_title2(L, 0, 594.0, '02', cn02, 'Viewport',
                           center_x=0.5 * (TRAP_TOP_X[0] + TRAP_TOP_X[1]),
                           layer_oy=592.0)
        else:
            add_text('Pedestal', '3D SLOT', px, top2 + 22, C, CC, mono=True, align='C', w=pw2, hidden=True)

        # 车名落在 B 面加厚立面上，角度随扇区切向（颜色仍由运行时 SetEmphasis 刷）。
        add_text('Pedestal', nm, bm_x - b_len * 0.5, bm_y, B2, B2C, align='C', w=b_len, font='display')
        TEXTS[-1]['rot'] = round(b_ang, 2)
        LABEL_ANGLES[i] = round(b_ang, 2)

        hs('VehicleSlot%d' % i, RX, RY, slotX, top2, slotW_i, slotH_i)
        hs('HoloVehicleImage%d' % i, RX, RY, slotX, top2, slotW_i, PIC_H)
        hs('HoloVehicleBadge%d' % i, RX, RY, slotX + slotW_i - bw2, badge_y, bw2, 15.0)

        # 屏幕空间的 3D 透视扇形高亮四角（供 Slate SHoloVehicleSlot 画透视梯形选中/悬停框）
        q_corners = [
            P(R_in + q_r_pad, th_l + q_th_pad, 0.0),
            P(R_in + q_r_pad, th_r - q_th_pad, 0.0),
            P(R_out - q_r_pad, th_r - q_th_pad, 0.0),
            P(R_out - q_r_pad, th_l + q_th_pad, 0.0),
        ]
        BAY_QUADS[i] = [(round(RX + qx, 2), round(RY + qy, 2)) for qx, qy in q_corners]

    save('T_HoloPedestal', L.finish())
    add_region('Pedestal', RX, RY, w, h, 'T_HoloPedestal')

# =============== 5. weather ===============
def gen_weather():
    # 气象控制仓保持 1012×156（RX=428..1440，底边 1058 与左右栏齐平）。
    # 左侧为放大版 212×112 全息天气球；右侧为单行紧凑双列 8 条滑条（标签|轨道|数值），
    # 字号整体 +2px、滑条轨道加粗至 5px。
    w, h = 1012, 156
    RX, RY = 428, 902
    L = Layer(w, h)
    # 03 已经坐在 T_HoloBg 的下半区深色底板上，不再重复铺一层自带底色；
    # 只保留边框/折角/顶部高光，让模块与底板读成同一块全息玻璃。
    holo_panel(L, w, h, bg=False)
    section_title2(L, 12, 7, '03', '环境与气象控制仓', 'Weather', 'ENVIRONMENT & WEATHER CONTROL', px_bump=2)
    L.line([(12, 37.5), (w - 12, 37.5)], Q('#3222d3ee'), 0.9)

    # 保持 140 条文本索引契约（T063..T088 全部保留并打 hidden 标记，改由 Slate 实时渲染）
    rw = measure('恢复默认', B1 + 2) + 20
    add_text('Weather', '恢复默认', 1000 - rw, 19, B1 + 2, H2C, align='C', w=rw, hidden=True)
    add_text('Weather', '9 项参数 · 松开鼠标后下发', 440, 19, C + 2, CC, align='R', w=160, hidden=True)
    # 标题行右侧三控件：下拉 168×24 / 输入框 216×24 / 确认 72×24，间距 8，右内边距 16
    hs('WeatherPresetDropdown', RX, RY, 456, 7, 168, 24)
    hs('WeatherCustomName', RX, RY, 632, 7, 216, 24)
    hs('WeatherCustomConfirm', RX, RY, 856, 7, 68, 24)
    hs('WeatherCustomDelete', RX, RY, 932, 7, 64, 24)

    # ---- 左侧：斜视角透视天气球（212×112，位于 x0=10, y0=40） -------------------
    # 静态底座（透视地面网格、向远处延伸的公路、地平线、倾斜太阳轨道与刻度、
    # E/W 铸字）烤在贴图里；动态元素（进度弧、太阳节点、云雨雾沙、角度读数）
    # 由 Slate 的 SHoloSolarDome 按同一投影实时绘制。
    x0, y0, iw2, ih2 = 10.0, 40.0, 212.0, 112.0
    hs('WeatherSolarDome', RX, RY, x0, y0, iw2, ih2)

    # 统一 2.5D 透视投影（与 C++ SHoloSolarDome 的 Proj 完全同源）
    # 画布局部坐标 212×112：地平线 y=62，灭点 (102, 62)，地面 y=62..90，
    # 底部读数净空 y>=92。焦距 f=150，镜头高 hc=22。
    F_PERS, HC_PERS, HX_PERS, HY_PERS = 150.0, 22.0, 102.0, 62.0

    def proj(X, Y, D):
        sc = F_PERS / max(D, 1e-3)
        return (x0 + HX_PERS + X * sc, y0 + HY_PERS + (HC_PERS - Y) * sc)

    def orbit_pt(theta_rad):
        u = 92.0 * math.cos(theta_rad)
        v = 92.0 * math.sin(theta_rad)
        c10, s10 = math.cos(math.radians(10.0)), math.sin(math.radians(10.0))
        c15, s15 = math.cos(math.radians(15.0)), math.sin(math.radians(15.0))
        X = u * c10
        Y = v * c15
        D = 185.0 - u * s10 + v * s15
        return proj(X, Y, D)

    # 1) 地面透视网格：横向纬线 4 条（近亮远淡）+ 纵向经线 5 条向灭点收敛；
    # 顾问评审后压低密度与亮度，暴雨/重雾态不抢公路、水洼和雨丝。
    lat_depths = [125.0, 165.0, 230.0, 350.0]
    lat_alphas = [0.12, 0.09, 0.06, 0.035]
    for d, a in zip(lat_depths, lat_alphas):
        L.line([proj(-78.0, 0.0, d), proj(78.0, 0.0, d)], col(CYAN, a), 1.0)
    lon_xs = [-70.0, -35.0, 0.0, 35.0, 70.0]
    for X in lon_xs:
        base_a = 0.10 if X == 0.0 else 0.045
        for k in range(len(lat_depths) - 1):
            a0 = base_a * (1.0 - k / float(len(lat_depths)))
            a1 = base_a * (1.0 - (k + 1) / float(len(lat_depths)))
            L.line([proj(X, 0.0, lat_depths[k]), proj(X, 0.0, lat_depths[k + 1])],
                   col(CYAN, 0.5 * (a0 + a1)), 1.0)

    # 2) 中央延伸公路（路面梯形填充 + 路缘 + 中央虚线）
    d_near, d_far = 118.0, 620.0
    road_pts = [proj(-18.0, 0.0, d_near), proj(18.0, 0.0, d_near),
                proj(18.0, 0.0, d_far), proj(-18.0, 0.0, d_far)]
    y_road_far = proj(0.0, 0.0, d_far)[1]
    y_road_near = proj(0.0, 0.0, d_near)[1]
    L.grad_poly(road_pts, [(0.0, Q('#c8071322')), (1.0, Q('#ee0a1b2f'))],
                yr=(y_road_far, y_road_near))
    edge_depths = [118.0, 145.0, 182.0, 235.0, 320.0, 460.0, 620.0]
    for X in (-18.0, 18.0):
        for k in range(len(edge_depths) - 1):
            t0 = k / float(len(edge_depths) - 1)
            t1 = (k + 1) / float(len(edge_depths) - 1)
            a0 = 0.45 + (0.10 - 0.45) * t0
            a1 = 0.45 + (0.10 - 0.45) * t1
            L.line([proj(X, 0.0, edge_depths[k]), proj(X, 0.0, edge_depths[k + 1])],
                   col(CYAN, 0.5 * (a0 + a1)), 1.1)
    for d0, d1, wd, a in ((124.0, 144.0, 1.4, 0.40), (168.0, 205.0, 1.1, 0.26),
                          (248.0, 320.0, 0.9, 0.14)):
        L.line([proj(0.0, 0.0, d0), proj(0.0, 0.0, d1)], col((186, 230, 253), a), wd)

    # 3) 地平线基准线（中点最亮，向两端透明渐隐）
    hx0, hx1 = x0 + 12.0, x0 + iw2 - 12.0
    n_seg = 32
    for k in range(n_seg):
        t0, t1 = k / n_seg, (k + 1) / n_seg
        a0 = 0.55 * math.sin(math.pi * t0)
        a1 = 0.55 * math.sin(math.pi * t1)
        px0, px1 = hx0 + (hx1 - hx0) * t0, hx0 + (hx1 - hx0) * t1
        L.line([(px0, y0 + HY_PERS), (px1, y0 + HY_PERS)], col(CYAN, 0.5 * (a0 + a1)), 1.0)

    # 4) 地平透视底座环（地面上的穹顶基座）
    ring_pts = []
    for k in range(49):
        phi = 2.0 * math.pi * k / 48.0
        ring_pts.append(proj(68.0 * math.cos(phi), 0.0, 185.0 + 62.0 * math.sin(phi)))
    L.line(ring_pts, Q('#1f22d3ee'), 1.0)

    # 5) 倾斜太阳轨道（-180°..+180° 投影为透视椭圆弧）
    orbit_pts = [orbit_pt(math.pi * k / 64.0) for k in range(65)]
    L.dash(orbit_pts, Q('#3d22d3ee'), 1.2, 3.2, 3.2)

    # 6) 轨道刻度（每 30° 一根外法向短刻度）
    cx_scr, cy_scr = x0 + HX_PERS, y0 + HY_PERS
    for a_deg in range(-180, 181, 30):
        th = 0.5 * math.pi * (1.0 - a_deg / 180.0)
        p = orbit_pt(th)
        vx_, vy_ = p[0] - cx_scr, p[1] - cy_scr
        vlen = max(1e-3, math.hypot(vx_, vy_))
        nx_, ny_ = vx_ / vlen, vy_ / vlen
        col_t = Q('#7a8fb2cc') if a_deg % 90 == 0 else Q('#598fb2cc')
        L.line([p, (p[0] + nx_ * 3.2, p[1] + ny_ * 3.2)], col_t, 1.0)

    # 7) 底部读数区分隔微线 + 静态方向标注 E / W（动态角度由 Slate 实时绘制）
    L.line([(x0 + 16.0, y0 + 92.0), (x0 + iw2 - 16.0, y0 + 92.0)], Q('#2422d3ee'), 1.0)

    def _bake_txt(txt, x_anchor, y_anchor, px_sz, rgba, anchor='mm', bold=False, mono=True):
        fp = font_paths()
        prim = fp['mono'] if mono else (fp['sans_bold'] if bold else fp['sans'])
        cjk = fp['cjk']
        cp = cov(prim)
        fo_px = px_sz * SS
        tmp_im = Image.new('RGBA', L.im.size, (0, 0, 0, 0))
        td = ImageDraw.Draw(tmp_im)
        total_w = sum(fnt(prim if ord(ch) in cp else cjk, fo_px).getlength(ch) for ch in txt)
        xx = x_anchor * SS - (total_w * 0.5 if anchor == 'mm' else 0.0)
        # 用基线锚点 'ls' 时把行高的一半补回去，使 anchor='mm' 真正按字形中心对齐。
        base_y = y_anchor * SS + (0.36 * fo_px if anchor == 'mm' else 0.0)
        for ch in txt:
            f = fnt(prim if ord(ch) in cp else cjk, fo_px)
            td.text((xx, base_y), ch, font=f, fill=rgba, anchor='ls')
            xx += f.getlength(ch)
        L.im.alpha_composite(tmp_im)

    _bake_txt('E', x0 + 24.0, y0 + 99.0, 10, col(T_MUTED, 0.75), anchor='mm', mono=True)
    _bake_txt('W', x0 + 178.0, y0 + 99.0, 10, col(T_MUTED, 0.75), anchor='mm', mono=True)

    # ---- 中间竖向分隔线（透明 -> 青色 18% -> 透明） ----------------------------
    vx = 228.0
    for k in range(28):
        t = k / 27.0
        va = 0.18 * math.sin(math.pi * t)
        vy0 = 46.0 + 96.0 * t
        vy1 = 46.0 + 96.0 * (t + 1.0 / 28.0)
        L.line([(vx, vy0), (vx, vy1)], col(CYAN, va), 1.0)

    presets = ['晴 · 正午', '多云 · 正午', '暴雨 · 正午', '晴 · 黄昏', '自定义']
    for i, p in enumerate(presets):
        add_text('Weather', p, 256, 19, B2 + 2, B2C, hidden=True)

    labels = ['太阳方位角', '湿滑度', '云量', '雾浓度', '降水', '风速', '路面积水', '沙尘']
    vals = [45, 0, 10, 0, 0, 10, 0, 0]
    # 右侧 2 列紧凑单行滑条区：x=236..996（宽 760），列间距 16，每列 372
    # 单行：标签 90 | 间距 8 | 轨道 222 | 间距 6 | 数值 46
    sx0, sw_total = 236.0, 760.0
    col_gap = 16.0
    cw = (sw_total - col_gap) / 2.0    # 372
    label_w, gap1, track_w, gap2, val_w = 90.0, 8.0, 222.0, 6.0, 46.0
    for i in range(8):
        r, c = i // 2, i % 2
        x = sx0 + c * (cw + col_gap)
        y = 44.0 + r * 26.0
        yc = y + 11.0
        add_text('Weather', labels[i], x, yc, B2 + 2, B2C)
        vs = (str(vals[i]) + '°') if i == 0 else (str(vals[i]) + '%')
        vx_val = x + label_w + gap1 + track_w + gap2
        add_text('Weather', vs, vx_val, yc, B1 + 2, AMBER_L if i == 0 else H3C, mono=True, align='R', w=val_w)
        tx = x + label_w + gap1
        # 烤入底轨（5px 粗轨，轨道中心 = 热区中心 yc，与 SHoloSlider::OnPaint 对齐）
        L.rrect(tx, yc - 2.5, track_w, 5.0, 2.5, fill=Q('#4022d3ee'))
        hs('WeatherSlider%d' % i, RX, RY, tx, yc - 12.0, track_w, 24.0)
    save('T_HoloWeather', apply_region_fade(L.finish(), RX, RY, arc=False))
    add_region('Weather', RX, RY, w, h, 'T_HoloWeather')

# =============== 6. right 04 ===============
def gen_r4():
    w, h = 420, 374
    RX, RY = 1470, 86
    L = Layer(w, h)
    holo_panel(L, w, h, bg=0.35)
    section_title2(L, 12, 10, '04', '智驾决策', 'Right04', 'AUTONOMOUS DRIVING DECISION')
    L.line([(12, 41.5), (w - 12, 41.5)], Q('#3222d3ee'), 0.9)
    L.rrect(12, 48, 396, 30, 3, fill=Q('#2922d3ee'), outline=col(CYAN), width=1)
    add_text('Right04', '▶ BehaviorAgent (CARLA 内置)', 20, 63, B1, H1C)
    aw = measure('ACTIVE', B2, display=True) + 20
    pill(L, 408 - 6 - aw, 53, aw, 20, active=True)
    add_text('Right04', 'ACTIVE', 408 - 6 - aw, 63, B2, H1C, align='C', w=aw, font='display')
    L.rrect(12, 88, 396, 30, 3, fill=Q('#e0040d19'), outline=Q('#3d22d3ee'), width=1)
    add_text('Right04', '▼ BasicAgent (CARLA 内置)', 20, 103, B1, B2C)
    hs('AlgoRow0', RX, RY, 12, 48, 396, 30)
    hs('AlgoRow1', RX, RY, 12, 88, 396, 30)
    add_para('Right04', '参数由算法自描述：/algorithms 返回每个参数的 schema（类型/可选/单位/默认值/分组），面板按 schema 渲染控件，新增算法无需改面板。',
             12, 126, 396, 48, C, CC)
    add_text('Right04', '驾驶风格', 12, 194, B2, B2C)
    iw = seg_ctrl2(L, 276, 184, 132, 22, ['稳健', '标准', '激进'], 1, 'Right04')
    for i in range(3):
        hs('BehaviorSeg%d' % i, RX, RY, 277 + i * iw, 184, iw, 22)
    add_text('Right04', '目标速度：', 12, 236, B2, B2C)
    add_text('Right04', '50 km/h', 190, 236, B1, H2C, mono=True, align='R', w=218)
    hs('NumberTargetSpeed', RX, RY, 190, 228, 218, 18)
    add_text('Right04', '规划采样间隔：', 12, 274, B2, B2C)
    add_text('Right04', '2.0 m', 190, 274, B1, H2C, mono=True, align='R', w=218)
    hs('NumberSampling', RX, RY, 190, 266, 218, 18)
    w1 = checkbox2(L, 12, 316, '忽略红绿灯', False, 'Right04')
    x2 = 12 + w1 + 12
    w2 = checkbox2(L, x2, 316, '忽略停车标志', False, 'Right04')
    w3 = checkbox2(L, 12, 348, '忽略其他车辆', False, 'Right04')
    hs('BoolTrafficLights', RX, RY, 12, 307, w1 + 6, 18)
    hs('BoolStopSigns', RX, RY, x2, 307, w2 + 6, 18)
    hs('BoolVehicles', RX, RY, 12, 339, w3 + 6, 18)
    save('T_HoloRight04', apply_region_fade(L.finish(), RX, RY, arc=True))
    add_region('Right04', RX, RY, w, h, 'T_HoloRight04')

# =============== 7. right 05 ===============
def gen_r5():
    w, h = 420, 240
    RX, RY = 1470, 482
    L = Layer(w, h)
    holo_panel(L, w, h, bg=0.35)
    section_title2(L, 12, 10, '05', '运行设置', 'Right05', 'SIMULATION RUN SETTINGS')
    L.line([(12, 41.5), (w - 12, 41.5)], Q('#3222d3ee'), 0.9)
    pw2 = measure('世界设置', B2) + 20
    pill(L, 408 - pw2, 14, pw2, 22, muted=True)
    add_text('Right05', '世界设置', 408 - pw2, 25, B2, B2C, align='C', w=pw2)
    add_text('Right05', '时间步长：', 12, 66, B2, B2C)
    add_text('Right05', '0.03 s · 30 Hz', 188, 66, B1, H3C, mono=True, align='R', w=220)
    add_text('Right05', '背景车：', 12, 114, B2, B2C)
    sgx = 12 + measure('背景车：', B2) + 6
    iw = seg_ctrl2(L, sgx, 104, 408 - sgx, 22, ['无', '轻度 4', '标准 10', '拥堵 20'], 1, 'Right05')
    for i in range(4):
        hs('TrafficSeg%d' % i, RX, RY, sgx + 1 + i * iw, 104, iw, 22)
    add_text('Right05', '录制：', 12, 162, B2, B2C)
    sgx2 = 12 + measure('录制：', B2) + 6
    seg_ctrl2(L, sgx2, 152, 150, 22, ['recorder', '关闭'], 0, 'Right05', px=C, mono=True)
    add_text('Right05', '导出设置', 12, 212, B2, B2C)
    x = 12 + measure('导出设置', B2) + 6
    for lab, ck in [('metrics.csv', True), ('events.json', True), ('config.json', False)]:
        x += checkbox2(L, x, 212, lab, ck, 'Right05', px=C, mono=True) + 4
    save('T_HoloRight05', apply_region_fade(L.finish(), RX, RY, arc=True))
    add_region('Right05', RX, RY, w, h, 'T_HoloRight05')

# =============== 8. right 06 ===============
def gen_r6():
    w, h = 420, 314
    RX, RY = 1470, 744
    L = Layer(w, h)
    holo_panel(L, w, h, bg=0.35)
    section_title2(L, 12, 10, '06', '配置摘要', 'Right06', 'SIMULATION SUMMARY')
    L.line([(12, 41.5), (w - 12, 41.5)], Q('#3222d3ee'), 0.9)
    pw2 = measure('待确认', B2) + 20
    c = pill(L, 408 - pw2, 14, pw2, 22, active=True, amber=True)
    add_text('Right06', '待确认', 408 - pw2, 25, B2, c, align='C', w=pw2)
    L.rrect(12, 48, 396, 198, 3, fill=Q('#db040b16'), outline=Q('#3d22d3ee'), width=1)
    rows = [('地图：', 'Town10HD', H1C), ('主车：', 'Tesla Model 3', TEAL),
            ('路线：', '城市环线 0.40 km', AMBER_L), ('天气：', '自定义', H1C),
            ('算法：', 'carla.behavior', H3C)]
    for i, (k, v, cc) in enumerate(rows):
        y = 56 + i * 37
        add_text('Right06', k, 20, y + 8, B2, B2C)
        add_text('Right06', v, 118, y + 8, B1, cc, mono=True, align='R', w=282)
    add_para('Right06', '路线按 xodr 生成（road_id / lane_id / s），坐标用到时才解析。', 12, 260, 396, 36, C, CC, mono=True)
    save('T_HoloRight06', apply_region_fade(L.finish(), RX, RY, arc=True))
    add_region('Right06', RX, RY, w, h, 'T_HoloRight06')

# =============== 9. vehicle customizer plates (Slate overlay) ===============
def gen_vehicle_customizer_plates():
    """同源全息底板：主车改装工作台（1012×384，覆盖 02+03）与顶栏浮条（980×38）。
    不调用 add_text() / add_region()，完全保持 140 条文本块与 9 区域契约不变；
    由 apply_layout.py 导入至 /Game/TestPlatform/UI/Holo/Cards/ 供 Slate 直接挂载。
    """
    # 1) 底部 02/主车改装 工作台底板（45° 切角玻璃 + 极淡青色工程微网格 + 金属切角标题）
    w, h, c = 1012, 384, 10
    L = Layer(w, h)
    pts = [(c, 0), (w, 0), (w, h - c), (w - c, h), (0, h), (0, c)]
    L.grad_poly(pts, [
        (0.0, Q('#f6071324')),
        (0.45, Q('#fa050e1c')),
        (1.0, Q('#fc040a14')),
    ])
    # 极淡青色工程坐标微网格（仅限玻璃轮廓内，强化工程改装台质感但不喧宾夺主）
    grid = Layer(w, h)
    for gx in range(24, w, 24):
        grid.line([(gx, 44), (gx, h - 2)], Q('#0a22d3ee'), 0.75)
    for gy in range(68, h, 24):
        grid.line([(2, gy), (w - 2, gy)], Q('#0a22d3ee'), 0.75)
    mask = Image.new('L', L.im.size, 0)
    ImageDraw.Draw(mask).polygon([(px * SS, py * SS) for px, py in pts], fill=255)
    g_im = grid.im
    g_alpha = g_im.getchannel('A')
    g_im.putalpha(ImageChops.multiply(g_alpha, mask))
    L.im.alpha_composite(g_im)

    # 同源 45° 切角玻璃发光边框、顶部冰白反光与左上/右下折角（bg=False 复用上面的不透明底色）
    holo_panel(L, w, h, c=c, bg=False)

    # 与 01/03/04/05/06 完全同源的切角模版数字 + 72° 斜杠 + 冰白金属渐变中文标题
    tx, ty = 14.0, 9.0
    tpx = H2 + 2
    num_w = 2 * NUM_W + NUM_GAP
    nx = tx + num_w + TITLE_GAP
    draw_section_numeral(L, tx, ty, '02')
    draw_section_slash(L, tx + num_w + TITLE_GAP * 0.5, ty + 3.0, ty + 21.0)
    draw_section_title_text(L, nx, ty + 12.0, '主车改装', tpx)
    title_end_x = nx + measure_holo_title('主车改装', tpx)
    print('customizer title_end_x =', round(title_end_x, 1))

    # 顶栏下方的细青色分隔线（与 03 气象控制仓一致）
    L.line([(12, 43.5), (w - 12, 43.5)], Q('#3822d3ee'), 0.9)
    save('T_HoloVehicleCustom', L.finish())

    # 2) 视口顶部浮条底板（980×38，8px 切角全息玻璃）
    bw, bh, bc = 980, 38, 8
    Lb = Layer(bw, bh)
    bpts = [(bc, 0), (bw, 0), (bw, bh - bc), (bw - bc, bh), (0, bh), (0, bc)]
    Lb.grad_poly(bpts, [
        (0.0, Q('#eb071426')),
        (1.0, Q('#f3040c18')),
    ])
    holo_panel(Lb, bw, bh, c=bc, bg=False)
    save('T_HoloInspectBar', Lb.finish())

def main(argv=None):
    """生成 9 张区域贴图、排版文件与 C++ 几何头。"""
    import argparse
    ap = argparse.ArgumentParser(
        description='生成全息座舱的区域贴图 / 排版文件 / C++ 几何头')
    ap.add_argument('--root', help='工作目录（默认 <工程根>/Saved/holo）')
    ap.add_argument('--out-dir', help='贴图输出目录（默认 <root>/tex）')
    ap.add_argument('--layout-out', help='layout_v2.json 输出路径')
    ap.add_argument('--baseline', help='140 条文本的顺序基线 layout.json')
    ap.add_argument('--header-out', help='生成的 C++ 几何头路径')
    ap.add_argument('--hotspots-out', help='hotspots.json 输出路径')
    ap.add_argument('--preview-out', help='preview_v2.png 输出路径')
    args = ap.parse_args(argv)

    global ROOT, OUT, BASELINE_PATH, LAYOUT_OUT, HEADER_OUT, HOTSPOTS_OUT, PREVIEW_OUT
    if args.root:
        ROOT = os.path.abspath(args.root)
    OUT = os.path.abspath(args.out_dir) if args.out_dir else os.path.join(ROOT, 'tex')
    os.makedirs(OUT, exist_ok=True)
    if args.baseline:
        BASELINE_PATH = os.path.abspath(args.baseline)
    if args.layout_out:
        LAYOUT_OUT = os.path.abspath(args.layout_out)
    if args.header_out:
        HEADER_OUT = os.path.abspath(args.header_out)
    if args.hotspots_out:
        HOTSPOTS_OUT = os.path.abspath(args.hotspots_out)
    if args.preview_out:
        PREVIEW_OUT = os.path.abspath(args.preview_out)
    print('root   ', ROOT)
    print('tex    ', OUT)
    print('layout ', LAYOUT_OUT)
    print('header ', HEADER_OUT)
    gen_bg(); gen_header(); gen_left(); gen_cards(); gen_card_shots(); gen_viewport(); gen_pedestal(); gen_weather(); gen_r4(); gen_r5(); gen_r6(); gen_vehicle_customizer_plates()

    # ---------------- guards ----------------
    # 文本块的顺序就是 UMG 里 TextBlock 的索引（T000..）：顺序一变，
    # apply_layout.py 就会把样式刷到错误的控件上，所以每次生成都要拿基线核对。
    # ALLOWED 里只登记"已知且允许"的单条变化：
    #   index 5：顶栏 SERVER 行换成后端健康 + 会话 + 同步模式的中性占位
    #   index 6：假的性能行换成"后端目录实时同步"
    #   index 37：渲染芯片的烘焙文字换成"赛车线"（几何不在座舱的选项里；
    #             这一格运行时会被当前渲染器覆写）
    old = json.load(open(BASELINE_PATH, encoding='utf-8'))
    old_seq = [(t['r'], t['t']) for t in old['texts']]
    new_seq = [(t['r'], t['t']) for t in TEXTS]
    ALLOWED = {
        ('Header', '● SERVER — · 未连接'): ('Header', '● 后端 — · 会话 — · 同步模式 —'),
        ('Header', '60 FPS | LATENCY 0.5ms | SIMULATOR CORES: 128 | 性能就绪'): ('Header', '● 后端目录实时同步'),
        ('Viewport', '渲染：几何'): ('Viewport', '渲染：赛车线'),
        # 02 标题：文案改成「主车模型配置」，并搬进视口底部的梯形（区域从
        # Pedestal 换成 Viewport）—— 登记本身没增没删，顺序也没动。
        ('Pedestal', '02'): ('Viewport', '02'),
        ('Pedestal', '车辆模型选中'): ('Viewport', '主车模型配置'),
    }
    assert len(new_seq) == len(old_seq), ('text count changed', len(new_seq), len(old_seq))
    assert len(new_seq) == EXPECTED_TEXT_COUNT, ('unexpected text count', len(new_seq), EXPECTED_TEXT_COUNT)
    for i, (a, b) in enumerate(zip(old_seq, new_seq)):
        if a != b:
            assert ALLOWED.get(a) == b, ('text order/content changed at %d' % i, a, b)
    print('text sequence guard OK (%d blocks, same order)' % len(new_seq))

    layout = {'regions': REGIONS, 'texts': TEXTS}
    for p in (LAYOUT_OUT, HOTSPOTS_OUT):
        d = os.path.dirname(p)
        if d:
            os.makedirs(d, exist_ok=True)
    with open(LAYOUT_OUT, 'w', encoding='utf-8') as f:
        json.dump(layout, f, ensure_ascii=False, indent=1)
    with open(HOTSPOTS_OUT, 'w', encoding='utf-8') as f:
        json.dump(HS, f, ensure_ascii=False, indent=1)
    print('regions', len(REGIONS), 'texts', len(TEXTS), 'hotspots', len(HS))

    # ---------------- generated C++ geometry ----------------
    def r(name):
        x, y, w, h = HS[name]
        return '{ %.2ff, %.2ff, %.2ff, %.2ff }' % (x, y, w, h)
    def arr(prefix, n):
        return ', '.join(r(prefix + str(i)) for i in range(n))
    hdr = []
    hdr.append('// GENERATED by Source/TestPlatform/Platform/tools/holo/gen_textures.py - do not edit by hand.')
    hdr.append('// Every rectangle is design-space pixels in the 1920x1080 frame the cockpit')
    hdr.append('// artwork is baked in, so a hotspot can never drift from the picture it sits on.')
    hdr.append('#pragma once')
    hdr.append('')
    hdr.append('#include "CoreMinimal.h"')
    hdr.append('')
    hdr.append('namespace HoloGeo')
    hdr.append('{')
    hdr.append('\tstruct FHoloRect')
    hdr.append('\t{')
    hdr.append('\t\tfloat X = 0.f;')
    hdr.append('\t\tfloat Y = 0.f;')
    hdr.append('\t\tfloat W = 0.f;')
    hdr.append('\t\tfloat H = 0.f;')
    hdr.append('\t};')
    hdr.append('')
    hdr.append('\tstruct FHoloQuad')
    hdr.append('\t{')
    hdr.append('\t\tfloat X[4] = {};')
    hdr.append('\t\tfloat Y[4] = {};')
    hdr.append('\t};')
    hdr.append('')
    def qstr(idx):
        pts = BAY_QUADS[idx]
        xs = ', '.join('%.2ff' % p[0] for p in pts)
        ys = ', '.join('%.2ff' % p[1] for p in pts)
        return '{ { %s }, { %s } }' % (xs, ys)
    hdr.append('\tconstexpr FHoloRect HeaderReload = %s;' % r('HeaderReload'))
    hdr.append('\tconstexpr FHoloRect HeaderEnterWorld = %s;' % r('HeaderEnterWorld'))
    hdr.append('\tconstexpr float HeaderTabAngle = %.2ff;' % HEADER_TILT)
    hdr.append('\tconstexpr float HeaderButtonAngle = %.2ff;' % (-HEADER_TILT))
    hdr.append('\tconstexpr FHoloRect HoloTab[3] = { %s };' % arr('HoloTab', 3))
    hdr.append('\tconstexpr FHoloRect HoloTabFrame[3] = { %s };' % arr('HoloTabFrame', 3))
    hdr.append('\tconstexpr FHoloRect HoloTabUnderline[3] = { %s };' % arr('HoloTabUnderline', 3))
    hdr.append('\tconstexpr FHoloRect RouteChips[4] = { %s };' % arr('RouteChip', 4))
    hdr.append('\tconstexpr FHoloRect RouteHint = %s;' % r('RouteHint'))
    hdr.append('\tconstexpr FHoloRect RouteRenderer = %s;' % r('RouteRenderer'))
    hdr.append('\tconstexpr FHoloRect VehicleSlots[8] = { %s };' % arr('VehicleSlot', 8))
    hdr.append('\tconstexpr FHoloRect HoloVehicleImage[8] = { %s };' % arr('HoloVehicleImage', 8))
    hdr.append('\tconstexpr FHoloRect HoloVehicleBadge[8] = { %s };' % arr('HoloVehicleBadge', 8))
    hdr.append('\tconstexpr FHoloQuad VehicleBayQuads[8] = { %s };' % ', '.join(qstr(i) for i in range(8)))
    hdr.append('\tconstexpr float VehicleLabelAngles[8] = { %s };' % ', '.join('%.2ff' % LABEL_ANGLES[i] for i in range(8)))
    hdr.append('\tconstexpr FHoloRect WeatherPresetDropdown = %s;' % r('WeatherPresetDropdown'))
    hdr.append('\tconstexpr FHoloRect WeatherCustomName = %s;' % r('WeatherCustomName'))
    hdr.append('\tconstexpr FHoloRect WeatherCustomConfirm = %s;' % r('WeatherCustomConfirm'))
    hdr.append('\tconstexpr FHoloRect WeatherCustomDelete = %s;' % r('WeatherCustomDelete'))
    hdr.append('\tconstexpr FHoloRect WeatherSolarDome = %s;' % r('WeatherSolarDome'))
    hdr.append('\tconstexpr FHoloRect WeatherSliders[8] = { %s };' % arr('WeatherSlider', 8))
    hdr.append('\tconstexpr FHoloRect AlgoRows[2] = { %s };' % arr('AlgoRow', 2))
    hdr.append('\tconstexpr FHoloRect BehaviorSeg[3] = { %s };' % arr('BehaviorSeg', 3))
    hdr.append('\tconstexpr FHoloRect NumberTargetSpeed = %s;' % r('NumberTargetSpeed'))
    hdr.append('\tconstexpr FHoloRect NumberSampling = %s;' % r('NumberSampling'))
    hdr.append('\tconstexpr FHoloRect BoolTrafficLights = %s;' % r('BoolTrafficLights'))
    hdr.append('\tconstexpr FHoloRect BoolStopSigns = %s;' % r('BoolStopSigns'))
    hdr.append('\tconstexpr FHoloRect BoolVehicles = %s;' % r('BoolVehicles'))
    hdr.append('\tconstexpr FHoloRect TrafficSeg[4] = { %s };' % arr('TrafficSeg', 4))
    hdr.append('\tconstexpr FHoloRect FreeView = %s;' % r('FreeView'))
    hdr.append('\tconstexpr FHoloRect StatusLine = %s;' % r('StatusLine'))
    hdr.append('}')
    hdr.append('')
    gen_path = HEADER_OUT
    d = os.path.dirname(gen_path)
    if d:
        os.makedirs(d, exist_ok=True)
    with open(gen_path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(hdr))
    print('wrote', gen_path)

    # ---------------- preview ----------------
    def render_text(d, it, ox, oy):
        px = it['px']
        fp = font_paths()
        prim = fp['mono'] if it['m'] else (fp['sans_bold'] if it['b'] else fp['sans'])
        cjk = fp['cjk']
        cp = cov(prim)
        x = ox + it['x']; y = oy + it['y']
        c = tuple(int(it['c'][i:i + 2], 16) for i in (1, 3, 5)) + (255,)
        ls = it.get('ls', 0)
        if it['wrap']:
            maxw = it['w']; lines = []; cur = ''
            for ch in it['t']:
                if measure(cur + ch, px, it['b'], it['m']) > maxw and cur:
                    lines.append(cur); cur = ch
                else:
                    cur += ch
            if cur: lines.append(cur)
            for i, ln in enumerate(lines):
                xx = x
                for ch in ln:
                    p = prim if ord(ch) in cp else cjk
                    d.text((xx, y + i * px * 1.25), ch, font=fnt(p, px), fill=c)
                    xx += fnt(p, px).getlength(ch)
            return
        tw = measure(it['t'], px, it['b'], it['m']) + ls * len(it['t'])
        rot = float(it.get('rot', 0.0))
        if abs(rot) > 0.01:
            tw_i = int(math.ceil(tw)) + 8
            th_i = int(math.ceil(px * 1.4)) + 4
            tmp = Image.new('RGBA', (tw_i, th_i), (0, 0, 0, 0))
            td = ImageDraw.Draw(tmp)
            xx = 4.0
            for ch in it['t']:
                p = prim if ord(ch) in cp else cjk
                td.text((xx, 2.0), ch, font=fnt(p, px), fill=c)
                xx += fnt(p, px).getlength(ch) + ls
            rot_im = tmp.rotate(-rot, resample=Image.BICUBIC, expand=True)
            cx_box = ox + it['x'] + it['w'] * 0.5
            cy_box = oy + it['y'] + it['h'] * 0.5
            prev.alpha_composite(rot_im, dest=(int(round(cx_box - rot_im.width * 0.5)),
                                               int(round(cy_box - rot_im.height * 0.5))))
            return
        if it['a'] == 'C': x = x + (it['w'] - tw) / 2.0
        elif it['a'] == 'R': x = x + it['w'] - tw
        for ch in it['t']:
            p = prim if ord(ch) in cp else cjk
            d.text((x, y), ch, font=fnt(p, px), fill=c)
            x += fnt(p, px).getlength(ch) + ls

    prev = Image.new('RGBA', (1920, 1080), (70, 70, 70, 255))
    for rg in REGIONS:
        prev.alpha_composite(TEX[rg['tex']], dest=(rg['x'], rg['y']))
    for it in TEXTS:
        if it.get('hidden'):
            continue
        d = ImageDraw.Draw(prev)
        rg = next(rr for rr in REGIONS if rr['name'] == it['r'])
        render_text(d, it, rg['x'], rg['y'])
    prev.convert('RGB').save(PREVIEW_OUT)
    print('preview written')

if __name__ == "__main__":
    main()
