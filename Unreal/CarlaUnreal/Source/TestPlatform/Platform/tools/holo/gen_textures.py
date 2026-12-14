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

def section_title2(L, x, y, num, cn, region, en=None, center_x=None):
    """编号 + 中文标题（+ 可选的英文副标题）。

    **所有带编号的卡片标题都走这一个入口** —— 样式只有这一份：编号是 H2
    档的青绿等宽粗体，中文标题是 H2 档的近白粗体，谁都不自己另立一套。

    英文副标题是可选的，而且已经不出现在界面上了：每个功能是一张带编号的
    卡片，编号下面不再挂英文解释。这条登记本身必须留着 —— 140 条文本就是
    UMG 文本块的索引契约（layout.json -> UMG 树 -> C++），删掉会让后面的
    索引整体错位。真正让它消失的是 'hidden' 标记：apply_layout.py 读到它
    就把对应的 TextBlock 置成 Collapsed，预览图也跳过它。

    车辆台那条标题（02）没有英文副标题：它复用两条已经空着的登记（徽章
    文本与槽内占位文本），只够放编号与中文两行；英文行本来就不可见，少
    一条不影响界面。
    """
    num_w = measure(num, H2, True, True)
    cn_w = measure(cn, H2, True)
    if center_x is not None:
        # 「编号 + 间隔 + 中文」这一组以 center_x 为中心水平居中（02 标题骑在
        # 视口底部那个向下凸的梯形里，梯形左右对称，标题也得居中）。
        x = center_x - (num_w + 8 + cn_w) / 2.0
    add_text(region, num, x, y + 12, H2, H3C, bold=True, mono=True)
    nx = x + num_w + 8
    add_text(region, cn, nx, y + 12, H2, H2C, bold=True)
    if en is not None:
        add_text(region, en, nx, y + 29, C, B2C, mono=True, hidden=True)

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
# 出来（上一轮就是矩形开洞 730 高、贴图 692 高，底下漏了 38px）。
VIEW_W, VIEW_H = 1012, 642
VIEW_RX, VIEW_RY = 428, 86
# 主体高度 598，底留 44px 给向下凸的梯形（02 主车模型配置标题）。
VIEW_BODY_H = 598          # 主体按 1000x440 的设计坐标映射到这个高度
# 底部那个向下凸的梯形：上沿贴着底边内凹弧线，02 标题住在里面。
TRAP_BOTTOM_Y = 632.0
TRAP_TOP_X = (331.0, 681.0)
TRAP_BOTTOM_X = (375.0, 637.0)

def view_curve_edges():
    sx = lambda v: v / 1000.0 * VIEW_W
    sy = lambda v: v / 440.0 * VIEW_BODY_H
    d_top, d_bot, d_side = 14.0, 14.0, 16.0
    o_top = [(sx(x), sy(y)) for x, y in quad((20, 2), (500, 2 + 2 * d_top), (980, 2), 48)]
    o_right = [(sx(x), sy(y)) for x, y in quad((998, 20), (998 - 2 * d_side, 220), (998, 420), 48)]
    o_bot = [(sx(x), sy(y)) for x, y in quad((980, 438), (500, 438 - 2 * d_bot), (20, 438), 48)]
    o_left = [(sx(x), sy(y)) for x, y in quad((2, 420), (2 + 2 * d_side, 220), (2, 20), 48)]

    i_top = [(sx(x), sy(y)) for x, y in quad((25, 8), (500, 8 + 2 * d_top), (975, 8), 48)]
    i_right = [(sx(x), sy(y)) for x, y in quad((992, 25), (992 - 2 * d_side, 220), (992, 415), 48)]
    i_bot = [(sx(x), sy(y)) for x, y in quad((975, 432), (500, 432 - 2 * d_bot), (25, 432), 48)]
    i_left = [(sx(x), sy(y)) for x, y in quad((8, 415), (8 + 2 * d_side, 220), (8, 25), 48)]
    return (
        {'top': o_top, 'right': o_right, 'bottom': o_bot, 'left': o_left},
        {'top': i_top, 'right': i_right, 'bottom': i_bot, 'left': i_left},
    )

