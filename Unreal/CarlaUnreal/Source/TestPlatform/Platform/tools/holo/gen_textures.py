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

def save(name, im):
    TEX[name] = im
    im.save(os.path.join(OUT, name + '.png'))
    print('tex', name, im.size)

def hs(name, rx, ry, x, y, w, h):
    HS[name] = [round(rx + x, 2), round(ry + y, 2), round(w, 2), round(h, 2)]

def section_title2(L, x, y, num, cn, region, en=None):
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
    add_text(region, num, x, y + 12, H2, H3C, bold=True, mono=True)
    nx = x + measure(num, H2, True, True) + 8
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

# =============== 0. background ===============
def gen_bg():
    w, h = 1920, 1080
    arr = np.zeros((h, w, 4), dtype=np.float32)
    stops = [(0.0, _Ccol('#0c223a')), (0.55, _Ccol('#081626')), (1.0, _Ccol('#040b14'))]
    ys = np.linspace(0, 1, h, endpoint=False)
    for ch in range(3):
        arr[:, :, ch] = np.interp(ys, [s[0] for s in stops], [s[1][ch] for s in stops])[:, None]
    arr[:, :, 3] = 255
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
    ov = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    step = 44; cx = w / 2; cy = h * 0.42; maxR = math.sqrt(cx * cx + cy * cy)
    for x in range(0, w + 1, step):
        a = 0.05 * (1 - abs(x - cx) / maxR) * 0.5
        if a > 0: d.line([(x, 0), (x, h)], fill=col(CYAN, a), width=1)
    for y in range(0, h + 1, step):
        a = 0.05 * (1 - abs(y - cy) / (h / 2)) * 0.5
        if a > 0: d.line([(0, y), (w, y)], fill=col(CYAN, a), width=1)
    im.alpha_composite(ov)
    arr = np.asarray(im).copy()
    arr[66:66 + 730, 426:426 + 1039, 3] = 0
    im = Image.fromarray(arr, 'RGBA')
    save('T_HoloBg', im)
    add_region('Bg', 0, 0, w, h, 'T_HoloBg')

# =============== 1. header ===============
def gen_header():
    w, h = 1892, 54
    RX, RY = 14, 6
    L = Layer(w, h)
    # ---- 顶栏左上角：三枚页签 --------------------------------------------
    # 样式照运营方给的参考图：激活项白字粗体 + 底部一条青绿色
    # 下划线，未激活项灰字，页签之间一条细竖分隔线。
    # 下划线不能烤进贴图（页签要能换），由座舱运行时画；竖分隔线是静态的，烤进贴图。
    tab_x = 16
    tab_layout = []
    for i, name in enumerate(TAB_NAMES):
        tw2 = measure(name, H2, True)
        if i:
            # 页签之间的细竖分隔线
            L.line([(tab_x - 9, 15), (tab_x - 9, 39)], Q('#3a56738c'), 1)
        TABS.append((name, tab_x, tw2))
        tab_layout.append((name, tab_x, tw2))
        hs('HoloTab%d' % i, RX, RY, tab_x - 9, 8, tw2 + 18, 40)
        # 激活页签下面那条青绿色下划线：由座舱运行时画在真正激活的那一枚下面。
        hs('HoloTabUnderline%d' % i, RX, RY, tab_x, 40, tw2, 2)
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
    bx, bw = 680, 560
    trapezoid(L, bx, 1, bw, 52, 22)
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
    w, h = 402, 1004
    RX, RY = 14, 66
    L = Layer(w, h)
    holo_panel(L, w, h)
    # The number and the Chinese title stay visible. section_title2 registers
    # three entries here -- the number, the Chinese title and the English line
    # -- and hides the last one itself; the first two are what the map column
    # is identified by, so they are excluded from the hidden sweep below.
    title_start = len(TEXTS)
    section_title2(L, 10, 10, '01', '地图卡片', 'Left', 'MAP CARDS')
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
    w, h = 740, 510   # 2x of the 370x255 card in design space
    for name, fill, stroke in (
        ('T_MapCardIdle', '#d006101e', '#3822d3ee'),
        ('T_MapCardActive', '#e00a2038', '#ff22d3ee'),
    ):
        L = Layer(w, h)
        L.rrect(2, 2, w - 4, h - 4, 8, fill=Q(fill), outline=Q(stroke), width=3)
        save(name, L.finish())



