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
# 卡片边框贴图与改装台全息底板在 tex 目录里，关卡截图在 shots 目录里（render_map_shots.py 产出）。
CARDS_TEX = ['T_MapCardIdle', 'T_MapCardActive', 'T_HoloVehicleCustom', 'T_HoloInspectBar']
# 车辆转台 flipbook：每个车型一张横向长图（24 帧并排），由
# tools/holo/render_vehicle_shots.py 离线渲出。
VEHROOT = '/Game/TestPlatform/UI/Holo/Vehicles'
VEH_SOURCES = [
    ('vehicle.tesla.model3', 'T_Veh_tesla_model3'),
    ('vehicle.lincoln.mkz', 'T_Veh_lincoln_mkz'),
    ('vehicle.ue4.audi.tt', 'T_Veh_audi_tt'),
    ('vehicle.ue4.mercedes.ccc', 'T_Veh_mercedes_ccc'),
    ('vehicle.nissan.patrol', 'T_Veh_nissan_patrol'),
    ('vehicle.dodge.charger', 'T_Veh_dodge_charger'),
    ('vehicle.mini.cooper', 'T_Veh_mini_cooper'),
    ('vehicle.kia.niro', 'T_Veh_kia_niro'),
    ('vehicle.fuso.mitsubishi', 'T_Veh_fuso_mitsubishi'),
    ('vehicle.taxi.ford', 'T_Veh_taxi_ford'),
    ('vehicle.ue4.ford.mustang', 'T_Veh_ford_mustang'),
    ('vehicle.ue4.chevrolet.impala', 'T_Veh_chevrolet_impala'),
    ('vehicle.ue4.ford.crown', 'T_Veh_ford_crown'),
    ('vehicle.sprinter.mercedes', 'T_Veh_mercedes_sprinter'),
    ('vehicle.ambulance.ford', 'T_Veh_ford_ambulance'),
    ('vehicle.dodgecop.charger', 'T_Veh_dodgecop_charger'),
    ('vehicle.carlacola.actors', 'T_Veh_carlacola'),
    ('vehicle.firetruck.actors', 'T_Veh_firetruck'),
]
SHOT_IDS = ['Town10HD', 'Town01', 'Town02', 'Town04', 'Town06', 'Town07']
SHOTS_DIR = os.path.join(ROOT, 'shots')
# gen_textures.py warpes the six map renders into the card's perspective
# trapezoid under card_shots/; fall back to the raw renders when absent.
CARD_SHOTS_DIR = os.path.join(ROOT, 'card_shots')
VEH_DIR = os.path.join(SHOTS_DIR, 'vehicles')
ROBOTO = '/Engine/EngineFonts/Roboto.Roboto'
MONO = '/Engine/EngineFonts/DroidSansMono.DroidSansMono'
HOLO_FONT_DISPLAY = '/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloDisplay.UF_CarlaHoloDisplay'
HOLO_FONT_SANS = '/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloSans.UF_CarlaHoloSans'
HOLO_FONT_MONO = '/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloMono.UF_CarlaHoloMono'
HOLO_MAT_METALLIC = '/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontMetallic.M_HoloFontMetallic'
HOLO_MAT_CYAN = '/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontCyan.M_HoloFontCyan'
JUST = {'L': unreal.TextJustify.LEFT, 'C': unreal.TextJustify.CENTER, 'R': unreal.TextJustify.RIGHT}

rep = {'errors': [], 'changed': 0, 'sizes': {}, 'hidden': [], 'layout': LAYOUT, 'texdir': TEX_DIR}

if not os.path.isfile(LAYOUT):
    raise SystemExit('找不到排版文件 %s；请设置 HOLO_LAYOUT 指向 layout_v2.json。' % LAYOUT)

layout = json.load(open(LAYOUT, encoding='utf-8'))


def pick(enum_type, *names):
    """The first of these names the engine actually has.

    The enum members move between engine versions (TC_UserInterface2D is
    gone in 5.8), and a missing one must not take the whole run down.
    """
    for name in names:
        if hasattr(enum_type, name):
            return getattr(enum_type, name)
    return None