def view_body_polys():
    oe, ie = view_curve_edges()
    outer = oe['top'] + oe['right'] + oe['bottom'] + oe['left']
    inner = ie['top'] + ie['right'] + ie['bottom'] + ie['left']
    return (outer, inner)

def view_trap_poly():
    # 上沿采样底边外框在同一区间的向内凹曲线，避免与底边接缝错开或重描。
    top_pts = []
    for k in range(25):
        x = TRAP_TOP_X[0] + (TRAP_TOP_X[1] - TRAP_TOP_X[0]) * (k / 24.0)
        x_norm = x / VIEW_W * 1000.0
        t = (x_norm - 20.0) / 960.0
        y_norm = 438.0 - 4.0 * 14.0 * t * (1.0 - t)
        top_pts.append((x, y_norm / 440.0 * VIEW_BODY_H))
    return top_pts + [(TRAP_BOTTOM_X[1], TRAP_BOTTOM_Y), (TRAP_BOTTOM_X[0], TRAP_BOTTOM_Y)]

# =============== 0. background ===============
def gen_bg():
    w, h = 1920, 1080
    arr = np.zeros((h, w, 4), dtype=np.float32)
    # 黑曜石深蓝基底（#030914 -> #051222，暗黑蓝占比 >85%，避免亮青叠加亮背景发灰）
    stops = [(0.0, _Ccol('#030914')), (0.55, _Ccol('#040d1a')), (1.0, _Ccol('#051222'))]
    ys = np.linspace(0, 1, h, endpoint=False)
    for ch in range(3):
        arr[:, :, ch] = np.interp(ys, [s[0] for s in stops], [s[1][ch] for s in stops])[:, None]
    # 极克制的环境微光（仅作深层氛围，不抢卡片前景）
    yy, xx = np.mgrid[0:h, 0:w]
    def add_glow_pool(gx, gy, rx, ry, rgb, strength):
        d2 = ((xx - gx) / rx) ** 2 + ((yy - gy) / ry) ** 2
        g = np.exp(-2.4 * d2) * strength
        for ch in range(3):
            arr[:, :, ch] += rgb[ch] * g
    add_glow_pool(930.0, 40.0, 460.0, 110.0, (24.0, 175.0, 215.0), 0.08)
    add_glow_pool(934.0, 420.0, 620.0, 360.0, (20.0, 145.0, 195.0), 0.06)
    # Top-Heavy Scrim：上半区压暗亮天空（72%->58%），下半区保留海面/城景通透感（56%->48%）
    alpha_stops = [(0.0, 184.0), (0.35, 166.0), (0.70, 142.0), (1.0, 128.0)]
    arr[:, :, 3] = np.interp(ys, [s[0] for s in alpha_stops], [s[1] for s in alpha_stops])[:, None]
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
    ov = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    step = 44; cx = w / 2; cy = h * 0.42; maxR = math.sqrt(cx * cx + cy * cy)
    for x in range(0, w + 1, step):
        a = 0.04 * (1 - abs(x - cx) / maxR) * 0.50
        if a > 0: d.line([(x, 0), (x, h)], fill=col(CYAN, a), width=1)
    for y in range(0, h + 1, step):
        a = 0.04 * (1 - abs(y - cy) / (h / 2)) * 0.50
        if a > 0: d.line([(0, y), (w, y)], fill=col(CYAN, a), width=1)
    im.alpha_composite(ov)
    arr = np.asarray(im).copy().astype(np.float32)
    # 开洞 + 边缘羽化（14px 高斯羽化，靠近视口柔和过渡至完全透明）
    _, inner = view_body_polys()
    hole_ss = Image.new('L', (w * SS, h * SS), 0)
    ImageDraw.Draw(hole_ss).polygon([((VIEW_RX + x) * SS, (VIEW_RY + y) * SS) for x, y in inner], fill=255)
    hole = hole_ss.resize((w, h), Image.LANCZOS)
    feather = hole.filter(ImageFilter.GaussianBlur(10.0))
    hole_f = np.maximum(np.asarray(hole, dtype=np.float32) / 255.0,
                        np.asarray(feather, dtype=np.float32) / 255.0 * 0.72)
    arr[:, :, 3] = np.clip(arr[:, :, 3] * (1.0 - hole_f), 0.0, 255.0)
    im = Image.fromarray(arr.astype(np.uint8), 'RGBA')
    save('T_HoloBg', im)
    add_region('Bg', 0, 0, w, h, 'T_HoloBg')