def gen_viewport():
    # 视口比原来矮 38px：地图预览让出空间，车辆卡才有地方挂一整档标题带
    # （运营方的要求：车辆卡的标题要和其它卡片标题同样大小）。
    w, h = 1039, 692
    RX, RY = 426, 66
    base = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    L = Layer(w, h)
    sx = lambda v: v / 1000.0 * w
    sy = lambda v: v / 440.0 * h
    # 视口边框的上沿原本在中间往下沉一格：那个缺口就是英文横幅的槽位。
    # 横幅去掉之后，缺口没有用处了，上沿拉直——没有标题的框就是直的。
    outer = [(18, 2), (982, 2), (998, 18), (998, 422), (982, 438), (18, 438), (2, 422), (2, 18)]
    inner = [(24, 8), (976, 8), (992, 24), (992, 416), (976, 432), (24, 432), (8, 416), (8, 24)]
    L.poly([(sx(a), sy(b)) for a, b in outer], outline=Q('#8c22d3ee'), width=1.5)
    L.poly([(sx(a), sy(b)) for a, b in inner], outline=Q('#382dd4bf'), width=1.0)
    for path in [[(2, 58), (2, 18), (18, 2), (64, 2)], [(936, 2), (982, 2), (998, 18), (998, 58)],
                 [(998, 382), (998, 422), (982, 438), (936, 438)], [(64, 438), (18, 438), (2, 422), (2, 382)]]:
        L.line([(sx(a), sy(b)) for a, b in path], col(CYAN), 2.6)
    # 视口顶部原来的英文横幅连同它的梯形底框一起去掉了（运营方的要求）：
    # 视口上边缘不再压着一条装饰条，3D 画面直接顶到框线。
    # 那条登记（140 个 TextBlock 是索引契约：T030）就地改成区域名
    # 「地图预览口」—— 视口没有编号，但区域名要有，而且不能新增登记。
    #
    # 这一块压着的是 3D 画面（白天是亮天空），白字读不出来，所以底板烤进
    # 贴图：跟芯片同款的深底 + 暗边（muted），任何背景下都读得清。为了
    # 放得下一档 H3 字号，路线芯片那三行整体下移几像素（热区跟着重算）。
    t = '地图预览口'
    tw = measure(t, H3, True) + 30
    pill(L, 16, 9, tw, 23, muted=True)
    add_text('Viewport', t, 16 + 15, 20, H3, H2C, bold=True, align='C', w=tw - 30)
    def row(y, items, x0=16, tag=None):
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
    row(35, ['▶ 城市环线 0.40 km', '干道直行 0.63 km', '跨图长途 0.75 km', '路口穿行 0.91 km'],
        tag=['RouteChip0', 'RouteChip1', 'RouteChip2', 'RouteChip3'])
    # The row keeps the route hint and the renderer chip. The racing width's
    # value chip and the two width-mode chips are gone: their registrations stay
    # (hidden) so the 140 text blocks keep their indices, and the renderer chip
    # offers only the two renderers the cockpit can paint. Both chips get the
    # same deep background for the same reason as the route chips above.
    row(66, ['◉ 路径提示 · 显示中', ('35', {}, 'hidden'),
             '渲染：赛车线', ('宽度：世界尺寸', {}, 'hidden'),
             ('宽度：按车道比例', {}, 'hidden')],
        tag=['RouteHint', 'RouteRenderer'])
    row(97, ['◎ 自定义 road / lane / s'])
    # 视口底部那组图例（可行驶道路 / 规划路线 / 主车 / 水域）和右下角的
    # 「视角：俯视 / 跟随 / 驾驶员」芯片都去掉了（运营方的要求）：它们压在
    # 3D 画面上，并不说明任何操作状态。登记保留（索引契约），只打 hidden。
    row(686, [('可行驶道路', {}, 'hidden'), ('规划路线', {}, 'hidden'),
              ('主车', {}, 'hidden'), ('水域', {}, 'hidden')])
    vt = '视角：俯视 / 跟随 / 驾驶员'
    vw = measure(vt, B1) + 20
    add_text('Viewport', vt, w - 16 - vw, 699, B1, H2C, align='C', w=vw, hidden=True)
    hs('FreeView', 0, 0, 426, 214, 1039, 501)
    hs('StatusLine', 0, 0, 442, 192, 700, 18)
    base.alpha_composite(L.finish())
    save('T_HoloViewport', base)
    add_region('Viewport', RX, RY, w, h, 'T_HoloViewport')

