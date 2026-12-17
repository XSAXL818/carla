"""CARLA 全息座舱 · 调试工具台（Qt / PySide6）。

一个固定的界面启动器：左侧永远列出所有小工具，右侧是当前工具的面板。
新工具只需要往 `panels/` 里丢一个 `.py`，启动器（或界面里的「重扫工具」）
就会自动把它列出来——不用改这个文件。

现有工具
--------
    01  底板透明度    T_HoloBg 的 alpha_stops 实时调参
    02  贴图检查器    9 个区域贴图的 RGB / Alpha 与统计
    03  使用说明      启动器用法 + 新增工具的三步

用法
----
    python holo_tools.py                 # 打开工具台
    python holo_tools.py --tool opacity   # 直接落在某个工具上
    python holo_tools.py --list          # 只打印已发现的工具（不进界面）
    python holo_tools.py --shot r18.png  # 顺便刷新 3D 背景图再打开

日常双击同目录的 `holo_tools.cmd` 即可（pythonw，无黑框）。

工具契约（panels/*.py）
-----------------------
    ID       唯一标识（--tool 用）
    ORDER    左侧排序，数字小在上
    TITLE    中文标题
    SUBTITLE 副标题 / 提示
    create(ctx) -> QWidget      ctx 提供 options / compositor() / reset()

C++ 与构建
----------
纯 Python，不碰 C++，不需要编译。
"""
from __future__ import annotations

import argparse
import importlib
import sys
import traceback
from pathlib import Path

from PySide6 import QtCore, QtGui, QtWidgets

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from opacity_tuner import (  # noqa: E402  （必须在 sys.path 之后导入）
    LAYOUT, SAVED, TEX_DIR, Compositor, make_backdrop_from_shot,
)

PANELS_DIR = HERE / 'panels'

QSS = """
QWidget#Root { background: #04080E; }
QFrame#Sidebar {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #071019, stop:1 #050C14);
    border-right: 1px solid #103347;
}
QLabel#BrandSmall { color: #1E90A6; font-family: Consolas; font-size: 10px; }
QLabel#BrandMain  { color: #EAFBFF; font-family: 'Microsoft YaHei UI'; font-size: 19px; font-weight: 700; }
QLabel#BrandSub   { color: #5F8598; font-family: 'Microsoft YaHei UI'; font-size: 10px; }
QFrame#BrandLine  { background: #12415A; border: none; max-height: 1px; }
QToolButton#Tool {
    color: #89AFC1; background: transparent; border: none;
    border-left: 3px solid transparent; padding: 11px 8px 11px 15px;
    text-align: left; font-family: 'Microsoft YaHei UI'; font-size: 13px; font-weight: 600;
}
QToolButton#Tool:hover { background: #0A1B28; color: #CFEAF7; }
QToolButton#Tool:checked { background: #0C2231; border-left: 3px solid #22D3EE; color: #EAFBFF; }
QLabel#SideNote { color: #3D5F70; font-family: 'Microsoft YaHei UI'; font-size: 10px; }
QLabel#ToolTitle { color: #EAFBFF; font-family: 'Microsoft YaHei UI'; font-size: 18px; font-weight: 700; }
QLabel#ToolSub   { color: #5F8598; font-family: 'Microsoft YaHei UI'; font-size: 11px; }
QFrame#HeaderLine { background: #103347; border: none; max-height: 1px; }
QPushButton {
    background: #0C2231; color: #BFE3F2; border: 1px solid #17455C;
    padding: 6px 12px; border-radius: 3px;
    font-family: 'Microsoft YaHei UI'; font-size: 12px;
}
QPushButton:hover { border-color: #22D3EE; color: #EAFBFF; }
QPushButton:pressed { background: #12405A; }
QStatusBar { background: #050C14; border-top: 1px solid #0B2A3B; }
QStatusBar QLabel { color: #4E7386; font-family: 'Microsoft YaHei UI'; font-size: 10px; }
QComboBox {
    background: #0C2231; color: #BFE3F2; border: 1px solid #17455C;
    padding: 4px 8px; border-radius: 3px;
    font-family: 'Microsoft YaHei UI'; font-size: 12px;
}
QComboBox QAbstractItemView {
    background: #0A1B28; color: #BFE3F2; selection-background-color: #12405A;
    border: 1px solid #17455C;
}
QLineEdit {
    background: #071019; color: #8FE3F5; border: 1px solid #17455C;
    padding: 6px; border-radius: 3px; font-family: Consolas; font-size: 12px;
}
QCheckBox { color: #9FC4D6; font-family: 'Microsoft YaHei UI'; font-size: 11px; }
QSlider::groove:horizontal { height: 4px; background: #0E2A3B; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 14px; margin: -6px 0; border-radius: 7px;
    background: #22D3EE; border: 2px solid #04080E;
}
QSlider::sub-page:horizontal { background: #176E84; border-radius: 2px; }
QListWidget {
    background: #060F18; color: #A8C9D9; border: 1px solid #103347;
    font-family: 'Microsoft YaHei UI'; font-size: 12px; outline: none;
}
QListWidget::item { padding: 7px 8px; }
QListWidget::item:selected { background: #0C2231; color: #EAFBFF; border-left: 2px solid #22D3EE; }
QTextBrowser {
    background: #060F18; border: 1px solid #103347; color: #A8C9D9;
    font-family: 'Microsoft YaHei UI'; font-size: 12px;
}
QScrollBar:vertical { background: #060F18; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #17455C; min-height: 30px; border-radius: 5px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal { background: #060F18; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: #17455C; min-width: 30px; border-radius: 5px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
"""