# =============== 1. header ===============
def gen_header():
    w, h = 1860, 54
    RX, RY = 30, 10
    L = Layer(w, h)
    # ---- 顶栏左上角：三枚页签 --------------------------------------------
    # 样式照运营方给的参考图：激活项白字粗体 + 底部一条青绿色
    # 下划线，未激活项灰字，页签之间一条细竖分隔线。
    # 下划线不能烤进贴图（页签要能换），由座舱运行时画；竖分隔线是静态的，烤进贴图。
    tab_x = 16
    tab_layout = []
    for i, name in enumerate(TAB_NAMES):
        tw2 = measure(name, H2, True)
        TABS.append((name, tab_x, tw2))
        tab_layout.append((name, tab_x, tw2))
        # 页签矩形（点击热区）不变；边框改由座舱运行时画 —— 运营方要的是每个
        # 页签各自有完整的四周边框，而且颜色要随状态变（常态暗青灰、悬停/选中
        # 提亮），烤进贴图就换不了。所以贴图里那条竖分隔线去掉了。
        hs('HoloTab%d' % i, RX, RY, tab_x - 9, 8, tw2 + 18, 40)
        # 运行时画的边框在矩形里内缩 2px：相邻两个框之间因此留 4px 缝，否则
        # 右边界和左边界会贴成一条线，看不出「各自有四边」。
        hs('HoloTabFrame%d' % i, RX, RY, tab_x - 7, 10, tw2 + 14, 36)
        # 激活页签底部那条 2px 强调条：由座舱运行时画在真正激活的那一枚下面，
        # 现在贴在边框的底边上，宽度和边框一致。
        hs('HoloTabUnderline%d' % i, RX, RY, tab_x - 7, 44, tw2 + 14, 2)
        tab_x += tw2 + 18
    # ---- 顶栏左上角：整块清空（运营方的要求） ----------------------------
    # 六边形标志、三行 CARLA 字、「场景配置器 · 运行中」药丸（含圆点和左边
    # 那道青色短横线）、「● 后端目录实时同步」全都不要了。
    # 三行 CARLA 字的文本块（T000..T002）没有随它们一起消失：页签就是用这三个块做的
    # （运营方把字样删了，但登记必须留着 —— 140 条文本是索引契约），
    # 所以就地复用，不在末尾追加新索引：契约不能破，也不能插队。
    # 「场景配置器 · 运行中」（T003）与「● 后端目录实时同步」（T006）
    # 的登记保留（同样是索引契约），只打 hidden 标记；UMG 侧由 apply_layout.py 收成 Collapsed。
    add_text('Header', TAB_NAMES[0], tab_layout[0][1], 28, H2, H1C, bold=True)
    add_text('Header', TAB_NAMES[1], tab_layout[1][1], 28, H2, B2C)
    add_text('Header', TAB_NAMES[2], tab_layout[2][1], 28, H2, B2C)
    sw = measure('场景配置器 · 运行中', C) + 24
    add_text('Header', '场景配置器 · 运行中', 240, 27, C, TEAL, align='C', w=sw, hidden=True)
    # ---- 顶栏左上角：三枚页签（场景配置 / 场景库 / AI创建） ----------------
    # 样式照运营方给的参考图：激活项白字粗体 + 底部一条青绿色下划线，未激活
    # 项灰字，页签之间一条细竖分隔线。
    # 下划线不能烤进贴图（选中项要能换），由座舱运行时画；文字必须是 UMG 的
    # 文本块（要能换颜色与字重），就地用上面那三个空出来的文本块（T000..T002）。
    bx, bw = 650, 560
    t_pts = [(bx, 1), (bx + bw, 1), (bx + bw - 22, 53), (bx + 22, 53)]
    L.glow_poly(t_pts, Q('#6022d3ee'), width=2.4, blur=4.0)
    trapezoid(L, bx, 1, bw, 52, 22)
    L.glow_line([(bx + 26, 52.5), (bx + bw - 26, 52.5)], Q('#b822d3ee'), width=2.4, blur=3.5)
    L.line([(bx + 36, 52.5), (bx + bw - 36, 52.5)], Q('#d0a5f3ff'), 1.5)
    # 顶栏翼展科幻细导光条
    L.line([(330, 27), (bx - 16, 27)], Q('#3a22d3ee'), 1.0)
    L.line([(bx + bw + 16, 27), (1560, 27)], Q('#3a22d3ee'), 1.0)
    add_text('Header', 'CARLA 自动驾驶云端仿真测试中心', bx, 19, H1, H1C, bold=True, align='C', w=bw)
    # 顶栏的 SERVER 行：这里只放一个不说谎的占位。真实端点与连接状态由后端上报，
    # 运行时由 TestPlatformHoloHost::RefreshTexts() 用 SetText 覆盖（格式
    # "● SERVER <endpoint> · <state>"，未连接时 endpoint 是 "—"）。
    # 这里曾经烘焙的 "127.0.0.1:2000 | REAL-TIME SYNC" 是一句静态谎报：它写死了
    # 一个面板并不假设的端点，还在模拟器不在的时候一直宣称实时同步。
    add_text('Header', '● 后端 — · 会话 — · 同步模式 —', bx, 40, C, B2C, mono=True, align='C', w=bw)
    add_text('Header', '● 后端目录实时同步', 380, 27, C, CC, mono=True, hidden=True)
    w2 = measure('进入 CARLA 世界 →', B1, True) + 40
    w1 = measure('载入预设', B1, True) + 40
    x2 = w - w2; x1 = x2 - 10 - w1
    para_button(L, x1, 10, w1, 34, False)
    para_button(L, x2, 10, w2, 34, True)
    add_text('Header', '载入预设', x1, 27, B1, H2C, bold=True, align='C', w=w1)
    add_text('Header', '进入 CARLA 世界 →', x2, 27, B1, H1C, bold=True, align='C', w=w2)
    hs('HeaderReload', RX, RY, x1, 10, w1, 34)
    hs('HeaderEnterWorld', RX, RY, x2, 10, w2, 34)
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
    """The frames of the map cards.

    A card is a picture of a level with a name under it, so the frame has to
    stay empty in the middle: the cockpit draws the screenshot and the label
    on top of it. Two variants: the dim one, and the selected one.
    """
    w, h = 652, 396   # 2x of the 326x198 idle card in design space
    for name, active in (('T_MapCardIdle', False), ('T_MapCardActive', True)):
        L = Layer(w, h)
        pts = [(12, 3), (w - 3, 3), (w - 3, h - 12), (w - 12, h - 3), (3, h - 3), (3, 12)]
        if active:
            L.grad_poly(pts, [(0.0, Q('#ae0a223a')), (0.5, Q('#b8061426')), (1.0, Q('#c4040d1a'))], yr=(3.0, float(h - 3)))
            L.poly(pts, outline=Q('#ff38e8ff'), width=3.2)
            L.line([(22, 4.5), (w - 14, 4.5)], Q('#b0c8fbff'), 1.6)
            # 选中卡内侧四角折角光标
            L.line([(6, 38), (6, 14), (14, 6), (42, 6)], Q('#ffffffff'), 2.6)
            L.line([(w - 42, 6), (w - 6, 6), (w - 6, 38)], Q('#d022d3ee'), 2.2)
            L.line([(6, h - 38), (6, h - 6), (42, h - 6)], Q('#d022d3ee'), 2.2)
            L.line([(w - 42, h - 6), (w - 14, h - 6), (w - 6, h - 14), (w - 6, h - 38)], Q('#ffffffff'), 2.6)
        else:
            L.grad_poly(pts, [(0.0, Q('#a6071324')), (1.0, Q('#b8040b16'))], yr=(3.0, float(h - 3)))
            L.poly(pts, outline=Q('#4e22d3ee'), width=2.2)
            L.line([(18, 4.5), (w - 14, 4.5)], Q('#2822d3ee'), 1.0)
        save(name, L.finish())



