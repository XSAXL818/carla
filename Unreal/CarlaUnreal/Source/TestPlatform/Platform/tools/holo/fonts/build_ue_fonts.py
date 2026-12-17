# -*- coding: utf-8 -*-
"""Import CarlaHolo TTF faces into UE 5.8, assemble Composite UFont assets, and
build lightweight UI FontMaterials (M_HoloFontMetallic / M_HoloFontCyan).

Run via UnrealEditor-Cmd:
  UnrealEditor-Cmd.exe <uproject> -run=pythonscript -script=<this file>
      -nop4 -unattended -nosplash -stdout -FullStdOutLogOutput

Creates under /Game/TestPlatform/UI/Holo/Fonts/:
  Faces/
    FF_CarlaHoloDisplay       (UFontFace, Inline)
    FF_CarlaHoloMono          (UFontFace, Inline)
    FF_CarlaHoloCJK_Regular   (UFontFace, Inline)
    FF_CarlaHoloCJK_Medium    (UFontFace, Inline)
    FF_CarlaHoloCJK_Bold      (UFontFace, Inline)
  UF_CarlaHoloDisplay         (UFont: CarlaHoloDisplay + CJK Bold fallback)
  UF_CarlaHoloSans            (UFont: CJK Regular / Medium / Bold)
  UF_CarlaHoloMono            (UFont: CarlaHoloMono + CJK Regular fallback)
  M_HoloFontMetallic          (UMaterial, MD_UI: 3-stop ice-white -> cyan metallic)
  M_HoloFontCyan              (UMaterial, MD_UI: 3-stop #E6FCFF -> #22D3EE -> #0B5E7A)
"""
import json
import os
import traceback
import unreal


def _script_dir():
    try:
        return os.path.dirname(os.path.abspath(__file__))
    except NameError:
        return os.getcwd()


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


PROJECT_ROOT = _find_project_root(_script_dir())
FONTS_SRC = os.path.abspath(
    os.environ.get('HOLO_FONTS_OUT') or os.path.join(PROJECT_ROOT, 'Saved', 'holo', 'fonts')
)
DEST_ROOT = '/Game/TestPlatform/UI/Holo/Fonts'
FACES_ROOT = DEST_ROOT + '/Faces'

FACE_SPECS = [
    ('CarlaHoloDisplay.ttf',     'FF_CarlaHoloDisplay'),
    ('CarlaHoloMono.ttf',        'FF_CarlaHoloMono'),
    ('CarlaHoloCJK-Regular.ttf', 'FF_CarlaHoloCJK_Regular'),
    ('CarlaHoloCJK-Medium.ttf',  'FF_CarlaHoloCJK_Medium'),
    ('CarlaHoloCJK-Bold.ttf',    'FF_CarlaHoloCJK_Bold'),
]


