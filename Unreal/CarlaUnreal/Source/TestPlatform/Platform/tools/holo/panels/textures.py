"""02 · 贴图检查器 —— 看每个区域贴图的 RGB / Alpha，判断「自带底色」从哪来。"""
from __future__ import annotations

from pathlib import Path

import numpy as np
from PIL import Image
from PySide6 import QtCore, QtGui, QtWidgets

from opacity_tuner import load_layout

ID = 'textures'
ORDER = 20
TITLE = '贴图检查器'
SUBTITLE = '9 个区域的 RGB / Alpha 视图 · 不透明度与亮度统计'

MODES = ('棋盘上的实际叠加', 'Alpha 通道', 'RGB（忽略 Alpha）')


class TextureViewer(QtWidgets.QWidget):
    def __init__(self, ctx):
        super().__init__()
        self.tex_dir = Path(ctx.options['tex'])
        self.regions = load_layout(ctx.layout)
        self._a = None          # HxW float 0..1
        self._rgb = None        # HxWx3 float 0..1
        self._rgb8 = None       # HxWx3 uint8，缓存给「RGB」模式

        root = QtWidgets.QHBoxLayout(self)
        root.setContentsMargins(0, 8, 0, 0)
        root.setSpacing(12)

        self.lst = QtWidgets.QListWidget()
        self.lst.setFixedWidth(250)
        for r in self.regions:
            self.lst.addItem('%s   %d×%d' % (r['name'], r['w'], r['h']))
        self.lst.currentRowChanged.connect(self._load)
        root.addWidget(self.lst)

        right = QtWidgets.QVBoxLayout()
        right.setSpacing(8)
        bar = QtWidgets.QHBoxLayout()
        bar.addWidget(QtWidgets.QLabel('视图'))
        self.cmb = QtWidgets.QComboBox()
        self.cmb.addItems(MODES)
        self.cmb.currentIndexChanged.connect(lambda _=0: self._draw())
        bar.addWidget(self.cmb)
        bar.addStretch(1)
        self.lbl_stat = QtWidgets.QLabel()
        self.lbl_stat.setStyleSheet('color:#7fa6b8;')
        bar.addWidget(self.lbl_stat)
        right.addLayout(bar)

        self.canvas = QtWidgets.QLabel(alignment=QtCore.Qt.AlignCenter)
        self.canvas.setMinimumSize(640, 360)
        self.canvas.setStyleSheet('background:#05090f;border:1px solid #103347;')
        right.addWidget(self.canvas, 1)
        root.addLayout(right, 1)

        self.lst.setCurrentRow(0)

    # ---- 数据 -----------------------------------------------------------
    def _load(self, row: int):
        if not (0 <= row < len(self.regions)):
            return
        r = self.regions[row]
        path = self.tex_dir / ('%s.png' % r['tex'])
        if not path.exists():
            self._a = self._rgb = self._rgb8 = None
            self.lbl_stat.setText('缺少 %s —— 先运行 gen_textures.py' % path)
            self.canvas.clear()
            return
        arr = np.asarray(Image.open(path).convert('RGBA'), dtype=np.float32) / 255.0
        self._rgb = arr[:, :, :3]
        self._a = arr[:, :, 3]
        h, w = self._a.shape
        lum = 0.2126 * self._rgb[:, :, 0] + 0.7152 * self._rgb[:, :, 1] + 0.0722 * self._rgb[:, :, 2]
        vis = self._a > 0.02
        cov = float((self._a > 0.5).mean()) * 100.0
        moy = float(lum[vis].mean()) if vis.any() else 0.0
        parts = [
            '%d×%d' % (w, h),
            'alpha  p1 %.0f · 中位 %.0f · p99 %.0f'
            % (np.percentile(self._a, 1) * 255, np.median(self._a) * 255,
               np.percentile(self._a, 99) * 255),
            '覆盖率 %.0f%%' % cov,
            '可见区亮度 %.0f' % (moy * 255),
        ]
        if r['name'] == 'Bg':
            parts.append('顶行 alpha %.0f' % (np.median(self._a[:6, :]) * 255))
        self.lbl_stat.setText('　|　'.join(parts))
        self._draw()

    # ---- 绘制 -----------------------------------------------------------
    def _draw(self):
        if self._a is None:
            return
        mode = self.cmb.currentIndex()
        if mode == 1:
            rgb = np.repeat(self._a[:, :, None], 3, axis=2)
        elif mode == 2:
            rgb = self._rgb
        else:
            h, w = self._a.shape
            yy, xx = np.mgrid[0:h, 0:w]
            chk = (((xx // 48) + (yy // 48)) % 2).astype(np.float32)
            checker = (0.16 + 0.39 * chk)[:, :, None]
            rgb = self._rgb * self._a[:, :, None] + checker * (1.0 - self._a[:, :, None])
        img8 = np.clip(rgb * 255.0 + 0.5, 0, 255).astype(np.uint8)
        h, w, _ = img8.shape
        qimg = QtGui.QImage(img8.tobytes(), w, h, w * 3,
                            QtGui.QImage.Format_RGB888).copy()
        pm = QtGui.QPixmap.fromImage(qimg).scaled(
            self.canvas.size() - QtCore.QSize(8, 8),
            QtCore.Qt.KeepAspectRatio, QtCore.Qt.SmoothTransformation)
        self.canvas.setPixmap(pm)

    def resizeEvent(self, e):
        super().resizeEvent(e)
        if hasattr(self, 'canvas'):
            self._draw()


def create(ctx):
    return TextureViewer(ctx)