def gen_viewport():
    # 视口比原来矮 38px：地图预览让出空间，车辆卡才有地方挂一整档标题带
    # （运营方的要求：车辆卡的标题要和其它卡片标题同样大小）。
    w, h = VIEW_W, VIEW_H
    RX, RY = VIEW_RX, VIEW_RY
    base = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    L = Layer(w, h)
    sx = lambda v: v / 1000.0 * w
    sy = lambda v: v / 440.0 * VIEW_BODY_H
    # 四边向中心内凹的科幻全息框（上/下/左/右均以 quad 曲线向内收拢），与 T_HoloBg
    # 4x 超采样开洞完全同源。
    oe, _ = view_curve_edges()
    outer, inner = view_body_polys()
    L.glow_poly(outer, Q('#6822d3ee'), width=2.8, blur=4.5)
    L.poly(outer, outline=Q('#aa22d3ee'), width=1.6)
    L.poly(inner, outline=Q('#482dd4bf'), width=1.0)
    # ---- 底部向下凸的梯形：02 标题的底板 --------------------------------
    # 梯形上沿贴着底边外框曲线，只画左斜边、底边、右斜边，避免重描曲线接缝。
    trap = view_trap_poly()
    L.grad_poly(trap, [(0.0, Q('#740c243e')), (1.0, Q('#84061222'))], yr=(TRAP_BOTTOM_Y - 38.0, TRAP_BOTTOM_Y))
    L.glow_line([trap[0], trap[-1], trap[-2], trap[-3]], Q('#7822d3ee'), width=2.2, blur=3.2)
    L.line([trap[0], trap[-1], trap[-2], trap[-3]], Q('#b822d3ee'), 1.6)
    for path in [
        oe['left'][-8:] + oe['top'][:8],
        oe['top'][-8:] + oe['right'][:8],
        oe['right'][-8:] + oe['bottom'][:8],
        oe['bottom'][-8:] + oe['left'][:8],
    ]:
        L.glow_line(path, Q('#9022d3ee'), width=3.0, blur=3.0)
        L.line(path, Q('#e0b8fbff'), 2.2)
    # 顶边与左右两侧中心向内凹处加一段青色微光强调。
    L.glow_line(oe['top'][14:35], Q('#7822d3ee'), width=2.4, blur=2.8)
    L.line(oe['top'][14:35], col(CYAN), 1.8)
    L.glow_line(oe['left'][15:34], Q('#8022d3ee'), width=2.6, blur=3.0)
    L.line(oe['left'][15:34], Q('#d080f2ff'), 2.0)
    L.glow_line(oe['right'][15:34], Q('#8022d3ee'), width=2.6, blur=3.0)
    L.line(oe['right'][15:34], Q('#d080f2ff'), 2.0)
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
        L.poly(end_quad, fill=Q('#5c104960'), outline=Q('#7822d3ee'), width=1.15)

    # 3) B 面连续弧形正立面（高约 24px 的深青玻璃铭牌带）
    L.grad_poly(
        out_top_lr + out_bot_rl,
        [(0.0, Q('#7c0c2e48')), (0.5, Q('#88071d32')), (1.0, Q('#94051324'))],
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
        [(0.0, Q('#680b2742')), (0.55, Q('#78081b30')), (1.0, Q('#8605101e'))],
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
            [(0.0, Q('#3422d3ee')), (0.48, Q('#1822d3ee')), (1.0, Q('#0a08182a'))],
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
            section_title2(L, 0, 592.15, '02', '主车模型配置', 'Viewport',
                           center_x=(TRAP_TOP_X[0] + TRAP_TOP_X[1]) / 2.0)
        else:
            add_text('Pedestal', '3D SLOT', px, top2 + 22, C, CC, mono=True, align='C', w=pw2, hidden=True)

        # 车名落在 B 面加厚立面上，角度随扇区切向（颜色仍由运行时 SetEmphasis 刷）。
        add_text('Pedestal', nm, bm_x - b_len * 0.5, bm_y, B2, B2C, align='C', w=b_len)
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
    # 气象控制仓拉宽至 1012（RX=428..1440，与上方 02 展台及主视口同宽对齐），
    # 高度保持 156 使底边仍与左右栏齐平 1058。
    # 左侧为 184x100 全息地平线太阳穹顶；右侧为单行紧凑双列 8 条滑条（标签|轨道|数值）。
    w, h = 1012, 156
    RX, RY = 428, 902
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 12, 7, '03', '环境与气象控制仓', 'Weather', 'ENVIRONMENT & WEATHER CONTROL')
    L.line([(12, 37.5), (w - 12, 37.5)], Q('#3222d3ee'), 0.9)

    # 保持 140 条文本索引契约（T066..T072 全部保留并打 hidden 标记，改由 Slate 实时渲染）
    rw = measure('恢复默认', B1) + 20
    add_text('Weather', '恢复默认', 1000 - rw, 19, B1, H2C, align='C', w=rw, hidden=True)
    add_text('Weather', '9 项参数 · 松开鼠标后下发', 440, 19, C, CC, align='R', w=160, hidden=True)
    # 标题行右侧三控件：下拉 168×24 / 输入框 216×24 / 确认 72×24，间距 8，右内边距 16
    hs('WeatherPresetDropdown', RX, RY, 524, 7, 168, 24)
    hs('WeatherCustomName', RX, RY, 700, 7, 216, 24)
    hs('WeatherCustomConfirm', RX, RY, 924, 7, 72, 24)

    # ---- 左侧：全息地平线太阳穹顶（184×100，位于 x0=16, y0=40） -----------------
    x0, y0, iw2, ih2 = 16.0, 40.0, 184.0, 100.0
    cx = x0 + 92.0
    cy = y0 + 76.0          # 地平线基准 y=116
    R_dome = 56.0
    deg = 45
    rad_sun = math.radians(180.0 + deg)
    px = cx + R_dome * math.cos(rad_sun)
    py = cy + R_dome * math.sin(rad_sun)

    # 1) 地面透视罗盘环（建立天空穹顶 + 地面方位立体感）
    L.ellipse(cx, cy, 64.0, 9.0, outline=Q('#3322d3ee'), width=1.0)
    # 2) 地平线基准线（中点最亮，向两端透明渐隐）
    hx0, hx1 = x0 + 12.0, x0 + 172.0
    n_seg = 32
    for k in range(n_seg):
        t0, t1 = k / n_seg, (k + 1) / n_seg
        a0 = 0.55 * math.sin(math.pi * t0)
        a1 = 0.55 * math.sin(math.pi * t1)
        px0, px1 = hx0 + (hx1 - hx0) * t0, hx0 + (hx1 - hx0) * t1
        L.line([(px0, cy), (px1, cy)], col(CYAN, 0.5 * (a0 + a1)), 1.0)

    # 3) 主穹顶轨道（上半圆虚线）
    dome_pts = [(cx + R_dome * math.cos(math.radians(180.0 + 180.0 * k / 64.0)),
                 cy + R_dome * math.sin(math.radians(180.0 + 180.0 * k / 64.0))) for k in range(65)]
    L.dash(dome_pts, Q('#3d22d3ee'), 1.2, 3.5, 3.5)

    # 4) 外圈微刻度（每 15° 一根短刻度，主方位 45° 步长略长）
    for dt in range(0, 181, 15):
        a = math.radians(180.0 + dt)
        r0 = 60.0
        r1 = 64.0 if dt % 45 == 0 else 62.0
        col_t = Q('#7a8fb2cc') if dt % 45 == 0 else Q('#598fb2cc')
        L.line([(cx + r0 * math.cos(a), cy + r0 * math.sin(a)),
                (cx + r1 * math.cos(a), cy + r1 * math.sin(a))], col_t, 1.0)

    # 5) 已走过轨迹弧（左端地平线 -> 当前太阳位置，青 -> 琥珀渐变）
    prog_pts = [(cx + R_dome * math.cos(math.radians(180.0 + deg * k / 28.0)),
                 cy + R_dome * math.sin(math.radians(180.0 + deg * k / 28.0))) for k in range(29)]
    L.glow_line(prog_pts, Q('#55f59e0b'), width=3.0, blur=2.6)
    for k in range(len(prog_pts) - 1):
        t = k / 27.0
        c_col = (int(34 + (245 - 34) * t), int(211 + (158 - 211) * t),
                 int(238 + (11 - 238) * t), int(255 * (0.15 + 0.70 * t)))
        L.line([prog_pts[k], prog_pts[k + 1]], c_col, 2.0)

    # 6) 体积光锥（从太阳向地面中心投射柔和扇形光束，替代生硬黄棍）
    cone_pts = [
        (px, py),
        (cx - 15.0, cy + 2.0),
        (cx + 15.0, cy + 2.0),
    ]
    L.grad_poly(cone_pts, [
        (0.0, Q('#48fbbf24')),
        (0.42, Q('#1022d3ee')),
        (1.0, Q('#0022d3ee')),
    ], yr=(py, cy + 2.0))
    # 光锥轴心极细虚线 + 地面落点光斑
    L.dash([(px, py), (cx, cy)], Q('#66fbbf24'), 0.8, 2.5, 2.5)
    L.radial(cx, cy + 1.0, 18.0, 5.0, Q('#30fbbf24'), (251, 191, 36, 0))

    # 7) 太阳发光节点（三层：大气辉光 + 日冕 + 核心亮斑）
    L.radial(px, py, 14.0, 14.0, (245, 158, 11, 92), (245, 158, 11, 0))
    L.circle(px, py, 5.5, fill=Q('#d9fbbf24'))
    L.circle(px, py, 2.5, fill=Q('#fffffbeb'))

    # 8) 底部标注 E / 45° / W（直接烤进贴图，不占用 140 文本契约）
    def _bake_txt(txt, x_anchor, y_anchor, px_sz, rgba, anchor='mm', bold=False, mono=True):
        fp = font_paths()
        prim = fp['mono'] if mono else (fp['sans_bold'] if bold else fp['sans'])
        cjk = fp['cjk']
        cp = cov(prim)
        fo_px = px_sz * SS
        tmp_im = Image.new('RGBA', L.im.size, (0, 0, 0, 0))
        td = ImageDraw.Draw(tmp_im)
        # 预计算宽度用于非居中锚点
        total_w = sum(fnt(prim if ord(ch) in cp else cjk, fo_px).getlength(ch) for ch in txt)
        xx = x_anchor * SS - (total_w * 0.5 if anchor == 'mm' else 0.0)
        for ch in txt:
            f = fnt(prim if ord(ch) in cp else cjk, fo_px)
            td.text((xx, y_anchor * SS), ch, font=f, fill=rgba, anchor='ls')
            xx += f.getlength(ch)
        L.im.alpha_composite(tmp_im)

    _bake_txt('E', x0 + 18.0, y0 + 93.0, 8, col(T_MUTED, 0.95), anchor='mm', mono=True)
    _bake_txt('W', x0 + 166.0, y0 + 93.0, 8, col(T_MUTED, 0.95), anchor='mm', mono=True)
    _bake_txt(str(deg) + '°', cx, y0 + 92.5, 11, col(AMBER_L, 1.0), anchor='mm', bold=True, mono=True)

    # ---- 中间竖向分隔线（透明 -> 青色 18% -> 透明） ----------------------------
    vx = 216.0
    for k in range(28):
        t = k / 27.0
        va = 0.18 * math.sin(math.pi * t)
        vy0 = 46.0 + 86.0 * t
        vy1 = 46.0 + 86.0 * (t + 1.0 / 28.0)
        L.line([(vx, vy0), (vx, vy1)], col(CYAN, va), 1.0)

    presets = ['晴 · 正午', '多云 · 正午', '暴雨 · 正午', '晴 · 黄昏', '自定义']
    for i, p in enumerate(presets):
        add_text('Weather', p, 256, 19, B2, B2C, hidden=True)

    labels = ['太阳方位角', '湿滑度', '云量', '雾浓度', '降水', '风速', '路面积水', '沙尘']
    vals = [45, 0, 10, 0, 0, 10, 0, 0]
    # 右侧 2 列紧凑单行滑条区：x=232..996（宽 764），列间距 28，每列 368
    # 单行：标签 72 | 间距 8 | 轨道 240 | 间距 8 | 数值 40
    sx0, sw_total = 232.0, 764.0
    col_gap = 28.0
    cw = (sw_total - col_gap) / 2.0    # 368
    track_w = 240.0
    for i in range(8):
        r, c = i // 2, i % 2
        x = sx0 + c * (cw + col_gap)
        y = 42.0 + r * 24.0
        yc = y + 11.0
        add_text('Weather', labels[i], x, yc, B2, B2C)
        vs = (str(vals[i]) + '°') if i == 0 else (str(vals[i]) + '%')
        add_text('Weather', vs, x + 328.0, yc, B1, AMBER_L if i == 0 else H3C, mono=True, align='R', w=40.0)
        tx = x + 80.0
        # 烤入底轨（轨道中心 = 热区顶 + 9.0，与 SHoloSlider::OnPaint 的 TrackY+1.5=9.0 对齐）
        L.rrect(tx, yc - 1.5, track_w, 3.0, 1.5, fill=Q('#4022d3ee'))
        hs('WeatherSlider%d' % i, RX, RY, tx, yc - 9.0, track_w, 18.0)
    save('T_HoloWeather', L.finish())
    add_region('Weather', RX, RY, w, h, 'T_HoloWeather')