# =============== 4. pedestal ===============
def gen_pedestal():
    # 车辆卡从 112 加高到 150：多出的 38px 是一条标题带（和 03/04/05/06
    # 一样的编号 + 中文标题），展台本身往下挪，形状不变。
    w, h = 1039, 150
    RX, RY = 426, 764
    L = Layer(w, h)
    sx = lambda v: v / 1000.0 * w
    # 展台原来占满 112px 的整块区域；现在上面留出标题带，形状整体下移并
    # 压扁一点（94px 高），底边仍然落在名字那行之后。
    sy = lambda v: 52 + (v - 8) * 0.93
    top = quad((sx(16), sy(42)), (sx(500), sy(8)), (sx(984), sy(42)))
    bot = quad((sx(998), sy(76)), (sx(500), sy(108)), (sx(2), sy(76)))
    L.grad_poly(top + bot, [(0.0, Q('#b80b243c')), (1.0, Q('#f204101e'))], yr=(sy(8), h))
    L.poly(top + bot, outline=Q('#4722d3ee'), width=1.0)
    L.line(quad((sx(4), sy(76)), (sx(500), sy(108)), (sx(996), sy(76))), col(CYAN), 3)
    L.line(quad((sx(28), sy(82)), (sx(500), sy(110)), (sx(972), sy(82))), Q('#4d22d3ee'), 1)
    names = ['Tesla Model 3', 'Lincoln MKZ', 'Audi TT', 'Mercedes Coupé', 'Nissan Patrol', 'Dodge Charger', 'MINI Cooper', 'Kia Niro']
    lifts = [9, 7, 4, 1, 1, 4, 7, 9]
    slotW = (w - 24 - 28) / 8.0
    for i, nm in enumerate(names):
        x0 = 12 + i * (slotW + 4)
        sel = (i == 0)
        bottom = 142 - lifts[i]; top2 = bottom - 58
        bw2 = measure('Selected', C, True, True) + 12
        pw2 = slotW * 0.72
        px = x0 + (slotW - pw2) / 2
        if sel:
            # 第 0 格这两条登记就地改成车辆台的编号与标题：「02 车辆模型选中」。
            # 它们原本是烤死的「Selected」徽章文本和槽里的「3D SLOT」占位
            # 药丸 —— 徽章现在由运行时画（Slate 控件），车图是运行时贴的
            # flipbook，两条登记都空着。140 条文本是索引契约：不能新增、
            # 不能删除，只能改内容，所以编号用「Selected」那条、标题用
            # 「3D SLOT」那条。
            # 标题走 section_title2 —— 和 01/03/04/05/06 同一个入口、同一
            # 套样式（编号 H2 青绿等宽粗体，中文 H2 近白粗体），不再自己
            # 另立一档字号。
            section_title2(L, 10, 10, '02', '车辆模型选中', 'Pedestal')
        else:
            # 槽里那块「3D SLOT」占位药丸去掉了（运营方的要求）：真车的渲染图
            # 由座舱运行时画在槽里（flipbook）。登记保留（索引契约），只打
            # hidden 标记。
            add_text('Pedestal', '3D SLOT', px, top2 + 22, C, CC, mono=True, align='C', w=pw2, hidden=True)
        # 车名的颜色由运行时按当前主车刷（SetEmphasis），贴图里不再烤死。
        add_text('Pedestal', nm, x0, bottom - 9, B1, B2C, align='C', w=slotW)
        hs('VehicleSlot%d' % i, RX, RY, x0, top2, slotW, 58)
        # 真车图片画在名字上方这一块（名字在下面约 18px）。
        hs('HoloVehicleImage%d' % i, RX, RY, x0, top2, slotW, 39)
        # 「Selected」徽章在槽的上沿（运行时的 Slate 徽章画在这里）。
        hs('HoloVehicleBadge%d' % i, RX, RY, x0 + slotW - bw2, top2 - 11, bw2, 15)
    save('T_HoloPedestal', L.finish())
    add_region('Pedestal', RX, RY, w, h, 'T_HoloPedestal')