def s2l(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def lin_hex(hx):
    h = hx.lstrip('#')
    return unreal.LinearColor(s2l(int(h[0:2], 16)), s2l(int(h[2:4], 16)), s2l(int(h[4:6], 16)), 1.0)


def import_font_face(ttf_path, asset_name):
    task = unreal.AssetImportTask()
    task.set_editor_property('filename', ttf_path)
    task.set_editor_property('destination_path', FACES_ROOT)
    task.set_editor_property('destination_name', asset_name)
    task.set_editor_property('replace_existing', True)
    task.set_editor_property('automated', True)
    task.set_editor_property('save', True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    obj_path = FACES_ROOT + '/' + asset_name
    face = unreal.load_asset(obj_path)
    if face is None:
        raise RuntimeError('Failed to load imported FontFace: ' + obj_path)
    # Embed font bytes inline so the uasset is self-contained on every machine
    try:
        face.set_editor_property('loading_policy', unreal.FontLoadingPolicy.INLINE)
    except Exception:
        pass
    try:
        face.set_editor_property('hinting', unreal.FontHinting.DEFAULT)
    except Exception:
        pass
    unreal.EditorAssetLibrary.save_loaded_asset(face, False)
    return face


def face_ref(name):
    return "/Script/Engine.FontFace'%s/%s.%s'" % (FACES_ROOT, name, name)


def build_composite_font(asset_name, default_entries, fallback_face=None, fallback_scale=1.0):
    full_path = DEST_ROOT + '/' + asset_name
    font = unreal.load_asset(full_path)
    if font is None:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        factory = unreal.FontFactory()
        font = tools.create_asset(asset_name, DEST_ROOT, unreal.Font, factory)
    if font is None:
        raise RuntimeError('Failed to create UFont: ' + full_path)

    font.set_editor_property('font_cache_type', unreal.FontCacheType.RUNTIME)

    def_items = ','.join(
        '(Name="%s",Font=(FontFaceAsset="%s"))' % (tname, face_ref(fname))
        for (tname, fname) in default_entries
    )
    if fallback_face:
        fb_str = (
            'FallbackTypeface=(Typeface=(Fonts=((Name="Regular",Font=(FontFaceAsset="%s")))),'
            'ScalingFactor=%.6f)' % (face_ref(fallback_face), fallback_scale)
        )
    else:
        fb_str = 'FallbackTypeface=(Typeface=(Fonts=),ScalingFactor=1.000000)'

    cf_text = (
        '(DefaultTypeface=(Fonts=(%s)),%s,SubTypefaces=,bEnableAscentDescentOverride=True)'
        % (def_items, fb_str)
    )
    cf = unreal.CompositeFont()
    cf.import_text(cf_text)
    font.set_editor_property('composite_font', cf)
    font.modify()
    ok = unreal.EditorAssetLibrary.save_loaded_asset(font, False)
    # Verify round-trip
    rt = font.get_editor_property('composite_font').export_text()
    return {'path': full_path, 'saved': bool(ok), 'entries': len(default_entries), 'export_len': len(rt)}


def build_font_material(asset_name, top_hex, mid_hex, bot_hex, mid_stop=0.48, boost=1.15):
    """Build a parameterized MD_UI 3-stop vertical metallic gradient FontMaterial.

    Graph:
      TexCoord[0].G (V: 0=top..1=bottom)
        -> t1 = Clamp(V / MidStop, 0, 1)       -> Lerp(TopColor, MidColor, t1)
        -> t2 = Clamp((V - MidStop)/(1-MidStop), 0, 1) -> Lerp(Upper, BottomColor, t2)
        -> * EmissiveBoost * VertexColor.RGB   -> EmissiveColor
      VertexColor.A                            -> Opacity
    """
    mel = unreal.MaterialEditingLibrary
    full_path = DEST_ROOT + '/' + asset_name
    mat = unreal.load_asset(full_path)
    if mat is None:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        mat = tools.create_asset(asset_name, DEST_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        raise RuntimeError('Failed to create UMaterial: ' + full_path)

    mel.delete_all_material_expressions(mat)
    mat.set_editor_property('material_domain', unreal.MaterialDomain.MD_UI)
    mat.set_editor_property('blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)

    def node(cls, x, y):
        return mel.create_material_expression(mat, cls, x, y)

    # TexCoord -> V channel (ComponentMask G)
    tc = node(unreal.MaterialExpressionTextureCoordinate, -920, 0)
    mask_v = node(unreal.MaterialExpressionComponentMask, -740, 0)
    mask_v.set_editor_property('r', False)
    mask_v.set_editor_property('g', True)
    mask_v.set_editor_property('b', False)
    mask_v.set_editor_property('a', False)
    mel.connect_material_expressions(tc, '', mask_v, '')

    # MidStop scalar param
    p_mid = node(unreal.MaterialExpressionScalarParameter, -740, 150)
    p_mid.set_editor_property('parameter_name', 'MidStop')
    p_mid.set_editor_property('default_value', float(mid_stop))

    # Branch 1: t1 = Clamp(V / MidStop, 0, 1)
    div1 = node(unreal.MaterialExpressionDivide, -520, -40)
    mel.connect_material_expressions(mask_v, '', div1, 'A')
    mel.connect_material_expressions(p_mid, '', div1, 'B')
    cl1 = node(unreal.MaterialExpressionClamp, -360, -40)
    mel.connect_material_expressions(div1, '', cl1, '')

    # Branch 2: t2 = Clamp((V - MidStop) / (1 - MidStop), 0, 1)
    sub_v = node(unreal.MaterialExpressionSubtract, -520, 140)
    mel.connect_material_expressions(mask_v, '', sub_v, 'A')
    mel.connect_material_expressions(p_mid, '', sub_v, 'B')

    c_one = node(unreal.MaterialExpressionConstant, -740, 260)
    c_one.set_editor_property('r', 1.0)
    sub_denom = node(unreal.MaterialExpressionSubtract, -520, 260)
    mel.connect_material_expressions(c_one, '', sub_denom, 'A')
    mel.connect_material_expressions(p_mid, '', sub_denom, 'B')

    div2 = node(unreal.MaterialExpressionDivide, -360, 180)
    mel.connect_material_expressions(sub_v, '', div2, 'A')
    mel.connect_material_expressions(sub_denom, '', div2, 'B')
    cl2 = node(unreal.MaterialExpressionClamp, -200, 180)
    mel.connect_material_expressions(div2, '', cl2, '')

    # Color parameters (Top / Mid / Bottom)
    p_top = node(unreal.MaterialExpressionVectorParameter, -520, -340)
    p_top.set_editor_property('parameter_name', 'TopColor')
    p_top.set_editor_property('default_value', lin_hex(top_hex))

    p_mc = node(unreal.MaterialExpressionVectorParameter, -520, -190)
    p_mc.set_editor_property('parameter_name', 'MidColor')
    p_mc.set_editor_property('default_value', lin_hex(mid_hex))

    p_bot = node(unreal.MaterialExpressionVectorParameter, -360, 320)
    p_bot.set_editor_property('parameter_name', 'BottomColor')
    p_bot.set_editor_property('default_value', lin_hex(bot_hex))

    # Lerp1(Top, Mid, t1) -> Lerp2(Lerp1, Bottom, t2)
    lerp1 = node(unreal.MaterialExpressionLinearInterpolate, -180, -180)
    mel.connect_material_expressions(p_top, '', lerp1, 'A')
    mel.connect_material_expressions(p_mc, '', lerp1, 'B')
    mel.connect_material_expressions(cl1, '', lerp1, 'Alpha')

    lerp2 = node(unreal.MaterialExpressionLinearInterpolate, 0, -40)
    mel.connect_material_expressions(lerp1, '', lerp2, 'A')
    mel.connect_material_expressions(p_bot, '', lerp2, 'B')
    mel.connect_material_expressions(cl2, '', lerp2, 'Alpha')

    # EmissiveBoost scalar param
    p_boost = node(unreal.MaterialExpressionScalarParameter, 0, 140)
    p_boost.set_editor_property('parameter_name', 'EmissiveBoost')
    p_boost.set_editor_property('default_value', float(boost))

    mul_boost = node(unreal.MaterialExpressionMultiply, 180, -20)
    mel.connect_material_expressions(lerp2, '', mul_boost, 'A')
    mel.connect_material_expressions(p_boost, '', mul_boost, 'B')

    # Multiply by VertexColor.RGB so UMG ColorAndOpacity still tints/fades dynamically
    vc = node(unreal.MaterialExpressionVertexColor, 180, 160)
    mul_vc = node(unreal.MaterialExpressionMultiply, 360, 20)
    mel.connect_material_expressions(mul_boost, '', mul_vc, 'A')
    mel.connect_material_expressions(vc, '', mul_vc, 'B')

    mel.connect_material_property(mul_vc, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(vc, 'A', unreal.MaterialProperty.MP_OPACITY)

    mel.recompile_material(mat)
    ok = unreal.EditorAssetLibrary.save_loaded_asset(mat, False)
    return {'path': full_path, 'saved': bool(ok)}


def main():
    rep = {'fonts_src': FONTS_SRC, 'faces': [], 'fonts': [], 'materials': [], 'errors': []}
    try:
        for ttf_name, asset_name in FACE_SPECS:
            p = os.path.join(FONTS_SRC, ttf_name)
            if not os.path.isfile(p):
                rep['errors'].append('missing ttf: ' + p)
                continue
            face = import_font_face(p, asset_name)
            rep['faces'].append({'asset': FACES_ROOT + '/' + asset_name, 'file': ttf_name, 'ok': face is not None})

        rep['fonts'].append(build_composite_font(
            'UF_CarlaHoloDisplay',
            [('Regular', 'FF_CarlaHoloDisplay'), ('Bold', 'FF_CarlaHoloDisplay')],
            fallback_face='FF_CarlaHoloCJK_Bold',
            fallback_scale=0.98,
        ))
        rep['fonts'].append(build_composite_font(
            'UF_CarlaHoloSans',
            [('Regular', 'FF_CarlaHoloCJK_Regular'),
             ('Medium',  'FF_CarlaHoloCJK_Medium'),
             ('Bold',    'FF_CarlaHoloCJK_Bold')],
            fallback_face='FF_CarlaHoloMono',
            fallback_scale=1.0,
        ))
        rep['fonts'].append(build_composite_font(
            'UF_CarlaHoloMono',
            [('Default', 'FF_CarlaHoloMono'),
             ('Regular', 'FF_CarlaHoloMono'),
             ('Bold',    'FF_CarlaHoloMono')],
            fallback_face='FF_CarlaHoloCJK_Regular',
            fallback_scale=0.96,
        ))

        rep['materials'].append(build_font_material(
            'M_HoloFontMetallic',
            top_hex='#FFFFFF', mid_hex='#B8F2FF', bot_hex='#3EB6D6',
            mid_stop=0.48, boost=1.15,
        ))
        rep['materials'].append(build_font_material(
            'M_HoloFontCyan',
            top_hex='#E6FCFF', mid_hex='#22D3EE', bot_hex='#0B5E7A',
            mid_stop=0.48, boost=1.20,
        ))
    except Exception:
        rep['errors'].append(traceback.format_exc())

    rep_path = os.path.join(PROJECT_ROOT, 'Saved', 'holo', 'build_ue_fonts_report.json')
    os.makedirs(os.path.dirname(rep_path), exist_ok=True)
    open(rep_path, 'w', encoding='utf-8').write(json.dumps(rep, ensure_ascii=False, indent=2))
    print('UE_FONTS_DONE faces=%d fonts=%d mats=%d errors=%d report=%s' % (
        len(rep['faces']), len(rep['fonts']), len(rep['materials']), len(rep['errors']), rep_path))
    if os.environ.get('HOLO_AUTO_QUIT') == '1':
        try:
            unreal.SystemLibrary.execute_console_command(None, 'QUIT_EDITOR')
        except Exception:
            pass


if __name__ == '__main__':
    main()