class ToolContext:
    """面板与启动器之间唯一的共享状态。"""

    def __init__(self, options: dict):
        self.options = dict(options)
        self._comp = None

    @property
    def tex_dir(self) -> Path:
        return Path(self.options['tex'])

    @property
    def layout(self) -> Path:
        return LAYOUT

    def compositor(self) -> Compositor:
        if self._comp is None:
            self._comp = Compositor(self.tex_dir, LAYOUT, self.options.get('world'))
        return self._comp

    def reset(self):
        self._comp = None


def discover(reload: bool = False):
    """扫描 panels/*.py，按 ORDER 排序返回模块列表。"""
    importlib.invalidate_caches()
    found = []
    for py in sorted(PANELS_DIR.glob('*.py')):
        if py.name.startswith('_'):
            continue
        name = 'panels.' + py.stem
        try:
            if reload and name in sys.modules:
                mod = importlib.reload(sys.modules[name])
            else:
                mod = importlib.import_module(name)
        except Exception:
            print('跳过 %s：' % py.name, file=sys.stderr)
            traceback.print_exc()
            continue
        if callable(getattr(mod, 'create', None)) and getattr(mod, 'TITLE', None):
            found.append(mod)
        else:
            print('跳过 %s：缺少 TITLE / create(ctx)' % py.name, file=sys.stderr)
    found.sort(key=lambda m: (getattr(m, 'ORDER', 100), m.TITLE))
    return found