# =============== 5. weather ===============
def gen_weather():
    w, h = 1039, 150
    RX, RY = 426, 920
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 9, 9, '03', '环境与气象控制仓', 'Weather', 'ENVIRONMENT & WEATHER CONTROL')
    rw = measure('恢复默认', B1) + 20
    pill(L, 1030 - rw, 10, rw, 24)
    add_text('Weather', '恢复默认', 1030 - rw, 22, B1, H2C, align='C', w=rw)
    hs('WeatherReset', RX, RY, 1030 - rw, 10, rw, 24)
    add_text('Weather', '9 项参数 · 松开鼠标后下发', 500, 22, C, CC, align='R', w=(1030 - rw - 8) - 500)
    rx0, ry0, rw2, rh2 = 9, 52, 128, 82
    kx, ky = rw2 / 130.0, rh2 / 78.0
    cx = rx0 + 65 * kx; cy = ry0 + 68 * ky
    deg = 45; rad = math.radians(180 - deg)
    px = cx + 44 * kx * math.cos(rad); py = cy - 44 * ky * math.sin(rad)
    arcpts = [(cx + 54 * kx * math.cos(math.radians(a)), cy + 54 * ky * math.sin(math.radians(a))) for a in range(180, 361, 2)]
    L.dash(arcpts, Q('#3d22d3ee'), 5 * min(kx, ky), 2.5, 4.5)
    L.arc_e(cx, cy, 44 * kx, 44 * ky, 180, 360, Q('#5922d3ee'), 2)
    L.arc_e(cx, cy, 44 * kx, 44 * ky, 180, 180 + deg, col(AMBER), 3.2)
    L.circle(cx + 44 * kx * math.cos(math.pi), cy, 1.6, fill=col(AMBER))
    L.circle(px, py, 1.6, fill=col(AMBER))
    L.line([(cx, cy), (px, py)], col(AMBER_L), 1.8)
    L.circle(px, py, 4.5, fill=col(AMBER_L))
    L.radial(cx, cy, 14 * kx, 14 * ky, Q('#a622d3ee'), (34, 211, 238, 0))
    L.ellipse(cx, cy, 6 * kx, 6 * ky, fill=_Ccol('#04101e'), outline=col(CYAN), width=1.6)
    L.circle(cx, cy, 2.6, fill=col(TEAL))
    presets = ['晴 · 正午', '多云 · 正午', '暴雨 · 正午', '晴 · 黄昏', '自定义']
    for i, p in enumerate(presets):
        y = 46 + i * 20
        # 五枚芯片的底框统一画成 idle 深底：选中态不能烤进贴图（选中项
        # 要能换），由座舱运行时画选中框 —— 和路线芯片同一套做法。
        L.rrect(143, y, 92, 20, 3, fill=Q('#d9040d19'), outline=Q('#4022d3ee'), width=1)
        add_text('Weather', p, 149, y + 10, B2, B2C)
        hs('WeatherPreset%d' % i, RX, RY, 143, y, 92, 20)
    labels = ['太阳方位角', '湿滑度', '云量', '雾浓度', '降水', '风速', '路面积水', '沙尘']
    vals = [45, 0, 10, 0, 0, 10, 0, 0]
    rng = [180, 100, 100, 100, 100, 100, 100, 100]
    gx0, gw = 241, 789
    cw = (gw - 14) / 2.0
    for i in range(8):
        r, c = i // 2, i % 2
        x = gx0 + c * (cw + 14); y = 46 + r * 26
        add_text('Weather', labels[i], x, y + 6, B2, B2C)
        vs = (str(vals[i]) + '°') if i == 0 else (str(vals[i]) + '%')
        add_text('Weather', vs, x + cw - 64, y + 6, B1, AMBER_L if i == 0 else H3C, mono=True, align='R', w=64)
        sy0 = y + 12
        # 只画轨道底槽：填充段和旋钮由座舱运行时画（SHoloSlider）。
        # 烤在贴图里的旋钮不会跟着值走，滑动之后旧位置会留下一个圆圈。
        L.rrect(x, sy0 + 5.5, cw, 3, 1.5, fill=Q('#4022d3ee'))
        hs('WeatherSlider%d' % i, RX, RY, x, y + 10, cw, 14)
    save('T_HoloWeather', L.finish())
    add_region('Weather', RX, RY, w, h, 'T_HoloWeather')

