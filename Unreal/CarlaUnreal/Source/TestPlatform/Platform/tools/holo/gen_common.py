# -*- coding: utf-8 -*-
# 全息座舱美术生成管线的绘图底座：
#   - Layer：4x 超采样的绘图层，最后缩回原尺寸（线条/渐变才不会毛边）
#   - 字体度量：measure() 逐字符量宽，主字体缺字时自动回退到 CJK 字体
#   - 颜色助手：C()/Q()/col()/hexs()
#   - 布局登记：add_region/add_text/add_para/seg_ctrl/checkbox...
# gen_textures.py 用它画 9 张区域贴图，并把 140 条文本登记进 TEXTS/REGIONS。
#
# 路径全部走环境变量，默认值相对脚本位置推导，脚本里不写死任何机器绝对路径：
#   HOLO_ROOT               工作目录，默认 <工程根>/Saved/holo
#   HOLO_TEX_OUT            贴图输出目录，默认 <HOLO_ROOT>/tex
#   HOLO_FONT_DIR           UE 字体目录（直接指向 Slate/Fonts）
#   UE_ENGINE_ROOT          UE 引擎根目录，字体目录 = <root>/Engine/Content/Slate/Fonts
#   TESTPLATFORM_UE_ENGINE  同 UE_ENGINE_ROOT 的备用名
import json, math, os, sys
from PIL import Image, ImageDraw, ImageFont, ImageChops, ImageFilter
import numpy as np
from fontTools.ttLib import TTFont

def find_project_root(start):
    """向上找带 Source/TestPlatform 的目录，那就是工程根（CarlaUnreal）。"""
    cur = os.path.abspath(start)
    for _ in range(10):
        if os.path.isdir(os.path.join(cur, 'Source', 'TestPlatform')):
            return cur
        parent = os.path.dirname(cur)
        if parent == cur:
            break
        cur = parent
    return None

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = find_project_root(HERE) or os.path.abspath(
    os.path.join(HERE, '..', '..', '..', '..', '..'))

# 工作目录：贴图、预览图、hotspots 等构建产物的落盘处（不入库）。
ROOT = os.path.abspath(os.environ.get('HOLO_ROOT')
                       or os.path.join(PROJECT_ROOT, 'Saved', 'holo'))
# 贴图输出目录：9 张区域贴图，UE 侧会被导入到 /Game/TestPlatform/UI/Holo/Tex。
OUT = os.path.abspath(os.environ.get('HOLO_TEX_OUT')
                      or os.path.join(ROOT, 'tex'))
os.makedirs(OUT, exist_ok=True)

# ---------------- fonts ----------------
# 字体目录按需解析：真正要用字体时才检查，这样「只 import 校验常量」
# 不要求先装好 UE；找不到就报错并说明该设哪个环境变量。
FD = None
_font_cache = {}

def _resolve_font_dir():
    direct = os.environ.get('HOLO_FONT_DIR')
    if direct:
        return os.path.abspath(direct)
    for var in ('UE_ENGINE_ROOT', 'TESTPLATFORM_UE_ENGINE'):
        root = os.environ.get(var)
        if not root:
            continue
        root = os.path.abspath(root)
        # 既允许给引擎根目录，也允许给到 Engine 目录本身
        for cand in (os.path.join(root, 'Engine', 'Content', 'Slate', 'Fonts'),
                     os.path.join(root, 'Content', 'Slate', 'Fonts')):
            if os.path.isdir(cand):
                return cand
    return None

def require_fonts():
    global FD
    if FD is None:
        FD = _resolve_font_dir()
    if FD is None or not os.path.isdir(FD):
        raise RuntimeError(
            '找不到 UE 字体目录（需要 Roboto-Regular.ttf / Roboto-Bold.ttf / '
            'DroidSansMono.ttf / DroidSansFallback.ttf）。\n'
            '请设置 UE_ENGINE_ROOT（或 TESTPLATFORM_UE_ENGINE）指向 Unreal Engine 根目录，例如：\n'
            '    $env:UE_ENGINE_ROOT = "<你的 UE 引擎根目录>"\n'
            '也可以直接设置 HOLO_FONT_DIR 指向 <引擎>/Engine/Content/Slate/Fonts。')
    return FD

