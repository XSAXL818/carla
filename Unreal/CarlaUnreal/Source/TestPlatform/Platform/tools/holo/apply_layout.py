# -*- coding: utf-8 -*-
# 在 UE 编辑器内运行：把 9 张区域贴图导入 /Game/TestPlatform/UI/Holo/Tex，
# 并按 layout_v2.json 重刷 140 个 TextBlock 的文本 / 字号 / 颜色 / 对齐 / 位置。
#
# 运行方式（UE 的 Python 控制台）：
#   exec(open(r'<工程根>/Source/TestPlatform/Platform/tools/holo/apply_layout.py').read())
# 或在 UE 里用 "Execute Python Script" 直接指到本文件。
#
# 路径走环境变量，默认相对脚本位置推导（脚本里不写死任何机器绝对路径）：
#   HOLO_ROOT    贴图所在的工作目录，默认 <工程根>/Saved/holo；贴图在 <ROOT>/tex
#   HOLO_LAYOUT  排版真源，默认 <脚本目录>/layout_v2.json
#
# 注意：UMG 的字号单位是 point，写入时统一乘 0.75（px -> point）。
import json, os, traceback
import unreal


def _script_dir():
    """UE 控制台用 exec() 执行时没有 __file__，退回当前工作目录。"""
    try:
        return os.path.dirname(os.path.abspath(__file__))
    except NameError:
        return os.getcwd()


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


SCRIPT_DIR = _script_dir()
PROJECT_ROOT = _find_project_root(SCRIPT_DIR) or _find_project_root(os.getcwd())

# 工作目录：贴图在 <ROOT>/tex 下。
if PROJECT_ROOT:
    _default_root = os.path.join(PROJECT_ROOT, 'Saved', 'holo')
else:
    _default_root = os.path.join(os.getcwd(), 'Saved', 'holo')
ROOT = os.path.abspath(os.environ.get('HOLO_ROOT') or _default_root)
# 排版真源：入库的 layout_v2.json。
LAYOUT = os.path.abspath(os.environ.get('HOLO_LAYOUT') or os.path.join(SCRIPT_DIR, 'layout_v2.json'))
# 贴图目录：gen_textures.py 生成的 9 张区域贴图。
TEX_DIR = os.path.join(ROOT, 'tex')

WBP = '/Game/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit'
TEXROOT = '/Game/TestPlatform/UI/Holo/Tex'
# 地图卡边框（选中/未选中两态）与每张关卡的真实截图。
CARDSROOT = '/Game/TestPlatform/UI/Holo/Cards'
SHOTSROOT = '/Game/TestPlatform/UI/Holo/Shots'
# 卡片边框贴图在 tex 目录里，关卡截图在 shots 目录里（render_map_shots.py 产出）。
CARDS_TEX = ['T_MapCardIdle', 'T_MapCardActive']
SHOT_IDS = ['Town10HD', 'Town01', 'Town04', 'Town07']
SHOTS_DIR = os.path.join(ROOT, 'shots')
ROBOTO = '/Engine/EngineFonts/Roboto.Roboto'
MONO = '/Engine/EngineFonts/DroidSansMono.DroidSansMono'
JUST = {'L': unreal.TextJustify.LEFT, 'C': unreal.TextJustify.CENTER, 'R': unreal.TextJustify.RIGHT}

rep = {'errors': [], 'changed': 0, 'sizes': {}, 'hidden': [], 'layout': LAYOUT, 'texdir': TEX_DIR}

if not os.path.isfile(LAYOUT):
    raise SystemExit('找不到排版文件 %s；请设置 HOLO_LAYOUT 指向 layout_v2.json。' % LAYOUT)

layout = json.load(open(LAYOUT, encoding='utf-8'))


def s2l(c):
    v = c / 255.0
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