# =============== 6. right 04 ===============
def gen_r4():
    w, h = 431, 377
    RX, RY = 1475, 66
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 10, 10, '04', '智驾决策', 'Right04', 'AUTONOMOUS DRIVING DECISION')
    L.rrect(10, 50, 411, 30, 3, fill=Q('#2922d3ee'), outline=col(CYAN), width=1)
    add_text('Right04', '▶ BehaviorAgent (CARLA 内置)', 18, 65, B1, H1C)
    aw = measure('ACTIVE', B2) + 20
    pill(L, 421 - 6 - aw, 55, aw, 20, active=True)
    add_text('Right04', 'ACTIVE', 421 - 6 - aw, 65, B2, H1C, align='C', w=aw)
    L.rrect(10, 84, 411, 30, 3, fill=Q('#e0040d19'), outline=Q('#3d22d3ee'), width=1)
    add_text('Right04', '▼ BasicAgent (CARLA 内置)', 18, 99, B1, B2C)
    hs('AlgoRow0', RX, RY, 10, 50, 411, 30)
    hs('AlgoRow1', RX, RY, 10, 84, 411, 30)
    add_para('Right04', '参数由算法自描述：/algorithms 返回每个参数的 schema（类型/可选/单位/默认值/分组），面板按 schema 渲染控件，新增算法无需改面板。',
             10, 120, 411, 34, C, CC)
    add_text('Right04', '驾驶风格', 10, 166, B2, B2C)
    iw = seg_ctrl2(L, 289, 156, 132, 22, ['稳健', '标准', '激进'], 1, 'Right04')
    for i in range(3):
        hs('BehaviorSeg%d' % i, RX, RY, 290 + i * iw, 156, iw, 22)
    add_text('Right04', '目标速度：', 10, 194, B2, B2C)
    add_text('Right04', '50 km/h', 200, 194, B1, H2C, mono=True, align='R', w=221)
    hs('NumberTargetSpeed', RX, RY, 200, 186, 221, 18)
    add_text('Right04', '规划采样间隔：', 10, 220, B2, B2C)
    add_text('Right04', '2.0 m', 200, 220, B1, H2C, mono=True, align='R', w=221)
    hs('NumberSampling', RX, RY, 200, 212, 221, 18)
    w1 = checkbox2(L, 10, 250, '忽略红绿灯', False, 'Right04')
    x2 = 10 + w1 + 12
    w2 = checkbox2(L, x2, 250, '忽略停车标志', False, 'Right04')
    w3 = checkbox2(L, 10, 278, '忽略其他车辆', False, 'Right04')
    hs('BoolTrafficLights', RX, RY, 10, 241, w1 + 6, 18)
    hs('BoolStopSigns', RX, RY, x2, 241, w2 + 6, 18)
    hs('BoolVehicles', RX, RY, 10, 269, w3 + 6, 18)
    save('T_HoloRight04', L.finish())
    add_region('Right04', RX, RY, w, h, 'T_HoloRight04')

# =============== 7. right 05 ===============
def gen_r5():
    w, h = 431, 307
    RX, RY = 1475, 449
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 10, 10, '05', '运行设置', 'Right05', 'SIMULATION RUN SETTINGS')
    pw2 = measure('世界设置', B2) + 20
    pill(L, 421 - pw2, 14, pw2, 22, muted=True)
    add_text('Right05', '世界设置', 421 - pw2, 25, B2, B2C, align='C', w=pw2)
    add_text('Right05', '时间步长：', 10, 58, B2, B2C)
    add_text('Right05', '0.03 s · 30 Hz', 200, 58, B1, H3C, mono=True, align='R', w=221)
    add_text('Right05', '背景车：', 10, 84, B2, B2C)
    sgx = 10 + measure('背景车：', B2) + 6
    iw = seg_ctrl2(L, sgx, 74, 421 - sgx, 22, ['无', '轻度 4', '标准 10', '拥堵 20'], 1, 'Right05')
    for i in range(4):
        hs('TrafficSeg%d' % i, RX, RY, sgx + 1 + i * iw, 74, iw, 22)
    add_text('Right05', '录制：', 10, 110, B2, B2C)
    sgx2 = 10 + measure('录制：', B2) + 6
    seg_ctrl2(L, sgx2, 100, 150, 22, ['recorder', '关闭'], 0, 'Right05', px=C, mono=True)
    add_text('Right05', '导出设置', 10, 140, B2, B2C)
    x = 10 + measure('导出设置', B2) + 10
    for lab, ck in [('metrics.csv', True), ('events.json', True), ('config.json', False)]:
        x += checkbox2(L, x, 140, lab, ck, 'Right05', px=C, mono=True) + 8
    save('T_HoloRight05', L.finish())
    add_region('Right05', RX, RY, w, h, 'T_HoloRight05')

