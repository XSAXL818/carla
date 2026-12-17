"""01 · 底板透明度 —— 把 opacity_tuner.Tuner 装进工具台。"""
from __future__ import annotations

ID = 'opacity'
ORDER = 10
TITLE = '底板透明度'
SUBTITLE = 'T_HoloBg · alpha_stops[0] 与模块层叠加强度'


def create(ctx):
    from opacity_tuner import Tuner

    comp = ctx.compositor()
    alpha = ctx.options.get('alpha')
    alpha = int(round(comp.ref_alpha)) if alpha is None else int(alpha)
    module = int(ctx.options.get('module', 100))
    return Tuner(comp, max(0, min(255, alpha)), max(0, min(100, module)))