def font_paths():
    """返回 {'sans','sans_bold','mono','cjk'} 四个字体文件路径。"""
    global _font_cache
    if not _font_cache:
        d = require_fonts()
        _font_cache = {
            'sans': os.path.join(d, 'Roboto-Regular.ttf'),
            'sans_bold': os.path.join(d, 'Roboto-Bold.ttf'),
            'mono': os.path.join(d, 'DroidSansMono.ttf'),
            'cjk': os.path.join(d, 'DroidSansFallback.ttf'),
        }
    return _font_cache

# ---------------- colors ----------------
def C(h, a=1.0):
    h = h.lstrip('#')
    return (int(h[0:2],16), int(h[2:4],16), int(h[4:6],16), int(round(a*255)))
def Q(argb):
    'QML #AARRGGBB -> RGBA tuple'
    h = argb.lstrip('#')
    return (int(h[2:4],16), int(h[4:6],16), int(h[6:8],16), int(h[0:2],16))
CYAN=(34,211,238); TEAL=(45,212,191); AMBER=(245,158,11); AMBER_L=(251,191,36)
T_WHITE=(255,255,255); T_MAIN=(238,248,255); T_SUB=(143,178,204); T_MUTED=(86,115,140)
GLASS=Q('#d6071322'); BORDER_GLOW=Q('#612dd4bf'); BORDER_BRIGHT=Q('#b822d3ee')
def col(c, a=1.0):
    return (c[0], c[1], c[2], int(round(a*255)))
def hexs(c):
    return '#%02x%02x%02x' % (c[0], c[1], c[2])

# ---------------- text metrics ----------------
_cov = {}
def cov(p):
    if p not in _cov:
        f = TTFont(p, lazy=True); s = set()
        for t in f['cmap'].tables: s |= set(t.cmap.keys())
        _cov[p] = s
    return _cov[p]
_fc = {}
def fnt(p, px):
    k = (p, px)
    if k not in _fc: _fc[k] = ImageFont.truetype(p, max(1, int(round(px))))
    return _fc[k]
def _face(px, bold, mono):
    fp = font_paths()
    return fp['mono'] if mono else (fp['sans_bold'] if bold else fp['sans'])
def measure(t, px, bold=False, mono=False):
    prim = _face(px, bold, mono); cp = cov(prim); tot = 0.0
    cjk = font_paths()['cjk']
    for ch in t:
        p = prim if ord(ch) in cp else cjk
        tot += fnt(p, px).getlength(ch)
    return tot