# =============== 8. right 06 ===============
def gen_r6():
    w, h = 431, 307
    RX, RY = 1475, 763
    L = Layer(w, h)
    holo_panel(L, w, h)
    section_title2(L, 10, 10, '06', '配置摘要', 'Right06', 'SIMULATION SUMMARY')
    pw2 = measure('待确认', B2) + 20
    c = pill(L, 421 - pw2, 14, pw2, 22, active=True, amber=True)
    add_text('Right06', '待确认', 421 - pw2, 25, B2, c, align='C', w=pw2)
    L.rrect(10, 50, 411, 176, 3, fill=Q('#db040b16'), outline=Q('#3d22d3ee'), width=1)
    rows = [('地图：', 'Town10HD', H1C), ('主车：', 'Tesla Model 3', TEAL),
            ('路线：', '城市环线 0.40 km', AMBER_L), ('天气：', '自定义', H1C),
            ('算法：', 'carla.behavior', H3C)]
    for i, (k, v, cc) in enumerate(rows):
        y = 58 + i * 32
        add_text('Right06', k, 17, y + 8, B2, B2C)
        add_text('Right06', v, 120, y + 8, B1, cc, mono=True, align='R', w=294)
    add_para('Right06', '路线按 xodr 生成（road_id / lane_id / s），坐标用到时才解析。', 10, 236, 411, 32, C, CC, mono=True)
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
    hdr.append('\tconstexpr FHoloRect HeaderReload = %s;' % r('HeaderReload'))
    hdr.append('\tconstexpr FHoloRect HeaderEnterWorld = %s;' % r('HeaderEnterWorld'))
    hdr.append('\tconstexpr FHoloRect HoloTab[3] = { %s };' % arr('HoloTab', 3))
    hdr.append('\tconstexpr FHoloRect HoloTabUnderline[3] = { %s };' % arr('HoloTabUnderline', 3))
    hdr.append('\tconstexpr FHoloRect RouteChips[4] = { %s };' % arr('RouteChip', 4))
    hdr.append('\tconstexpr FHoloRect RouteHint = %s;' % r('RouteHint'))
    hdr.append('\tconstexpr FHoloRect RouteRenderer = %s;' % r('RouteRenderer'))
    hdr.append('\tconstexpr FHoloRect VehicleSlots[8] = { %s };' % arr('VehicleSlot', 8))
    hdr.append('\tconstexpr FHoloRect HoloVehicleImage[8] = { %s };' % arr('HoloVehicleImage', 8))
    hdr.append('\tconstexpr FHoloRect HoloVehicleBadge[8] = { %s };' % arr('HoloVehicleBadge', 8))
    hdr.append('\tconstexpr FHoloRect WeatherReset = %s;' % r('WeatherReset'))
    hdr.append('\tconstexpr FHoloRect WeatherPresets[5] = { %s };' % arr('WeatherPreset', 5))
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
        if it['a'] == 'C': x = x + (it['w'] - tw) / 2.0
        elif it['a'] == 'R': x = x + it['w'] - tw
        for ch in it['t']:
            p = prim if ord(ch) in cp else cjk
            d.text((x, y), ch, font=fnt(p, px), fill=c)
            x += fnt(p, px).getlength(ch) + ls

    prev = Image.new('RGBA', (1920, 1080), (70, 70, 70, 255))
    for rg in REGIONS:
        prev.alpha_composite(TEX[rg['tex']], dest=(rg['x'], rg['y']))
    d = ImageDraw.Draw(prev)
    for it in TEXTS:
        if it.get('hidden'):
            continue
        rg = next(rr for rr in REGIONS if rr['name'] == it['r'])
        render_text(d, it, rg['x'], rg['y'])
    prev.convert('RGB').save(PREVIEW_OUT)
    print('preview written')

if __name__ == "__main__":
    main()