try:
    # ---- 1) reimport the nine region textures in place ----
    tasks = []
    for rg in layout['regions']:
        t = unreal.AssetImportTask()
        t.filename = os.path.join(TEX_DIR, rg['tex'] + '.png')
        t.destination_path = TEXROOT
        t.destination_name = rg['tex']
        t.replace_existing = True
        t.automated = True
        t.save = True
        tasks.append(t)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
    rep['imported'] = [str(t.imported_object_paths) for t in tasks]

    # ---- 1b) map card frames + per-level screenshots ----
    card_tasks = []
    for tex_name in CARDS_TEX:
        src = os.path.join(TEX_DIR, tex_name + '.png')
        if not os.path.isfile(src):
            rep['errors'].append('missing card texture %s' % src)
            continue
        t = unreal.AssetImportTask()
        t.filename = src
        t.destination_path = CARDSROOT
        t.destination_name = tex_name
        t.replace_existing = True
        t.automated = True
        t.save = True
        card_tasks.append(t)
    shot_tasks = []
    for map_id in SHOT_IDS:
        tex_name = 'T_Map_%s' % map_id
        src = os.path.join(SHOTS_DIR, tex_name + '.png')
        if not os.path.isfile(src):
            rep['errors'].append('missing map shot %s' % src)
            continue
        t = unreal.AssetImportTask()
        t.filename = src
        t.destination_path = SHOTSROOT
        t.destination_name = tex_name
        t.replace_existing = True
        t.automated = True
        t.save = True
        shot_tasks.append(t)
    if card_tasks or shot_tasks:
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(card_tasks + shot_tasks)
    rep['cards'] = [str(t.imported_object_paths) for t in card_tasks]
    rep['shots'] = [str(t.imported_object_paths) for t in shot_tasks]

    # ---- 2) restyle every text block ----
    origin = {r['name']: (r['x'], r['y']) for r in layout['regions']}
    font_sans = unreal.load_object(None, ROBOTO)
    font_mono = unreal.load_object(None, MONO)
    rep['fonts'] = [str(font_sans), str(font_mono)]
    wbp = unreal.load_asset(WBP)
    for i, t in enumerate(layout['texts']):
        name = 'T%03d' % i
        tb = unreal.find_object(None, WBP + '.WBP_CarlaHoloCockpit:WidgetTree.' + name)
        if tb is None:
            rep['errors'].append('missing ' + name)
            continue
        ox, oy = origin[t['r']]
        old = tb.get_editor_property('font').get_editor_property('size')
        f = unreal.SlateFontInfo()
        f.set_editor_property('font_object', font_mono if t['m'] else font_sans)
        f.set_editor_property('typeface_font_name', 'Default' if t['m'] else ('Bold' if t['b'] else 'Regular'))
        f.set_editor_property('size', t['px'] * 0.75)
        f.set_editor_property('letter_spacing', int(round(t.get('ls', 0) * 1000.0 / t['px'])) if t.get('ls') else 0)
        tb.set_editor_property('font', f)
        col = tb.get_editor_property('color_and_opacity')
        h = t['c'].lstrip('#')
        col.set_editor_property('specified_color', unreal.LinearColor(
            s2l(int(h[0:2], 16)), s2l(int(h[2:4], 16)), s2l(int(h[4:6], 16)), 1.0))
        tb.set_editor_property('color_and_opacity', col)
        tb.set_editor_property('justification', JUST[t['a']])
        tb.set_editor_property('auto_wrap_text', bool(t['wrap']))
        try:
            tb.set_editor_property('text', t['t'])
        except Exception:
            tb.set_editor_property('text', unreal.Text(t['t']))
        # A text the design dropped (e.g. the English subtitle under a card's
        # number) keeps its registration but is collapsed here, so it cannot
        # show up on screen. The registration itself has to stay: the 140
        # blocks are an index contract (layout.json -> the UMG tree -> C++).
        if t.get('hidden'):
            tb.set_editor_property('visibility', unreal.SlateVisibility.COLLAPSED)
            rep['hidden'].append(name)
        else:
            tb.set_editor_property('visibility', unreal.SlateVisibility.VISIBLE)
        slot = tb.get_editor_property('slot')
        slot.set_position(unreal.Vector2D(ox + t['x'], oy + t['y']))
        slot.set_size(unreal.Vector2D(t['w'], t['h']))
        slot.set_z_order(10 + i)
        rep['changed'] += 1
        rep['sizes'][name] = [old, t['px'] * 0.75]

    # ---- 2b) every region image must paint the texture this script imported ----
    # A texture that is imported but not referenced changes nothing on screen,
    # and the failure is invisible: the file browser shows the new artwork
    # while the cockpit keeps showing the old one. That happened once (the
    # widget painted a temporary "_V2" copy of the background and the
    # viewport), so the brushes are checked against the imports here.
    for rg in layout['regions']:
        img_name = 'R_' + rg['name']
        img = unreal.find_object(None, WBP + '.WBP_CarlaHoloCockpit:WidgetTree.' + img_name)
        if img is None:
            rep['errors'].append('missing image ' + img_name)
            continue
        used = str(img.get_editor_property('brush').get_editor_property('resource_object'))
        want = TEXROOT + '/' + rg['tex']
        if want not in used:
            rep['errors'].append('%s paints %s instead of %s' % (img_name, used, want))
        rep.setdefault('brush', {})[img_name] = used

    # ---- 3) save ----
    ok = unreal.EditorAssetLibrary.save_loaded_asset(wbp, False)
    rep['saved_wbp'] = str(ok)
except Exception:
    rep['fatal'] = traceback.format_exc()

report_path = os.path.join(ROOT, 'apply_layout_report.json')
open(report_path, 'w', encoding='utf-8').write(json.dumps(rep, ensure_ascii=False, indent=1))
print('APPLY_DONE changed=%d errors=%d report=%s' % (rep.get('changed', 0), len(rep['errors']), report_path))