class Launcher(QtWidgets.QMainWindow):
    def __init__(self, ctx: ToolContext, modules=None):
        super().__init__()
        self.ctx = ctx
        self.tools = list(modules if modules is not None else discover())
        self._built = set()

        self.setWindowTitle('CARLA 全息座舱 · 调试工具台')
        self.resize(1400, 900)
        self.setMinimumSize(1100, 680)
        self.setStyleSheet(QSS)

        root = QtWidgets.QWidget(objectName='Root')
        root.setAttribute(QtCore.Qt.WA_StyledBackground, True)
        self.setCentralWidget(root)
        outer = QtWidgets.QHBoxLayout(root)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.setSpacing(0)

        outer.addWidget(self._build_sidebar())
        outer.addWidget(self._build_content(), 1)

        self._build_status()
        for n in range(1, 10):
            sc = QtGui.QShortcut(QtGui.QKeySequence('Ctrl+%d' % n), self)
            sc.activated.connect(lambda n=n: self.select(n - 1))
        QtGui.QShortcut(QtGui.QKeySequence('Ctrl+R'), self).activated.connect(self.reload_current)
        QtGui.QShortcut(QtGui.QKeySequence('F5'), self).activated.connect(self.rescan)

    # ---- 外壳 -----------------------------------------------------------
    def _build_sidebar(self) -> QtWidgets.QWidget:
        side = QtWidgets.QFrame(objectName='Sidebar')
        side.setFixedWidth(258)
        lay = QtWidgets.QVBoxLayout(side)
        lay.setContentsMargins(0, 22, 0, 14)
        lay.setSpacing(0)

        brand = QtWidgets.QWidget()
        bl = QtWidgets.QVBoxLayout(brand)
        bl.setContentsMargins(20, 0, 16, 0)
        bl.setSpacing(4)
        bl.addWidget(QtWidgets.QLabel('CARLA  ·  UE 5.8', objectName='BrandSmall'))
        bl.addWidget(QtWidgets.QLabel('HOLO TOOLS', objectName='BrandMain'))
        bl.addWidget(QtWidgets.QLabel('全息座舱 · 调试工作台', objectName='BrandSub'))
        bl.addSpacing(10)
        line = QtWidgets.QFrame(objectName='BrandLine')
        line.setFixedHeight(1)
        bl.addWidget(line)
        lay.addWidget(brand)
        lay.addSpacing(12)

        self.nav = QtWidgets.QVBoxLayout()
        self.nav.setContentsMargins(0, 0, 0, 0)
        self.nav.setSpacing(2)
        lay.addLayout(self.nav, 1)
        self._build_nav()

        note = QtWidgets.QLabel('新增工具：panels/*.py\n自动出现在这里', objectName='SideNote')
        note.setContentsMargins(18, 8, 12, 0)
        lay.addWidget(note)
        return side

    def _build_nav(self):
        while self.nav.count():
            item = self.nav.takeAt(0)
            w = item.widget()
            if w is not None:
                w.deleteLater()
        self.group = QtWidgets.QButtonGroup(self)
        self.group.setExclusive(True)
        self.buttons = []
        for i, m in enumerate(self.tools):
            btn = QtWidgets.QToolButton(objectName='Tool')
            btn.setText('%02d   %s' % (i + 1, m.TITLE))
            btn.setToolTip(getattr(m, 'SUBTITLE', ''))
            btn.setCheckable(True)
            btn.setCursor(QtCore.Qt.PointingHandCursor)
            btn.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
            btn.clicked.connect(lambda _=False, i=i: self.select(i))
            self.group.addButton(btn)
            self.nav.addWidget(btn)
            self.buttons.append(btn)
        self.nav.addStretch(1)

    def _build_content(self) -> QtWidgets.QWidget:
        box = QtWidgets.QWidget()
        lay = QtWidgets.QVBoxLayout(box)
        lay.setContentsMargins(22, 18, 22, 14)
        lay.setSpacing(8)

        head = QtWidgets.QHBoxLayout()
        title_box = QtWidgets.QVBoxLayout()
        title_box.setSpacing(2)
        self.lbl_title = QtWidgets.QLabel(objectName='ToolTitle')
        self.lbl_sub = QtWidgets.QLabel(objectName='ToolSub')
        title_box.addWidget(self.lbl_title)
        title_box.addWidget(self.lbl_sub)
        head.addLayout(title_box, 1)

        btn_reload = QtWidgets.QPushButton('重新读取贴图')
        btn_reload.setToolTip('重新生成贴图后点这里，不用重启工具台（Ctrl+R）')
        btn_reload.clicked.connect(self.reload_current)
        btn_scan = QtWidgets.QPushButton('重扫工具')
        btn_scan.setToolTip('panels/ 目录里新加了文件时点这里（F5）')
        btn_scan.clicked.connect(self.rescan)
        btn_dir = QtWidgets.QPushButton('打开贴图目录')
        btn_dir.clicked.connect(lambda: QtGui.QDesktopServices.openUrl(
            QtCore.QUrl.fromLocalFile(str(self.ctx.tex_dir))))
        head.addWidget(btn_reload)
        head.addWidget(btn_scan)
        head.addWidget(btn_dir)
        lay.addLayout(head)

        line = QtWidgets.QFrame(objectName='HeaderLine')
        line.setFixedHeight(1)
        lay.addWidget(line)

        self.stack = QtWidgets.QStackedWidget()
        for _ in self.tools:
            self.stack.addWidget(QtWidgets.QWidget())
        lay.addWidget(self.stack, 1)
        return box

    def _build_status(self):
        bar = self.statusBar()
        self.status_left = QtWidgets.QLabel('贴图目录  %s' % self.ctx.tex_dir)
        self.status_right = QtWidgets.QLabel()
        bar.addWidget(self.status_left, 1)
        bar.addPermanentWidget(self.status_right)
        self._refresh_status()

    def _refresh_status(self):
        self.status_right.setText(
            '%d 个工具　·　panels/*.py 自动发现　·　Ctrl+1…9 切换' % len(self.tools))

    # ---- 工具切换 -------------------------------------------------------
    def select(self, i: int):
        if not (0 <= i < len(self.tools)):
            return
        self._mount(i)
        self.stack.setCurrentIndex(i)
        self.buttons[i].setChecked(True)
        m = self.tools[i]
        self.lbl_title.setText('%02d / %s' % (i + 1, m.TITLE))
        self.lbl_sub.setText(getattr(m, 'SUBTITLE', ''))

    def _mount(self, i: int, force: bool = False):
        if i in self._built and not force:
            return
        mod = self.tools[i]
        try:
            page = mod.create(self.ctx)
        except (Exception, SystemExit) as exc:
            QtWidgets.QMessageBox.critical(
                self, '工具加载失败', '%s\n\n%s' % (mod.TITLE, exc))
            return
        if force:
            self._built.discard(i)
        old = self.stack.widget(i)
        if old is not None:
            self.stack.removeWidget(old)
            old.deleteLater()
        self.stack.insertWidget(i, page)
        self._built.add(i)

    def reload_current(self):
        i = self.stack.currentIndex()
        if i < 0:
            return
        self.ctx.reset()
        self._mount(i, force=True)

    def rescan(self):
        cur = None
        i = self.stack.currentIndex()
        if 0 <= i < len(self.tools):
            cur = getattr(self.tools[i], 'ID', None)
        mods = discover(reload=True)
        if not mods:
            return
        self.tools = mods
        self._built.clear()
        while self.stack.count():
            w = self.stack.widget(0)
            self.stack.removeWidget(w)
            w.deleteLater()
        for _ in mods:
            self.stack.addWidget(QtWidgets.QWidget())
        self._build_nav()
        self._refresh_status()
        ids = [getattr(m, 'ID', None) for m in mods]
        self.select(ids.index(cur) if cur in ids else 0)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description='CARLA 全息座舱 · 调试工具台')
    ap.add_argument('--tex', type=Path, default=TEX_DIR, help='贴图目录（默认 Saved/holo/tex）')
    ap.add_argument('--world', type=Path, default=None, help='背景图（默认 Saved/holo/world_backdrop.png）')
    ap.add_argument('--shot', type=Path, default=None,
                    help='从一张座舱截图里抠出 3D 窗口当背景，然后保存到 Saved/holo/world_backdrop.png')
    ap.add_argument('--set', type=int, default=None, help='底板透明度工具的初始 alpha')
    ap.add_argument('--module', type=int, default=100, help='模块层初始不透明度（0..100）')
    ap.add_argument('--tool', default=None, help='启动时直接打开的工具 ID')
    ap.add_argument('--list', action='store_true', help='只列出已发现的工具')
    args = ap.parse_args(argv)

    if args.shot:
        print('背景已生成:', make_backdrop_from_shot(args.shot, SAVED / 'world_backdrop.png'))

    modules = discover()
    if args.list:
        for i, m in enumerate(modules, 1):
            print('%02d  %-8s %-8s %s' % (i, getattr(m, 'ID', ''), m.TITLE,
                                          getattr(m, 'SUBTITLE', '')))
        return 0

    app = QtWidgets.QApplication(sys.argv[:1])
    app.setStyle('Fusion')
    ctx = ToolContext({'tex': args.tex, 'world': args.world,
                       'alpha': args.set, 'module': args.module})
    win = Launcher(ctx, modules)
    start = 0
    if args.tool:
        ids = [getattr(m, 'ID', '') for m in modules]
        if args.tool in ids:
            start = ids.index(args.tool)
        else:
            print('未知工具 %r，可选：%s' % (args.tool, ', '.join(ids)), file=sys.stderr)
    win.select(start)
    win.show()
    return app.exec()


if __name__ == '__main__':
    sys.exit(main())
