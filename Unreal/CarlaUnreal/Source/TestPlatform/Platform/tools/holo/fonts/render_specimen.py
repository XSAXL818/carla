# -*- coding: utf-8 -*-
"""Render the CARLA Holo Cockpit Typography Specimen Sheet (1920x1440).

Visualizes:
  1. Complete 7-tier Type Scale (T1..T7) on our frosted-glass cockpit backdrop
  2. CarlaHoloDisplay full glyph table + M_HoloFontCyan metallic preview
  3. CarlaHoloMono tabular alignment & telemetry showcase
  4. Direct Before vs After comparison (Stock UE Roboto+Droid vs CarlaHolo System)
"""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from gen_common import PROJECT_ROOT, font_paths

FONTS_DIR = os.path.join(PROJECT_ROOT, 'Saved', 'holo', 'fonts')
OUT_PATH = os.environ.get('HOLO_SPECIMEN_OUT') or os.path.join(
    PROJECT_ROOT, 'Saved', 'holo', 'fonts', 'carla_holo_typography_specimen.png'
)


def load_font(path, px):
    return ImageFont.truetype(path, int(round(px)))


def draw_mixed_text(im, x, y, text, f_latin, f_cjk, fill, tracking=0.0, metallic=None, glow=None):
    """Render mixed Latin/Digit + CJK text with optional vertical 3-stop metallic
    gradient (matching M_HoloFontMetallic / M_HoloFontCyan) and soft cyan glow.
    """
    S = 2  # 2x crisp supersampling for specimen clarity
    fl = ImageFont.truetype(f_latin.path, int(round(f_latin.size * S)))
    fc = ImageFont.truetype(f_cjk.path, int(round(f_cjk.size * S)))

    def is_cjk(ch):
        cp = ord(ch)
        return (0x4E00 <= cp <= 0x9FFF) or (0x3000 <= cp <= 0x303F) or (0xFF00 <= cp <= 0xFFEF)

    # Measure total width
    parts = []
    cur_x = 0.0
    max_h = int(round(max(f_latin.size, f_cjk.size) * S * 1.45))
    for ch in text:
        fn = fc if is_cjk(ch) else fl
        adv = fn.getlength(ch)
        parts.append((ch, fn, cur_x))
        cur_x += adv + tracking * S

    pad = 16 * S
    tw = int(math.ceil(cur_x)) + 2 * pad
    th = max_h + 2 * pad
    mask = Image.new('L', (tw, th), 0)
    md = ImageDraw.Draw(mask)
    base_y = pad + int(round(f_latin.size * S * 0.95))
    for ch, fn, cx in parts:
        # Subtle optical CJK baseline alignment
        oy = 2 * S if fn is fc else 0
        md.text((pad + cx, base_y + oy), ch, font=fn, fill=255, anchor='ls')

    # Find vertical ink bounds for gradient mapping (TexCoord.V 0..1)
    m_arr = np.asarray(mask, dtype=np.float32) / 255.0
    rows = np.where(m_arr.max(axis=1) > 0.05)[0]
    y0_ink = int(rows.min()) if len(rows) else pad
    y1_ink = int(rows.max()) if len(rows) else (th - pad)

    layer = np.zeros((th, tw, 4), dtype=np.float32)

    def composite_over(rgb, alpha_2d):
        a = np.clip(alpha_2d, 0.0, 1.0)[..., None]
        da = layer[..., 3:4]
        oa = a + da * (1.0 - a)
        c = np.asarray(rgb, dtype=np.float32)
        if c.ndim == 1:
            c = c[None, None, :]
        layer[..., :3] = np.where(oa > 1e-5, (c * a + layer[..., :3] * da * (1.0 - a)) / np.maximum(oa, 1e-5), 0.0)
        layer[..., 3:4] = oa

    # Optional drop shadow
    sh = mask.transform(mask.size, Image.AFFINE, (1, 0, 0, 0, 1, -1.5 * S))
    sh_a = np.asarray(sh.filter(ImageFilter.GaussianBlur(1.2 * S)), dtype=np.float32) / 255.0
    composite_over((2, 8, 18), sh_a * 0.85)

    # Optional outer glow
    if glow:
        g_rgb, g_rad, g_alpha = glow
        ga = np.asarray(mask.filter(ImageFilter.GaussianBlur(g_rad * S)), dtype=np.float32) / 255.0
        composite_over(g_rgb, ga * g_alpha)

    if metallic:
        c_top, c_mid, c_bot, mid_stop = metallic
        yy = np.arange(th, dtype=np.float32)
        t = np.clip((yy - y0_ink) / max(1.0, float(y1_ink - y0_ink)), 0.0, 1.0)
        grad = np.zeros((th, 1, 3), dtype=np.float32)
        for ch_i in range(3):
            grad[:, 0, ch_i] = np.where(
                t <= mid_stop,
                c_top[ch_i] + (c_mid[ch_i] - c_top[ch_i]) * (t / mid_stop),
                c_mid[ch_i] + (c_bot[ch_i] - c_mid[ch_i]) * ((t - mid_stop) / (1.0 - mid_stop)),
            )
        grad_2d = np.repeat(grad, tw, axis=1)
        composite_over(grad_2d, m_arr)
    else:
        composite_over(fill[:3], m_arr * (fill[3] / 255.0 if len(fill) == 4 else 1.0))

    out_im = Image.fromarray(np.clip(layer * np.array([1, 1, 1, 255]), 0, 255).astype(np.uint8), 'RGBA')
    out_im = out_im.resize((tw // S, th // S), Image.LANCZOS)
    im.alpha_composite(out_im, (int(round(x - pad / S)), int(round(y - pad / S))))
    return cur_x / S


import math


def card(dr, x, y, w, h, title, f_disp, f_cjk):
    c = 10
    pts = [(x + c, y), (x + w, y), (x + w, y + h - c), (x + w - c, y + h), (x, y + h), (x, y + c)]
    dr.polygon(pts, fill=(7, 17, 30, 228), outline=(34, 211, 238, 120))
    dr.line([(x + c, y + 1), (x + w * 0.55, y + 1)], fill=(180, 245, 255, 170), width=1)
    dr.line([(x + 16, y + 40), (x + w - 16, y + 40)], fill=(34, 211, 238, 55), width=1)


def main():
    W, H = 1920, 1460
    # Frosted dark-glass cockpit background with subtle 44px grid
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    arr = np.zeros((H, W, 4), dtype=np.float32)
    arr[:, :, 0] = 6.0 + 4.0 * (1.0 - np.abs(xx - W * 0.5) / (W * 0.5))
    arr[:, :, 1] = 14.0 + 10.0 * (1.0 - np.abs(xx - W * 0.5) / (W * 0.5))
    arr[:, :, 2] = 26.0 + 14.0 * (1.0 - np.abs(xx - W * 0.5) / (W * 0.5))
    arr[:, :, 3] = 255.0
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
    dr = ImageDraw.Draw(im)
    for gx in range(0, W, 44):
        dr.line([(gx, 0), (gx, H)], fill=(34, 211, 238, 12), width=1)
    for gy in range(0, H, 44):
        dr.line([(0, gy), (W, gy)], fill=(34, 211, 238, 12), width=1)

    p_disp = os.path.join(FONTS_DIR, 'CarlaHoloDisplay.ttf')
    p_mono = os.path.join(FONTS_DIR, 'CarlaHoloMono.ttf')
    p_reg = os.path.join(FONTS_DIR, 'CarlaHoloCJK-Regular.ttf')
    p_med = os.path.join(FONTS_DIR, 'CarlaHoloCJK-Medium.ttf')
    p_bold = os.path.join(FONTS_DIR, 'CarlaHoloCJK-Bold.ttf')

    old_fp = font_paths()

    MET_TITLE = ((255, 255, 255), (184, 242, 255), (62, 182, 214), 0.48)
    MET_CYAN = ((230, 252, 255), (34, 211, 238), (11, 94, 122), 0.48)
    GLOW_C = ((34, 211, 238), 4.0, 0.30)

    # ---- Top Spec Banner ----
    dr.rectangle([0, 0, W, 92], fill=(4, 11, 22, 245))
    dr.line([(0, 91), (W, 91)], fill=(34, 211, 238, 180), width=2)
    draw_mixed_text(im, 40, 18, 'CARLA HOLOGRAPHIC COCKPIT  /  字体排印美术规范 v1.0',
                    load_font(p_disp, 30), load_font(p_bold, 28), (255, 255, 255, 255),
                    tracking=1.2, metallic=MET_TITLE, glow=GLOW_C)
    draw_mixed_text(im, 40, 60, 'FAMILY: CarlaHoloDisplay (45° Chamfer Stencil)  ·  CarlaHoloMono (600 UPM Tabular)  ·  CarlaHoloCJK (Noto Sans SC 440/540/700)',
                    load_font(p_mono, 14), load_font(p_reg, 14), (143, 178, 204, 255))

    # ==================== CARD 1: 7-TIER TYPE SCALE (Left column, x=36..1010, y=114..850) ====================
    card(dr, 36, 114, 974, 742, '', None, None)
    draw_mixed_text(im, 54, 121, '01 / 七级字阶体系 · TYPE HIERARCHY (1920×1080 设计像素)',
                    load_font(p_disp, 20), load_font(p_bold, 19), (34, 211, 238, 255), metallic=MET_CYAN)

    tiers = [
        ('T1 HERO',    '28px Bold · +1.2 · Metallic', p_disp, p_bold, 28, 27, 1.2, MET_TITLE, GLOW_C,
         'CARLA 自动驾驶云端仿真测试中心'),
        ('T2 NUMERAL', '24px Display · +1.5 · Cyan',  p_disp, p_bold, 26, 22, 1.5, MET_CYAN, GLOW_C,
         '01  02  03  04  05  06'),
        ('T3 MODULE',  '22px Bold · +1.0 · Metallic', p_disp, p_bold, 22, 22, 1.0, MET_TITLE, GLOW_C,
         '02 / 主车模型配置   03 / 环境与气象控制仓'),
        ('T4 TAB/CTA', '18px Bold · +0.6 · #FFFFFF',  p_disp, p_bold, 18, 18, 0.6, None, None,
         '场景配置   场景库   AI创建      进入 CARLA 世界 →'),
        ('T5 CONTROL', '16px Medium · #CFE3F2',       p_mono, p_med,  16, 16, 0.0, None, None,
         'BehaviorAgent (CARLA 内置)  ·  太阳方位角  ·  载入预设'),
        ('T6 TELEM',   '15px Mono · Tabular · #22D3EE', p_mono, p_reg, 15, 14, 0.4, None, None,
         '50.0 km/h   |   2.0 m   |   -145°   |   60.0 FPS   |   127.0.0.1:2000'),
        ('T7 MICRO',   '12px Mono · +1.1 · #8FB2CC',  p_mono, p_reg,  12, 12, 1.1, None, None,
         '3D HOLOGRAPHIC DIGITAL TWIN SIMULATION VIEWPORT · ● 后端在线 · 异步模式'),
    ]
    ty = 172
    for tag, meta, fl_p, fc_p, lpx, cpx, trk, met, glw, sample in tiers:
        # Tag pill
        dr.rounded_rectangle([54, ty + 4, 178, ty + 28], radius=3, fill=(14, 42, 66, 230), outline=(34, 211, 238, 130))
        draw_mixed_text(im, 64, ty + 8, tag, load_font(p_mono, 13), load_font(p_bold, 13), (34, 211, 238, 255))
        draw_mixed_text(im, 54, ty + 34, meta, load_font(p_mono, 11), load_font(p_reg, 11), (111, 142, 168, 255))
        col = (34, 211, 238, 255) if tag == 'T6 TELEM' else ((143, 178, 204, 255) if tag == 'T7 MICRO' else (238, 248, 255, 255))
        draw_mixed_text(im, 270, ty + 6, sample, load_font(fl_p, lpx), load_font(fc_p, cpx),
                        col, tracking=trk, metallic=met, glow=glw)
        ty += 94
        if ty < 830:
            dr.line([(54, ty - 14), (990, ty - 14)], fill=(34, 211, 238, 26), width=1)

    # ==================== CARD 2: DISPLAY GLYPH SPECIMEN (Right top, x=1030..1884, y=114..510) ====================
    card(dr, 1030, 114, 854, 396, '', None, None)
    draw_mixed_text(im, 1048, 121, '02 / 自研工业全息体 · CarlaHoloDisplay.ttf',
                    load_font(p_disp, 20), load_font(p_bold, 19), (34, 211, 238, 255), metallic=MET_CYAN)
    gy = 170
    for txt, sz, met, glw in [
        ('01 02 03 04 05 06 07 08 09 10', 40, MET_CYAN, GLOW_C),
        ('ABCDEFGHIJKLM  NOPQRSTUVWXYZ', 26, MET_TITLE, None),
        ('abcdefghijklm  nopqrstuvwxyz', 26, None, None),
        ('.:/-–—_+=%°()[]|·•●→←!?#', 26, None, None),
        ('Town10HD  ·  ACTIVE  ·  Selected  ·  Tesla Model 3', 24, MET_TITLE, None),
    ]:
        draw_mixed_text(im, 1048, gy, txt, load_font(p_disp, sz), load_font(p_bold, sz),
                        (218, 238, 250, 255), tracking=1.0, metallic=met, glow=glw)
        gy += 64 if sz >= 36 else 58

    # ==================== CARD 3: MONO TELEMETRY SPECIMEN (Right mid, x=1030..1884, y=530..856) ====================
    card(dr, 1030, 530, 854, 326, '', None, None)
    draw_mixed_text(im, 1048, 537, '03 / 等宽遥测体 · CarlaHoloMono.ttf (600 UPM 防抖动)',
                    load_font(p_disp, 20), load_font(p_bold, 19), (45, 212, 191, 255))
    my = 586
    draw_mixed_text(im, 1048, my, '0123456789  ABCDEFGHIJKLMNOPQRSTUVWXYZ  .:/-+=%°→',
                    load_font(p_mono, 20), load_font(p_reg, 20), (225, 245, 255, 255))
    my += 42
    # Tabular telemetry readout table box
    dr.rounded_rectangle([1048, my, 1864, my + 206], radius=6, fill=(4, 10, 20, 235), outline=(45, 212, 191, 95))
    rows_mono = [
        ('SERVER  127.0.0.1:2000  |  60.0 FPS  |  LATENCY 0.5 ms', (143, 198, 224, 255)),
        ('SERVER  192.168.1.108   |  59.8 FPS  |  LATENCY 1.2 ms', (143, 198, 224, 255)),
        ('EGO     50.0 km/h  |  AZIMUTH -145°  |  RAIN 085%  |  FOG 012%', (34, 211, 238, 255)),
        ('EGO     18.4 km/h  |  AZIMUTH +000°  |  RAIN 000%  |  FOG 100%', (34, 211, 238, 255)),
        ('EXPORT  metrics.csv  ·  events.json  ·  config.json', (45, 212, 191, 255)),
    ]
    ry = my + 16
    for rtxt, rcol in rows_mono:
        draw_mixed_text(im, 1066, ry, rtxt, load_font(p_mono, 16), load_font(p_reg, 15), rcol)
        ry += 36

    # ==================== CARD 4: BEFORE vs AFTER COMPARISON (Bottom full width, x=36..1884, y=876..1424) ====================
    card(dr, 36, 876, 1848, 548, '', None, None)
    draw_mixed_text(im, 54, 883, '04 / 实效对比 · 旧版引擎默认字体 (Roboto + DroidSansFallback)  VS  新项目专属字体体系 (CarlaHolo + NotoSansSC + Metallic)',
                    load_font(p_disp, 20), load_font(p_bold, 19), (34, 211, 238, 255), metallic=MET_CYAN)

    # Column divider
    mid_x = 960
    dr.line([(mid_x, 930), (mid_x, 1404)], fill=(34, 211, 238, 80), width=1)
    # Column headers
    dr.rounded_rectangle([54, 932, 340, 962], radius=3, fill=(40, 26, 26, 220), outline=(245, 158, 11, 140))
    draw_mixed_text(im, 66, 938, 'BEFORE · 引擎自带默认字体', load_font(p_mono, 14), load_font(p_bold, 14), (245, 190, 90, 255))
    dr.rounded_rectangle([mid_x + 22, 932, mid_x + 360, 962], radius=3, fill=(10, 44, 62, 220), outline=(34, 211, 238, 180))
    draw_mixed_text(im, mid_x + 34, 938, 'AFTER · CARLA 项目专属字体 + 金属材质', load_font(p_mono, 14), load_font(p_bold, 14), (103, 232, 249, 255))

    comparisons = [
        ('CARLA 自动驾驶云端仿真测试中心', 26, True,  False, p_disp, p_bold, MET_TITLE, GLOW_C),
        ('02 / 主车模型配置     04 / 智驾决策', 22, True,  False, p_disp, p_bold, MET_TITLE, GLOW_C),
        ('场景配置    场景库    AI创建    进入 CARLA 世界 →', 18, True, False, p_disp, p_bold, None, None),
        ('Town10HD  ·  Tesla Model 3  ·  ACTIVE  ·  Selected', 18, True, False, p_disp, p_med, MET_CYAN, None),
        ('50.0 km/h   |   2.0 m   |   -145°   |   127.0.0.1:2000', 16, False, True, p_mono, p_reg, None, None),
        ('BehaviorAgent (CARLA 内置) · 路径按 xodr 生成，坐标用到时才解析。', 15, False, False, p_mono, p_reg, None, None),
    ]
    cy = 984
    for text, px, is_bold, is_mono, new_fl, new_fc, met, glw in comparisons:
        # Left: Old engine default
        old_l = old_fp['mono'] if is_mono else (old_fp['sans_bold'] if is_bold else old_fp['sans'])
        old_c = old_fp['cjk']
        draw_mixed_text(im, 58, cy, text, load_font(old_l, px), load_font(old_c, px),
                        (210, 228, 242, 255) if not is_mono else (160, 192, 215, 255))
        # Right: New CarlaHolo system
        col_r = (34, 211, 238, 255) if is_mono else (240, 250, 255, 255)
        draw_mixed_text(im, mid_x + 24, cy, text, load_font(new_fl, px), load_font(new_fc, px),
                        col_r, tracking=0.8 if met else 0.2, metallic=met, glow=glw)
        cy += 68
        if cy < 1390:
            dr.line([(54, cy - 16), (1864, cy - 16)], fill=(34, 211, 238, 22), width=1)

    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    im.save(OUT_PATH)
    print('SPECIMEN_WRITTEN', OUT_PATH, im.size)


if __name__ == '__main__':
    main()