# ---------------- supersampled layer ----------------
SS = 4
class Layer:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.im = Image.new('RGBA', (w*SS, h*SS), (0,0,0,0))
    def _box(self, x0, y0, x1, y1):
        a = max(0, int(math.floor(x0)) - 3); b = max(0, int(math.floor(y0)) - 3)
        c = min(self.w, int(math.ceil(x1)) + 3); d = min(self.h, int(math.ceil(y1)) + 3)
        return (a, b, c, d)
    def _draw(self, x0, y0, x1, y1, fn):
        a, b, c, d = self._box(x0, y0, x1, y1)
        if c <= a or d <= b: return
        t = Image.new('RGBA', ((c-a)*SS, (d-b)*SS), (0,0,0,0))
        dr = ImageDraw.Draw(t)
        fn(dr, a, b)
        self.im.alpha_composite(t, dest=(a*SS, b*SS))
    def poly(self, pts, fill=None, outline=None, width=0.0):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        w = max(width, 0)
        def fn(dr, ox, oy):
            q = [((x-ox)*SS, (y-oy)*SS) for x, y in pts]
            if fill: dr.polygon(q, fill=fill)
            if outline and w > 0:
                dr.line(q + [q[0]], fill=outline, width=max(1, int(round(w*SS))), joint='curve')
        self._draw(min(xs)-w, min(ys)-w, max(xs)+w, max(ys)+w, fn)
    def line(self, pts, fill, width):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        def fn(dr, ox, oy):
            q = [((x-ox)*SS, (y-oy)*SS) for x, y in pts]
            dr.line(q, fill=fill, width=max(1, int(round(width*SS))), joint='curve')
        self._draw(min(xs)-width, min(ys)-width, max(xs)+width, max(ys)+width, fn)
    def glow_poly(self, pts, color, width=2.0, blur=4.0):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        pad = int(math.ceil(blur * 2.5 + width)) + 4
        a = max(0, int(math.floor(min(xs))) - pad); b = max(0, int(math.floor(min(ys))) - pad)
        c = min(self.w, int(math.ceil(max(xs))) + pad); d = min(self.h, int(math.ceil(max(ys))) + pad)
        if c <= a or d <= b: return
        t = Image.new('RGBA', ((c-a)*SS, (d-b)*SS), (0,0,0,0))
        q = [((x-a)*SS, (y-b)*SS) for x, y in pts]
        ImageDraw.Draw(t).line(q + [q[0]], fill=color, width=max(1, int(round(width*SS))), joint='curve')
        t = t.filter(ImageFilter.GaussianBlur(blur * SS))
        self.im.alpha_composite(t, dest=(a*SS, b*SS))
    def glow_line(self, pts, color, width=2.0, blur=4.0):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        pad = int(math.ceil(blur * 2.5 + width)) + 4
        a = max(0, int(math.floor(min(xs))) - pad); b = max(0, int(math.floor(min(ys))) - pad)
        c = min(self.w, int(math.ceil(max(xs))) + pad); d = min(self.h, int(math.ceil(max(ys))) + pad)
        if c <= a or d <= b: return
        t = Image.new('RGBA', ((c-a)*SS, (d-b)*SS), (0,0,0,0))
        q = [((x-a)*SS, (y-b)*SS) for x, y in pts]
        ImageDraw.Draw(t).line(q, fill=color, width=max(1, int(round(width*SS))), joint='curve')
        t = t.filter(ImageFilter.GaussianBlur(blur * SS))
        self.im.alpha_composite(t, dest=(a*SS, b*SS))
    def dash(self, pts, fill, width, on, off):
        # polyline dashed
        segs = []
        for i in range(len(pts)-1):
            (x0,y0),(x1,y1) = pts[i], pts[i+1]
            L = math.hypot(x1-x0, y1-y0)
            if L <= 0: continue
            n = int(L // (on+off)) + 1
            for k in range(n):
                s = k*(on+off); e = min(L, s+on)
                if s >= L: break
                segs.append(((x0+(x1-x0)*s/L, y0+(y1-y0)*s/L), (x0+(x1-x0)*e/L, y0+(y1-y0)*e/L)))
        for a, b in segs:
            self.line([a, b], fill, width)
    def rrect(self, x, y, w, h, r, fill=None, outline=None, width=0.0):
        def fn(dr, ox, oy):
            dr.rounded_rectangle([(x-ox)*SS, (y-oy)*SS, (x+w-ox)*SS, (y+h-oy)*SS],
                                 radius=r*SS, fill=fill, outline=outline,
                                 width=max(1, int(round(width*SS))) if (outline and width > 0) else 0)
        self._draw(x-width, y-width, x+w+width, y+h+width, fn)
    def circle(self, cx, cy, r, fill=None, outline=None, width=0.0):
        def fn(dr, ox, oy):
            dr.ellipse([(cx-r-ox)*SS, (cy-r-oy)*SS, (cx+r-ox)*SS, (cy+r-oy)*SS],
                       fill=fill, outline=outline,
                       width=max(1, int(round(width*SS))) if (outline and width > 0) else 0)
        self._draw(cx-r-width, cy-r-width, cx+r+width, cy+r+width, fn)
    def arc(self, cx, cy, r, a0, a1, fill, width):
        def fn(dr, ox, oy):
            dr.arc([(cx-r-ox)*SS, (cy-r-oy)*SS, (cx+r-ox)*SS, (cy+r-oy)*SS], a0, a1,
                    fill=fill, width=max(1, int(round(width*SS))))
        self._draw(cx-r-width, cy-r-width, cx+r+width, cy+r+width, fn)
    def grad_poly(self, pts, stops, diag=False):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        a, b, c, d = self._box(min(xs), min(ys), max(xs), max(ys))
        if c <= a or d <= b: return
        ww, hh = (c-a)*SS, (d-b)*SS
        arr = np.zeros((hh, ww, 4), dtype=np.float32)
        if diag:
            gy, gx = np.mgrid[0:hh, 0:ww]
            t = (gx/max(1, ww-1) + gy/max(1, hh-1)) / 2.0
        else:
            t = np.repeat(np.linspace(0, 1, hh, endpoint=False)[:, None], ww, axis=1)
        pos = [s[0] for s in stops]; cols = [s[1] for s in stops]
        for ch in range(4):
            arr[:, :, ch] = np.interp(t, pos, [cc[ch] for cc in cols])
        g = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
        m = Image.new('L', (ww, hh), 0)
        ImageDraw.Draw(m).polygon([((x-a)*SS, (y-b)*SS) for x, y in pts], fill=255)
        g.putalpha(ImageChops.multiply(g.getchannel('A'), m))
        self.im.alpha_composite(g, dest=(a*SS, b*SS))
    def ellipse(self, cx, cy, rx, ry, fill=None, outline=None, width=0.0):
        def fn(dr, ox, oy):
            dr.ellipse([(cx-rx-ox)*SS, (cy-ry-oy)*SS, (cx+rx-ox)*SS, (cy+ry-oy)*SS],
                       fill=fill, outline=outline,
                       width=max(1, int(round(width*SS))) if (outline and width > 0) else 0)
        self._draw(cx-rx-width, cy-ry-width, cx+rx+width, cy+ry+width, fn)
    def arc_e(self, cx, cy, rx, ry, a0, a1, fill, width):
        def fn(dr, ox, oy):
            dr.arc([(cx-rx-ox)*SS, (cy-ry-oy)*SS, (cx+rx-ox)*SS, (cy+ry-oy)*SS], a0, a1,
                    fill=fill, width=max(1, int(round(width*SS))))
        self._draw(cx-rx-width, cy-ry-width, cx+rx+width, cy+ry+width, fn)
    def grad_poly(self, pts, stops, diag=False, yr=None):
        xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
        a, b, c, d = self._box(min(xs), min(ys), max(xs), max(ys))
        if c <= a or d <= b: return
        ww, hh = (c-a)*SS, (d-b)*SS
        arr = np.zeros((hh, ww, 4), dtype=np.float32)
        gy, gx = np.mgrid[0:hh, 0:ww]
        if diag:
            t = (gx/max(1, ww-1) + gy/max(1, hh-1)) / 2.0
        elif yr is not None:
            y0, y1 = yr
            yy = (gy / SS) + b
            t = np.clip((yy - y0) / max(1e-6, (y1 - y0)), 0.0, 1.0)
        else:
            t = gy / max(1, hh-1)
        pos = [s[0] for s in stops]; cols = [s[1] for s in stops]
        for ch in range(4):
            arr[:, :, ch] = np.interp(t, pos, [cc[ch] for cc in cols])
        g = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
        m = Image.new('L', (ww, hh), 0)
        ImageDraw.Draw(m).polygon([((x-a)*SS, (y-b)*SS) for x, y in pts], fill=255)
        g.putalpha(ImageChops.multiply(g.getchannel('A'), m))
        self.im.alpha_composite(g, dest=(a*SS, b*SS))
    def radial(self, cx, cy, rx, ry, c0, c1):
        a, b, c, d = self._box(cx-rx, cy-ry, cx+rx, cy+ry)
        if c <= a or d <= b: return
        ww, hh = (c-a)*SS, (d-b)*SS
        gy, gx = np.mgrid[0:hh, 0:ww]
        dx = (gx/SS + a - cx) / max(1e-6, rx); dy = (gy/SS + b - cy) / max(1e-6, ry)
        t = np.clip(np.sqrt(dx*dx + dy*dy), 0.0, 1.0)
        arr = np.zeros((hh, ww, 4), dtype=np.float32)
        for ch in range(4):
            arr[:, :, ch] = c0[ch] + (c1[ch]-c0[ch])*t
        self.im.alpha_composite(Image.fromarray(np.clip(arr,0,255).astype(np.uint8), 'RGBA'), dest=(a*SS, b*SS))
    def finish(self):
        return self.im.resize((self.w, self.h), Image.LANCZOS)

def quad(p0, c, p1, n=72):
    out = []
    for i in range(n+1):
        t = i/n
        out.append(((1-t)**2*p0[0] + 2*(1-t)*t*c[0] + t*t*p1[0],
                    (1-t)**2*p0[1] + 2*(1-t)*t*c[1] + t*t*p1[1]))
    return out

# ---------------- layout registry ----------------
TEXTS = []
REGIONS = []
def add_region(name, x, y, w, h, tex):
    REGIONS.append({'name': name, 'x': x, 'y': y, 'w': w, 'h': h, 'tex': tex})
def add_text(region, t, x, yc, px, color, bold=False, mono=False, align='L', w=None, wrap=False, hh=None, hidden=False):
    m = measure(t, px, bold, mono)
    if w is None: w = m + 8
    if hh is None: hh = 1.2*px
    item = {'r': region, 't': t, 'x': round(x, 2), 'y': round(yc - 0.6*px, 2),
            'w': round(w, 2), 'h': round(hh, 2), 'px': px, 'c': hexs(color),
            'b': bool(bold), 'm': bool(mono), 'a': align, 'wrap': bool(wrap)}
    if hidden:
        item['hidden'] = True
    TEXTS.append(item)
    return m
def add_para(region, t, x, y, w, h, px, color, mono=False):
    TEXTS.append({'r': region, 't': t, 'x': round(x, 2), 'y': round(y, 2), 'w': round(w, 2),
                  'h': round(h, 2), 'px': px, 'c': hexs(color), 'b': False, 'm': bool(mono),
                  'a': 'L', 'wrap': True})

# ---------------- shared shape helpers ----------------
def holo_panel(L, w, h, c=10, fill=GLASS, border=BORDER_GLOW, bw=1.0):
    pts = [(c,0),(w,0),(w,h-c),(w-c,h),(0,h),(0,c)]
    # 外投影 + 纯净深海黑蓝磨砂基底（Alpha 68%~76%，避免过透被底图冲脏）
    L.glow_poly([(x, y + 6.0) for (x, y) in pts], Q('#8c000000'), width=4.0, blur=8.0)
    L.grad_poly(pts, [(0.0, Q('#ae071324')), (0.45, Q('#ba050e1c')), (1.0, Q('#c4040b16'))], yr=(0.0, float(h)))
    # 极窄内发光（宽 10px，极淡青色 8%）
    L.glow_poly(pts, Q('#1422d3ee'), width=6.0, blur=4.5)
    # 常规青绿玻璃边框 + 顶部高光描边（#B4F5FF 65% -> #22D3EE 15%）
    L.poly(pts, outline=Q('#592dd4bf'), width=bw)
    L.line([(c + 2.0, 0.8), (w * 0.55, 0.8)], Q('#a6b4f5ff'), 1.1)
    L.line([(w * 0.55, 0.8), (w - 2.0, 0.8)], Q('#3822d3ee'), 1.0)
    # 精致发光折角点缀
    L.glow_line([(0.5, c + 12.0), (0.5, c), (c, 0.5), (c + 14.0, 0.5)], Q('#7822d3ee'), width=2.0, blur=2.0)
    L.line([(0.5, c + 12.0), (0.5, c), (c, 0.5), (c + 14.0, 0.5)], Q('#d080f2ff'), 1.4)
    L.glow_line([(w - c - 14.0, h - 0.5), (w - c, h - 0.5), (w - 0.5, h - c), (w - 0.5, h - c - 12.0)], Q('#662dd4bf'), width=2.0, blur=2.0)
    L.line([(w - c - 14.0, h - 0.5), (w - c, h - 0.5), (w - 0.5, h - c), (w - 0.5, h - c - 12.0)], col(TEAL), 1.4)

def pill(L, x, y, w, h, active=False, teal=False, amber=False, muted=False):
    if active:
        fill = Q('#36f59e0b') if amber else (Q('#332dd4bf') if teal else Q('#4a22d3ee'))
        border = col(AMBER_L) if amber else (col(TEAL) if teal else col(CYAN))
        glow_c = Q('#66f59e0b') if amber else (Q('#662dd4bf') if teal else Q('#7022d3ee'))
        bw = 1.3
    else:
        fill = Q('#70050e1a') if muted else Q('#7e061626')
        border = Q('#4a56738c') if muted else Q('#7022d3ee')
        glow_c = None
        bw = 1.0
    if glow_c:
        L.glow_poly([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], glow_c, width=1.8, blur=2.5)
    L.rrect(x, y, w, h, 3, fill=fill, outline=border, width=bw)
    if active:
        return col(AMBER_L) if amber else (col(TEAL) if teal else col(T_WHITE))
    return col(T_SUB) if muted else col(T_MAIN)

def seg_ctrl(L, x, y, w, h, items, sel, region, mono=False):
    L.rrect(x, y, w, h, 3, fill=Q('#76040c18'), outline=Q('#3822d3ee'), width=1)
    n = len(items); iw = (w-2)/n
    for i, it in enumerate(items):
        ix = x + 1 + i*iw; iy = y + 1; ih = h - 2
        if i == sel:
            L.rrect(ix, iy, iw, ih, 2, fill=Q('#3d22d3ee'), outline=col(CYAN), width=1)
        add_text(region, it, ix, y + h/2, 10, T_WHITE if i == sel else T_SUB,
                 bold=(i == sel), mono=mono, align='C', w=iw)

def checkbox(L, x, yc, label, checked, region, mono=False):
    by = yc - 6
    L.rrect(x, by, 12, 12, 2, fill=Q('#2a2dd4bf') if checked else C('#050e1a'),
            outline=col(TEAL) if checked else col(T_MUTED), width=1)
    if checked:
        L.line([(x+2.6, yc+0.2), (x+5.0, yc+2.6), (x+9.4, yc-3.0)], col(TEAL), 1.4)
    add_text(region, label, x + 18, yc, 10, T_SUB, mono=mono)

def section_title(L, x, y, num, cn, en, region):
    L2 = None
    add_text(region, num, x, y + 12, 16, CYAN, bold=True, mono=True)
    nx = x + measure(num, 16, True, True) + 6
    add_text(region, cn, nx, y + 6.5, 12, T_WHITE, bold=True)
    add_text(region, en, nx, y + 18.5, 8, T_SUB, mono=True)

def trapezoid(L, x, y, w, h, inset):
    pts = [(x,y),(x+w,y),(x+w-inset,y+h),(x+inset,y+h)]
    L.grad_poly(pts, [(0.0, Q('#ba071324')), (1.0, Q('#c8040b16'))])
    L.poly(pts, outline=BORDER_GLOW, width=1.0)
    L.line([(x+inset, y+h-0.5), (x+w-inset, y+h-0.5)], BORDER_BRIGHT, 1.8)

def para_button(L, x, y, w, h, primary):
    dx = h * 0.287
    pts = [(x+dx,y),(x+w,y),(x+w-dx,y+h),(x,y+h)]
    if primary:
        L.glow_poly(pts, Q('#aa22d3ee'), width=3.2, blur=5.0)
        stops = [(0.0, Q('#8822d3ee')), (1.0, Q('#b52dd4bf'))]
        L.grad_poly(pts, stops, diag=True)
        L.poly(pts, outline=Q('#e8c8fbff'), width=1.8)
        L.line([(x+dx+4.0, y+1.2), (x+w-4.0, y+1.2)], Q('#80ffffff'), 1.0)
    else:
        L.glow_poly(pts, Q('#4422d3ee'), width=1.8, blur=3.0)
        L.grad_poly(pts, [(0.0, Q('#740a1d32')), (1.0, Q('#84061220'))], yr=(float(y), float(y+h)))
        L.poly(pts, outline=Q('#a822d3ee'), width=1.15)

def magnifier(L, cx, cy, r, color, width=1.3):
    L.circle(cx, cy, r, outline=color, width=width)
    L.line([(cx + r*0.72, cy + r*0.72), (cx + r*1.75, cy + r*1.75)], color, width)

def star(L, cx, cy, r, color):
    pts = []
    for i in range(10):
        a = -math.pi/2 + i*math.pi/5
        rr = r if i % 2 == 0 else r*0.42
        pts.append((cx + rr*math.cos(a), cy + rr*math.sin(a)))
    L.poly(pts, fill=color)

print('helpers ready')