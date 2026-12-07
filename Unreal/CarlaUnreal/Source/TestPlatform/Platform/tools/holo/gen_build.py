# -*- coding: utf-8 -*-
# 历史参考：本脚本把 layout_compact.json 拆成 build_chunk0..3.py —— 那是当初
# UE 内 MCP 通道（UMGToolSet / ObjectTools.set_properties）用的分片脚本。
#
# 现在本项目的 MCP 通道已经失效，生成的 chunk 脚本不要再执行；保留这个文件是
# 为了说明"座舱的 UMG 控件当初是怎么批量搭起来的"，以及留一份控件创建的模板。
# 现在要刷样式请用 apply_layout.py（它走 UE 的 unreal Python API）。
#
# 路径走环境变量，默认相对脚本位置推导（脚本里不写死任何机器绝对路径）：
#   HOLO_ROOT    工作目录，默认 <工程根>/Saved/holo；chunk 脚本写到该目录
#   HOLO_COMPACT 紧凑排版文件，默认 <HOLO_ROOT>/layout_compact.json
import json, os


def _find_project_root(start):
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


_HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = _find_project_root(_HERE) or os.path.abspath(
    os.path.join(_HERE, '..', '..', '..', '..', '..'))

P = os.path.abspath(os.environ.get('HOLO_ROOT')
                    or os.path.join(PROJECT_ROOT, 'Saved', 'holo'))
COMPACT = os.path.abspath(os.environ.get('HOLO_COMPACT') or os.path.join(P, 'layout_compact.json'))
os.makedirs(P, exist_ok=True)
d = json.load(open(COMPACT, encoding='utf-8'))
REG = json.dumps(d['regions'], ensure_ascii=False)
TXT = json.dumps(d['texts'], ensure_ascii=False)
HEAD = '''import json

WBP = '/Game/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit.WBP_CarlaHoloCockpit'
TEXROOT = '/Game/TestPlatform/UI/Holo/Tex/'
ROBOTO = '/Engine/EngineFonts/Roboto.Roboto'
MONO = '/Engine/EngineFonts/DroidSansMono.DroidSansMono'
REGIONS = __REG__
TEXTS = __TXT__
OL = {'cornerRadii': {'x':0,'y':0,'z':0,'w':0}, 'color': {'specifiedColor': {'r':0,'g':0,'b':0,'a':1}, 'colorUseRule': 'UseColor_Specified'}, 'width': 0, 'roundingType': 'FixedRadius', 'bUseBrushTransparency': False}
JUST = {'L':'Left','C':'Center','R':'Right'}

def add_widget(cls, name, parent):
    args = {'widgetBlueprint': {'refPath': WBP}, 'widgetClass': {'refPath': cls}, 'widgetDisplayName': name}
    if parent:
        args['parentWidget'] = {'refPath': parent}
    return execute_tool('UMGToolSet.UMGToolSet.AddWidget', json.dumps(args))['returnValue']

def set_props(ref, values):
    return execute_tool('editor_toolset.toolsets.object.ObjectTools.set_properties',
        json.dumps({'instance': {'refPath': ref}, 'values': json.dumps(values)}))['returnValue']

def s2l(c):
    v = c / 255.0
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4

def hex2lin(h):
    h = h.lstrip('#')
    return {'r': s2l(int(h[0:2],16)), 'g': s2l(int(h[2:4],16)), 'b': s2l(int(h[4:6],16)), 'a': 1.0}

def slot(ref, x, y, w, h, z):
    return set_props(ref, {'layoutData': {'offsets': {'left': x, 'top': y, 'right': w, 'bottom': h},
        'anchors': {'minimum': {'x':0.0,'y':0.0}, 'maximum': {'x':0.0,'y':0.0}},
        'alignment': {'x':0.0,'y':0.0}}, 'bAutoSize': False, 'zOrder': z})

def add_text(i, t, origin):
    rname, txt, x, y, w, h, px, col, b, m, a, wrap, ls = t
    ox, oy = origin[rname]
    info = add_widget('/Script/UMG.TextBlock', 'T%03d' % i, CANVAS)
    wref = info['widget']['refPath']; sref = info['slot']['refPath']
    font = {'fontObject': {'refPath': MONO if m else ROBOTO},
            'typefaceFontName': 'Default' if m else ('Bold' if b else 'Regular'),
            'size': px * 0.75}
    if ls:
        font['letterSpacing'] = int(round(ls * 1000.0 / px))
    set_props(wref, {'text': txt,
        'colorAndOpacity': {'specifiedColor': hex2lin(col), 'colorUseRule': 'UseColor_Specified'},
        'font': font,
        'justification': JUST[a],
        'autoWrapText': bool(wrap)})
    slot(sref, ox + x, oy + y, w, h, 10 + i)
    return wref
'''
HEAD = HEAD.replace('__REG__', REG).replace('__TXT__', TXT)

CANVAS = '/Game/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit.WBP_CarlaHoloCockpit:WidgetTree.Canvas'

body0 = '''
def run():
    global CANVAS
    root = add_widget('/Script/UMG.ScaleBox', 'RootScale', None)
    rootref = root['widget']['refPath']
    set_props(rootref, {'stretch': 'ScaleToFit', 'stretchDirection': 'Both'})
    canvas = add_widget('/Script/UMG.CanvasPanel', 'Canvas', rootref)
    CANVAS = canvas['widget']['refPath']
    z = 0
    for (name, x, y, w, h, tex) in REGIONS:
        info = add_widget('/Script/UMG.Image', 'R_' + name, CANVAS)
        wref = info['widget']['refPath']; sref = info['slot']['refPath']
        set_props(wref, {'brush': {'tintColor': {'specifiedColor': {'r':1,'g':1,'b':1,'a':1}, 'colorUseRule': 'UseColor_Specified'},
            'drawAs': 'Image', 'tiling': 'NoTile', 'mirroring': 'NoMirror', 'imageType': 'FullColor',
            'imageSize': {'x': w, 'y': h}, 'margin': {'left':0,'top':0,'right':0,'bottom':0},
            'resourceObject': {'refPath': TEXROOT + tex + '.' + tex}, 'outlineSettings': OL, 'resourceName': ''},
            'colorAndOpacity': {'r':1,'g':1,'b':1,'a':1}})
        slot(sref, x, y, w, h, z); z += 1
    origin = {r[0]: (r[1], r[2]) for r in REGIONS}
    done = 0
    for i in range(0, __END__):
        add_text(i, TEXTS[i], origin); done += 1
    return {'canvas': CANVAS, 'regions': len(REGIONS), 'texts': done}
'''
def chunk(lo, hi, first):
    b = body0 if first else '''
def run():
    origin = {r[0]: (r[1], r[2]) for r in REGIONS}
    for i in range(__LO__, __HI__):
        add_text(i, TEXTS[i], origin)
    return {'texts': __HI__ - __LO__}
'''
    b = b.replace('__END__', str(hi)).replace('__LO__', str(lo)).replace('__HI__', str(hi))
    return HEAD + b
ranges = [(0,35),(35,70),(70,105),(105,140)]
for k,(lo,hi) in enumerate(ranges):
    src = chunk(lo, hi, k==0)
    open(os.path.join(P, 'build_chunk%d.py' % k), 'w', encoding='utf-8').write(src)
    print('chunk', k, lo, hi, 'bytes', len(src))