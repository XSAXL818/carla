"""全息座舱底板「不透明度」调试器（Qt / PySide6）。

用途
----
`gen_textures.py` 里 `T_HoloBg` 的底板 alpha 是一个拍出来的常数，改一次要
重新生成 + 让 UE 重新导入 + 起座舱截图，一轮两分钟，很难「找感觉」。
这个工具把同一套贴图与真实街区背景在本地实时合成，拖动滑杆就能看到
底板从「全不透明」到「几乎透明」的连续变化，确定后再回写到
`gen_textures.py` 的 `alpha_stops`。

它读的是生成管线真实产物，不是另画一张近似图：
  Saved/holo/tex/*.png         —— gen_textures.py 刚生成的那批贴图
  layout_v2.json               —— 9 个区域的坐标（与 apply_layout.py 同源）
  Saved/holo/world_backdrop.png —— 街区背景（见 --world）

合成顺序与座舱一致：实时 3D → T_HoloBg → 其余 8 个模块。

用法
----
    python opacity_tuner.py                 # 默认从贴图实测值开始（当前 180）
    python opacity_tuner.py --set 180       # 直接从 180 开始调
    python opacity_tuner.py --world shot.png

入口
----
日常请用同目录的 `holo_tools.py`：固定工具台，本工具是其中的「01 底板透明度」。
这个文件仍保留独立窗口，方便脚本化与两版单独对比。

滑杆含义
--------
「底板 alpha 基准」= 底板最厚处的 alpha（0..255）。0% 即 0，100% 即 255。
贴图内部那一点点纵向梯度（204→220）与切口抛光斜边（更厚）会按同一比例
一起缩放，所以滑杆值就是写回 `alpha_stops` 的第一个数。
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from PySide6 import QtCore, QtGui, QtWidgets

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[4]          # .../Unreal/CarlaUnreal
SAVED = PROJECT / 'Saved' / 'holo'
TEX_DIR = SAVED / 'tex'
LAYOUT = HERE / 'layout_v2.json'
TRIALS = SAVED / 'opacity_trials.jsonl'

UI_W, UI_H = 1920, 1080
PREVIEW_W, PREVIEW_H = 1280, 720
REF_ALPHA = 180.0                  # 拿不到贴图时的兼容值；正常情况从贴图实测

# alpha_stops 的其余三个停靠点相对基准的比例（184/189/194 ÷ 180，对应 r18）
STOP_RATIOS = (1.0, 184.0 / 180.0, 189.0 / 180.0, 194.0 / 180.0)

SAMPLES = [                        # 取几个点实时报亮度，方便量化「透了多少」
    ('底板（左缝）', 412, 300),
    ('底板（右缝）', 1455, 300),
    ('底板（窗口上沿）', 900, 74),
    ('窗口内 3D', 900, 300),
    ('右栏 04', 1600, 240),
]


def stops_line(alpha: float) -> str:
    vals = [min(255.0, alpha * r) for r in STOP_RATIOS]
    return ('alpha_stops = [(0.0, %.0f), (0.35, %.0f), (0.70, %.0f), (1.0, %.0f)]'
            % tuple(vals))


def load_layout(path: Path):
    data = json.loads(path.read_text(encoding='utf-8'))
    regions = data['regions'] if isinstance(data, dict) else data
    return regions


def to_np(img: Image.Image) -> np.ndarray:
    return np.asarray(img, dtype=np.float32)


class Compositor:
    """把 world / Bg / 模块层预缩放成预览分辨率，之后每帧只做一次线性合成。"""

    def __init__(self, tex_dir: Path, layout_path: Path, world_path: Path | None):
        self.regions = [r for r in load_layout(layout_path)]
        missing = [r['tex'] for r in self.regions
                   if not (tex_dir / f"{r['tex']}.png").exists()]
        if missing:
            raise SystemExit('缺少贴图：%s\n请先运行 gen_textures.py' % ', '.join(missing))

        kx = PREVIEW_W / UI_W
        ky = PREVIEW_H / UI_H

        self.world = self._load_world(world_path)

        bg = next(r for r in self.regions if r['name'] == 'Bg')
        bg_img = Image.open(tex_dir / f"{bg['tex']}.png").convert('RGBA')
        bg_img = bg_img.resize((PREVIEW_W, PREVIEW_H), Image.LANCZOS)
        bg_np = to_np(bg_img)
        self.bg_rgb = bg_np[:, :, :3] / 255.0
        self.bg_a = bg_np[:, :, 3] / 255.0          # 0..1（窗口处为 0）
        # 贴图当前的实际底板 alpha：取顶部 6 行 alpha 的中位数。
        # 底板 alpha 是纵向渐变的，y=0 处正好等于 gen_textures.py 里的 alpha_stops[0]，
        # 所以滑杆拖到这个值就是「原样」，拖到 180 就是 alpha_stops 首项改成 180。
        self.ref_alpha = float(np.median(bg_np[:6, :, 3]))

        # 模块层：除 Bg 外的 8 个区域，一次性压成「预乘 RGBA」的单层
        pm = np.zeros((PREVIEW_H, PREVIEW_W, 3), dtype=np.float32)
        am = np.zeros((PREVIEW_H, PREVIEW_W, 1), dtype=np.float32)
        for r in self.regions:
            if r['name'] == 'Bg':
                continue
            x = int(round(r['x'] * kx)); y = int(round(r['y'] * ky))
            w = int(round(r['w'] * kx)); h = int(round(r['h'] * ky))
            img = Image.open(tex_dir / f"{r['tex']}.png").convert('RGBA')
            img = img.resize((max(w, 1), max(h, 1)), Image.LANCZOS)
            lay = to_np(img)
            la = lay[:, :, 3:4] / 255.0
            lrgb = lay[:, :, :3] / 255.0
            y2 = min(y + h, PREVIEW_H); x2 = min(x + w, PREVIEW_W)
            sub_a = am[y:y2, x:x2]
            sub_rgb = pm[y:y2, x:x2]
            lay_a = la[:y2 - y, :x2 - x]
            lay_rgb = lrgb[:y2 - y, :x2 - x]
            out_a = lay_a + sub_a * (1.0 - lay_a)
            np.divide(lay_rgb * lay_a + sub_rgb * (1.0 - lay_a), np.maximum(out_a, 1e-6),
                      out=sub_rgb)
            sub_a[:] = out_a
            pm[y:y2, x:x2] = sub_rgb
        self.mod_pm = pm
        self.mod_a = am

    def _load_world(self, path: Path | None) -> np.ndarray:
        if path is None:
            path = SAVED / 'world_backdrop.png'
        if path and Path(path).exists():
            img = Image.open(path).convert('RGB').resize((PREVIEW_W, PREVIEW_H), Image.LANCZOS)
            return to_np(img) / 255.0
        # 没有背景图时给一张中性灰，至少能看出透过率
        return np.full((PREVIEW_H, PREVIEW_W, 3), 0.5, dtype=np.float32)

    def render(self, alpha: float, module_pct: float) -> np.ndarray:
        k = alpha / max(self.ref_alpha, 1.0)
        a = np.clip(self.bg_a * k, 0.0, 1.0)[:, :, None]
        out = self.world * (1.0 - a) + self.bg_rgb * a

        ma = np.clip(self.mod_a * (module_pct / 100.0), 0.0, 1.0)
        mpm = self.mod_pm * (module_pct / 100.0)
        out = out * (1.0 - ma) + mpm
        return np.clip(out * 255.0, 0, 255).astype(np.uint8)


class Tuner(QtWidgets.QWidget):
    def __init__(self, comp: Compositor, alpha: int, module_pct: int):
        super().__init__()
        self.comp = comp
        self.setWindowTitle('CARLA 全息座舱 · 底板透明度调试器')
        self.setStyleSheet(
            'QWidget{background:#0a1520;color:#cfe8f5;font-family:"Microsoft YaHei UI";font-size:12px;}'
            'QSlider::groove:horizontal{height:6px;background:#12293a;border-radius:3px;}'
            'QSlider::handle:horizontal{width:16px;margin:-6px 0;border-radius:8px;'
            'background:#22d3ee;border:2px solid #0a1520;}'
            'QSlider::sub-page:horizontal{background:#1b7f96;border-radius:3px;}'
            'QPushButton{background:#12293a;border:1px solid #1f4f66;padding:6px 12px;border-radius:4px;}'
            'QPushButton:hover{background:#1a3a50;border-color:#22d3ee;}'
            'QCheckBox,QComboBox{color:#cfe8f5;}'
            'QComboBox{background:#12293a;border:1px solid #1f4f66;padding:4px 8px;border-radius:4px;}')

        self.canvas = QtWidgets.QLabel(alignment=QtCore.Qt.AlignCenter)
        self.canvas.setMinimumSize(800, 450)
        self.canvas.setStyleSheet('background:#05090f;border:1px solid #12293a;')

        self.lbl_alpha = QtWidgets.QLabel()
        self.lbl_alpha.setStyleSheet('color:#22d3ee;font-size:16px;font-weight:700;')
        self.sld_alpha = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.sld_alpha.setRange(0, 255)
        self.sld_alpha.setValue(alpha)

        self.lbl_mod = QtWidgets.QLabel()
        self.sld_mod = QtWidgets.QSlider(QtCore.Qt.Horizontal)
        self.sld_mod.setRange(0, 100)
        self.sld_mod.setValue(module_pct)

        self.cmb_bg = QtWidgets.QComboBox()
        self.cmb_bg.addItems(['真实街区', '纯灰 50%', '深灰 25%', '棋盘'])

        self.chk_hole = QtWidgets.QCheckBox('显示开窗（窗口保持 100% 清晰）')
        self.chk_hole.setChecked(True)

        self.code = QtWidgets.QLineEdit(readOnly=True)
        self.code.setStyleSheet('background:#071019;border:1px solid #1f4f66;padding:6px;'
                                'font-family:Consolas;color:#8fe3f5;')

        self.status = QtWidgets.QLabel()
        self.status.setStyleSheet('color:#7fa6b8;')

        btn_copy = QtWidgets.QPushButton('复制参数')
        btn_save = QtWidgets.QPushButton('记录这一档')
        btn_tex = QtWidgets.QPushButton('打开贴图目录')
        btn_copy.clicked.connect(self._copy)
        btn_save.clicked.connect(self._record)
        btn_tex.clicked.connect(lambda: QtGui.QDesktopServices.openUrl(
            QtCore.QUrl.fromLocalFile(str(TEX_DIR))))

        form = QtWidgets.QGridLayout()
        form.addWidget(self.lbl_alpha, 0, 0, 1, 4)
        form.addWidget(self.sld_alpha, 1, 0, 1, 4)
        form.addWidget(self.lbl_mod, 2, 0)
        form.addWidget(self.sld_mod, 2, 1, 1, 3)
        form.addWidget(QtWidgets.QLabel('背景'), 3, 0)
        form.addWidget(self.cmb_bg, 3, 1)
        form.addWidget(self.chk_hole, 3, 2, 1, 2)
        form.addWidget(self.code, 4, 0, 1, 4)
        row = QtWidgets.QHBoxLayout()
        row.addWidget(btn_copy); row.addWidget(btn_save); row.addWidget(btn_tex)
        row.addStretch(1)
        row.addWidget(self.status)
        form.addLayout(row, 5, 0, 1, 4)

        root = QtWidgets.QVBoxLayout(self)
        root.addWidget(self.canvas, 1)
        root.addLayout(form)

        self.sld_alpha.valueChanged.connect(self.refresh)
        self.sld_mod.valueChanged.connect(self.refresh)
        self.cmb_bg.currentIndexChanged.connect(self._swap_bg)
        self.chk_hole.toggled.connect(self._toggle_hole)
        self.refresh()

    # ---- 状态 ----------------------------------------------------------
    def _swap_bg(self, idx: int):
        w, h = PREVIEW_W, PREVIEW_H
        if idx == 1:
            img = np.full((h, w, 3), 0.5, dtype=np.float32)
        elif idx == 2:
            img = np.full((h, w, 3), 0.25, dtype=np.float32)
        elif idx == 3:
            yy, xx = np.mgrid[0:h, 0:w]
            chk = (((xx // 64) + (yy // 64)) % 2).astype(np.float32)
            img = np.repeat((0.18 + 0.5 * chk)[:, :, None], 3, axis=2)
        else:
            img = Compositor._load_world(self.comp, None)
        self.comp.world = img
        self.refresh()

    def _toggle_hole(self, on: bool):
        self.refresh()

    # ---- 渲染 ----------------------------------------------------------
    @QtCore.Slot()
    def refresh(self):
        alpha = self.sld_alpha.value()
        mod = self.sld_mod.value()
        keep = self.chk_hole.isChecked()

        saved_a = self.comp.bg_a
        if not keep:
            self.comp.bg_a = np.ones_like(saved_a) * float(saved_a.max())
        try:
            rgb = self.comp.render(alpha, mod)
        finally:
            self.comp.bg_a = saved_a

        h, w, _ = rgb.shape
        buf = rgb.tobytes()
        img = QtGui.QImage(buf, w, h, w * 3, QtGui.QImage.Format_RGB888).copy()
        self.canvas.setPixmap(QtGui.QPixmap.fromImage(img).scaled(
            self.canvas.size(), QtCore.Qt.KeepAspectRatio, QtCore.Qt.SmoothTransformation))

        self.lbl_alpha.setText('底板 alpha %d　（%.1f%% 不透明 / 透过 %.1f%%）　贴图当前 %d'
                              % (alpha, alpha / 255.0 * 100, (255 - alpha) / 255.0 * 100,
                                 round(self.comp.ref_alpha)))
        self.lbl_mod.setText('模块层不透明度 %d%%' % mod)
        self.code.setText(stops_line(alpha))

        kx = PREVIEW_W / UI_W; ky = PREVIEW_H / UI_H
        parts = []
        for name, ux, uy in SAMPLES:
            x = min(int(ux * kx), PREVIEW_W - 1); y = min(int(uy * ky), PREVIEW_H - 1)
            p = rgb[y, x]
            lum = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]
            parts.append('%s %.0f' % (name, lum))
        self.status.setText('　|　'.join(parts))

    def resizeEvent(self, e):
        super().resizeEvent(e)
        if hasattr(self, 'status'):
            self.refresh()

    # ---- 动作 ----------------------------------------------------------
    def _copy(self):
        QtWidgets.QApplication.clipboard().setText(self.code.text())
        self.status.setText('已复制到剪贴板')

    def _record(self):
        TRIALS.parent.mkdir(parents=True, exist_ok=True)
        rec = {'alpha': self.sld_alpha.value(), 'module_pct': self.sld_mod.value(),
               'backdrop': self.cmb_bg.currentText()}
        with TRIALS.open('a', encoding='utf-8') as f:
            f.write(json.dumps(rec, ensure_ascii=False) + '\n')
        self.status.setText('已记录到 %s' % TRIALS)


def make_backdrop_from_shot(shot: Path, out: Path):
    """从座舱截图的地图窗口里抠出实时 3D 画面，放大成整屏背景（判断透过率够用）。"""
    im = Image.open(shot).convert('RGB')
    w, h = im.size
    sx, sy = w / UI_W, h / UI_H
    box = (int(470 * sx), int(110 * sy), int(1400 * sx), int(700 * sy))
    crop = im.crop(box).resize((UI_W, UI_H), Image.LANCZOS)
    out.parent.mkdir(parents=True, exist_ok=True)
    crop.save(out)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description='全息座舱底板不透明度调试器')
    ap.add_argument('--tex', type=Path, default=TEX_DIR, help='贴图目录（默认 Saved/holo/tex）')
    ap.add_argument('--world', type=Path, default=None, help='背景图（默认 Saved/holo/world_backdrop.png）')
    ap.add_argument('--shot', type=Path, default=None,
                    help='从一张座舱截图里抠出 3D 窗口当背景，然后保存到 Saved/holo/world_backdrop.png')
    ap.add_argument('--set', type=int, default=None,
                    help='初始底板 alpha（0..255，默认取贴图当前值）')
    ap.add_argument('--module', type=int, default=100, help='初始模块层不透明度（0..100）')
    args = ap.parse_args(argv)

    world = args.world
    if args.shot:
        world = make_backdrop_from_shot(args.shot, SAVED / 'world_backdrop.png')
        print('背景已生成:', world)

    comp = Compositor(args.tex, LAYOUT, world)
    start = int(round(comp.ref_alpha)) if args.set is None else args.set
    app = QtWidgets.QApplication(sys.argv[:1])
    app.setStyle('Fusion')
    w = Tuner(comp, max(0, min(255, start)), max(0, min(100, args.module)))
    w.resize(1320, 900)
    w.show()
    return app.exec()


if __name__ == '__main__':
    sys.exit(main())