# =============== 6. right 04 ===============
def gen_r4():
    w, h = 420, 374
    RX, RY = 1470, 86
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 12, 10, '04', '智驾决策', 'Right04', 'AUTONOMOUS DRIVING DECISION')
    L.line([(12, 41.5), (w - 12, 41.5)], Q('#3222d3ee'), 0.9)
    L.rrect(12, 48, 396, 30, 3, fill=Q('#2922d3ee'), outline=col(CYAN), width=1)
    add_text('Right04', '▶ BehaviorAgent (CARLA 内置)', 20, 63, B1, H1C)
    aw = measure('ACTIVE', B2) + 20
    pill(L, 408 - 6 - aw, 53, aw, 20, active=True)
    add_text('Right04', 'ACTIVE', 408 - 6 - aw, 63, B2, H1C, align='C', w=aw)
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
    save('T_HoloRight04', L.finish())
    add_region('Right04', RX, RY, w, h, 'T_HoloRight04')

# =============== 7. right 05 ===============
def gen_r5():
    w, h = 420, 240
    RX, RY = 1470, 482
    L = Layer(w, h)
    holo_panel(L, w, h)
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
    save('T_HoloRight05', L.finish())
    add_region('Right05', RX, RY, w, h, 'T_HoloRight05')

# =============== 8. right 06 ===============
def gen_r6():
    w, h = 420, 314
    RX, RY = 1470, 744
    L = Layer(w, h)
    holo_panel(L, w, h)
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
    save('T_HoloRight06', L.finish())
    add_region('Right06', RX, RY, w, h, 'T_HoloRight06')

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
    gen_bg(); gen_header(); gen_left(); gen_cards(); gen_viewport(); gen_pedestal(); gen_weather(); gen_r4(); gen_r5(); gen_r6()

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