def widget_tree(wbp):
    """The widget tree of the cockpit blueprint.

    It is a sub object of the package, not a property of the blueprint in
    this engine version, so it is fetched by its path.
    """
    try:
        tree = wbp.get_editor_property('widget_tree')
        if tree is not None:
            return tree
    except Exception:
        pass
    return unreal.find_object(None, WBP + '.WBP_CarlaHoloCockpit:WidgetTree')


def find_canvas(tree):
    """The canvas panel the text blocks live in (the one with the most of them)."""
    best = None
    for widget in tree.get_editor_property('all_widgets'):
        if isinstance(widget, unreal.CanvasPanel):
            if best is None or len(widget.get_editor_property('slots')) > len(best.get_editor_property('slots')):
                best = widget
    return best


def create_text_block(wbp, name):
    """Creates one TextBlock in the cockpit's widget tree.

    The text blocks are an index contract (layout.json -> the UMG tree ->
    the C++), and a new registration -- the three header tabs -- has to be
    able to arrive at the end of it. A widget that does not exist cannot be
    styled, so it is created here, in the canvas that already holds the
    other blocks, so it lands in the same layout.
    """
    tree = widget_tree(wbp)
    if tree is None:
        return None
    canvas = find_canvas(tree)
    if canvas is None:
        return None
    block = tree.new_widget(unreal.TextBlock, name)
    canvas.add_child_to_canvas(block)
    return block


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
        src = os.path.join(CARD_SHOTS_DIR, tex_name + '.png')
        if not os.path.isfile(src):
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
    # Keep the card frames and the perspective-warped screenshots uncompressed
    # with clean alpha, like the vehicle sheets.
    if card_tasks or shot_tasks:
        compression = pick(unreal.TextureCompressionSettings,
                           'TC_EDITOR_ICON', 'TC_USERINTERFACE2D', 'TC_USER_INTERFACE_2D')
        # Card frames are 2x supersampled sources shown at ~0.4x screen scale:
        # generate mipmaps + trilinear so the thin sloped borders stay smooth
        # instead of aliasing into broken dashes.
        mips = pick(unreal.TextureMipGenSettings,
                    'TMGS_SIMPLE_AVERAGE', 'TMGS_SIMPLEAVERAGE', 'TMGS_SimpleAverage')
        bilinear = pick(unreal.TextureFilter, 'TF_TRILINEAR', 'TF_DEFAULT', 'TF_BILINEAR')
        clamp = pick(unreal.TextureAddress, 'TA_CLAMP')
        for t in card_tasks + shot_tasks:
            for path in t.imported_object_paths:
                tex = unreal.load_object(None, path)
                if tex is None:
                    continue
                try:
                    if compression is not None:
                        tex.set_editor_property('compression_settings', compression)
                    if mips is not None:
                        tex.set_editor_property('mip_gen_settings', mips)
                    if bilinear is not None:
                        tex.set_editor_property('filter', bilinear)
                    if clamp is not None:
                        tex.set_editor_property('address_x', clamp)
                        tex.set_editor_property('address_y', clamp)
                    tex.set_editor_property('never_stream', True)
                    unreal.EditorAssetLibrary.save_loaded_asset(tex, False)
                except Exception as exc:
                    rep.setdefault('warnings', []).append('%s: %s' % (path, exc))

    # ---- 1c) the vehicle turntable sheets -----------------------------------
    # One sheet per vehicle: the 24 frames of one turn side by side. They are
    # drawn by the cockpit at runtime (a UV slice of the sheet), so they must
    # not be mipmapped (a mip chain would blur one frame into the next) and
    # must stay in the UI compression.
    veh_tasks = []
    for bp_id, tex_name in VEH_SOURCES:
        src = os.path.join(VEH_DIR, bp_id + '.png')
        if not os.path.isfile(src):
            rep['errors'].append('missing vehicle sheet %s' % src)
            continue
        t = unreal.AssetImportTask()
        t.filename = src
        t.destination_path = VEHROOT
        t.destination_name = tex_name
        t.replace_existing = True
        t.automated = True
        t.save = True
        veh_tasks.append(t)
    if veh_tasks:
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(veh_tasks)
        rep['vehicles'] = [str(t.imported_object_paths) for t in veh_tasks]
        # A sheet is a picture of a car, not a surface: no mip chain (a mip
        # chain would blur one frame into the next one) and an uncompressed
        # RGBA so the cut-out edges stay clean.
        compression = pick(unreal.TextureCompressionSettings,
                           'TC_EDITOR_ICON', 'TC_USERINTERFACE2D', 'TC_USER_INTERFACE_2D')
        mips = pick(unreal.TextureMipGenSettings, 'TMGS_NO_MIPMAPS')
        bilinear = pick(unreal.TextureFilter, 'TF_BILINEAR')
        clamp = pick(unreal.TextureAddress, 'TA_CLAMP')
        for t in veh_tasks:
            for path in t.imported_object_paths:
                tex = unreal.load_object(None, path)
                if tex is None:
                    continue
                try:
                    if compression is not None:
                        tex.set_editor_property('compression_settings', compression)
                    if mips is not None:
                        tex.set_editor_property('mip_gen_settings', mips)
                    if bilinear is not None:
                        tex.set_editor_property('filter', bilinear)
                    if clamp is not None:
                        tex.set_editor_property('address_x', clamp)
                        tex.set_editor_property('address_y', clamp)
                    tex.set_editor_property('never_stream', True)
                    unreal.EditorAssetLibrary.save_loaded_asset(tex, False)
                except Exception as exc:
                    rep.setdefault('warnings', []).append('%s: %s' % (path, exc))

    # ---- 2) restyle every text block ----
    origin = {r['name']: (r['x'], r['y']) for r in layout['regions']}
    font_display = unreal.load_asset(HOLO_FONT_DISPLAY) or unreal.load_object(None, ROBOTO)
    font_sans = unreal.load_asset(HOLO_FONT_SANS) or unreal.load_object(None, ROBOTO)
    font_mono = unreal.load_asset(HOLO_FONT_MONO) or unreal.load_object(None, MONO)
    mat_metallic = unreal.load_asset(HOLO_MAT_METALLIC)
    mat_cyan = unreal.load_asset(HOLO_MAT_CYAN)
    rep['fonts'] = [str(font_display), str(font_sans), str(font_mono)]
    rep['font_materials'] = [str(mat_metallic), str(mat_cyan)]
    wbp = unreal.load_asset(WBP)
    for i, t in enumerate(layout['texts']):
        name = 'T%03d' % i
        tb = unreal.find_object(None, WBP + '.WBP_CarlaHoloCockpit:WidgetTree.' + name)
        if tb is None:
            try:
                tb = create_text_block(wbp, name)
            except Exception as exc:
                rep['errors'].append('cannot create %s: %s' % (name, exc))
                tb = None
            if tb is None:
                if name not in [e.split()[1] for e in rep['errors']]:
                    rep['errors'].append('missing ' + name)
                continue
            rep.setdefault('created', []).append(name)
        ox, oy = origin[t['r']]
        old = tb.get_editor_property('font').get_editor_property('size')
        f = unreal.SlateFontInfo()
        role = t.get('f') or ('mono' if t['m'] else 'sans')
        if role == 'display':
            f.set_editor_property('font_object', font_display)
            f.set_editor_property('typeface_font_name', 'Bold' if t['b'] else 'Regular')
        elif role == 'mono':
            f.set_editor_property('font_object', font_mono)
            f.set_editor_property('typeface_font_name', 'Bold' if t['b'] else 'Regular')
        else:
            f.set_editor_property('font_object', font_sans)
            f.set_editor_property('typeface_font_name', 'Bold' if t['b'] else 'Regular')
        f.set_editor_property('size', t['px'] * 0.75)
        f.set_editor_property('letter_spacing', int(round(t.get('ls', 0) * 1000.0 / t['px'])) if t.get('ls') else 0)
        mat_tag = t.get('mat')
        chosen_mat = mat_metallic if mat_tag == 'metallic' else (mat_cyan if mat_tag == 'cyan' else None)
        if chosen_mat is not None:
            try:
                f.set_editor_property('font_material', chosen_mat)
            except Exception as exc:
                rep.setdefault('warnings', []).append('%s mat: %s' % (name, exc))
        if mat_tag and t['px'] >= 22:
            try:
                ol = unreal.FontOutlineSettings()
                ol.set_editor_property('outline_size', 1)
                ol.set_editor_property('outline_color', unreal.LinearColor(
                    s2l(34), s2l(211), s2l(238), 0.35))
                f.set_editor_property('outline_settings', ol)
            except Exception as exc:
                rep.setdefault('warnings', []).append('%s outline: %s' % (name, exc))
        tb.set_editor_property('font', f)
        try:
            tb.set_editor_property('shadow_offset', unreal.Vector2D(0.0, 1.5))
            tb.set_editor_property('shadow_color_and_opacity', unreal.LinearColor(
                s2l(2), s2l(8), s2l(18), 0.85))
        except Exception as exc:
            rep.setdefault('warnings', []).append('%s shadow: %s' % (name, exc))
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
        try:
            tb.set_render_transform_pivot(unreal.Vector2D(0.5, 0.5))
            tb.set_render_transform_angle(float(t.get('rot', 0.0)))
        except Exception as exc:
            rep.setdefault('warnings', []).append('%s rot: %s' % (name, exc))
        rep['changed'] += 1
        rep['sizes'][name] = [old, t['px'] * 0.75]

    # ---- 2a) every region image sits exactly where the layout says ----
    # A region image keeps the slot size the widget blueprint was authored
    # with. So when the layout moves a region or changes its size -- the
    # viewport got shorter, the vehicle card taller -- the new artwork was
    # still drawn into the old box and got stretched (the frame of the
    # viewport ended up lower than the layout says). The slot is set here,
    # from the same layout that drives the hotspots and the text blocks.
    for rg in layout['regions']:
        name = 'R_' + rg['name']
        img = unreal.find_object(None, WBP + '.WBP_CarlaHoloCockpit:WidgetTree.' + name)
        if img is None:
            rep['errors'].append('missing image ' + name)
            continue
        try:
            slot = img.get_editor_property('slot')
            slot.set_position(unreal.Vector2D(rg['x'], rg['y']))
            slot.set_size(unreal.Vector2D(rg['w'], rg['h']))
            rep.setdefault('regions', {})[name] = [rg['x'], rg['y'], rg['w'], rg['h']]
        except Exception as exc:
            rep.setdefault('warnings', []).append('%s slot: %s' % (name, exc))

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
    # The widget tree may have grown (the header tabs), and the generated
    # class has to know about it: a widget blueprint that is saved without
    # being compiled keeps the old tree at runtime.
    if rep.get('created'):
        # Only a tree that grew needs a new class; the name of the helper
        # that compiles a blueprint moved between engine versions.
        for api in ('KismetEditorLibrary', 'BlueprintEditorLibrary'):
            lib = getattr(unreal, api, None)
            if lib is not None and hasattr(lib, 'compile_blueprint'):
                try:
                    lib.compile_blueprint(wbp)
                    rep['compiled'] = True
                except Exception as exc:
                    rep.setdefault('warnings', []).append('compile_blueprint: %s' % exc)
                break
    else:
        rep['compiled'] = True
    ok = unreal.EditorAssetLibrary.save_loaded_asset(wbp, False)
    rep['saved_wbp'] = str(ok)
except Exception:
    rep['fatal'] = traceback.format_exc()

report_path = os.path.join(ROOT, 'apply_layout_report.json')
open(report_path, 'w', encoding='utf-8').write(json.dumps(rep, ensure_ascii=False, indent=1))
print('APPLY_DONE changed=%d errors=%d report=%s' % (rep.get('changed', 0), len(rep['errors']), report_path))
