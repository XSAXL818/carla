"""03 · 使用说明 —— 工具台怎么用、怎么加新工具。"""
from __future__ import annotations

from PySide6 import QtWidgets

ID = 'about'
ORDER = 90
TITLE = '使用说明'
SUBTITLE = '启动器用法 · 新增工具的三步 · 常用路径'

HTML = """
<style>
  body { color:#9DBFCF; font-family:'Microsoft YaHei UI'; font-size:12px; }
  h2 { color:#22D3EE; font-size:15px; font-weight:600; margin:20px 0 6px 0; }
  p  { line-height:160%; margin:4px 0; }
  code { color:#8FE3F5; font-family:Consolas; }
  pre { background:#071019; border:1px solid #103347; padding:10px; color:#8FE3F5;
        font-family:Consolas; font-size:12px; }
  td { padding:3px 14px 3px 0; }
  .dim { color:#5F8598; }
  .hi { color:#EAFBFF; }
</style>

<h2>这是什么</h2>
<p>全息座舱 UI 的所有小工具都收在这一台「工具台」里：左边固定列出全部工具，
右边是当前工具的界面。后加的调试工具只要放进 <code>panels/</code>，就会自动出现在
左侧列表 —— 不需要改启动器，也不需要重新打包。</p>

<h2>现有工具</h2>
<table>
  <tr><td class="hi">01 底板透明度</td><td>拖动滑杆实时看 T_HoloBg 从全不透明到几乎透明的效果；
      下面那行代码就是写回 <code>gen_textures.py</code> 的 <code>alpha_stops</code>。</td></tr>
  <tr><td class="hi">02 贴图检查器</td><td>逐个看 9 个区域贴图的 RGB / Alpha / 棋盘叠加，
      用来判断「这块底色是哪来的」。</td></tr>
</table>

<h2>新增一个工具（三步）</h2>
<p>在 <code>Source/TestPlatform/Platform/tools/holo/panels/</code> 下新建一个 <code>.py</code>：</p>
<pre>ID       = 'grid'
ORDER    = 30            # 左侧排序，数字小的在上
TITLE    = '网格密度'
SUBTITLE = 'T_HoloBg 的 44px 环境网格'

def create(ctx):
    return MyWidget(ctx)     # 任意 QWidget 都行</pre>
<p>保存后在工具台里按 <span class="hi">F5</span>（或点右上角「重扫工具」）即可看到它，
不用重启。工具之间可以用 <code>ctx.compositor()</code> 共享同一套合成数据，
<code>ctx.options</code> 里是启动参数。</p>

<h2>日常流程</h2>
<p>1. 改 <code>gen_textures.py</code> → 运行它重新烘焙贴图。</p>
<p>2. 回到工具台点「重新读取贴图」（Ctrl+R），新贴图立刻生效。</p>
<p>3. 选好数值后把参数行复制给我，我再同步代码、跑 apply 与截图。</p>

<h2>常用路径</h2>
<table>
  <tr><td class="dim">贴图产物</td><td><code>Saved/holo/tex/*.png</code></td></tr>
  <tr><td class="dim">区域布局</td><td><code>tools/holo/layout_v2.json</code></td></tr>
  <tr><td class="dim">试色记录</td><td><code>Saved/holo/opacity_trials.jsonl</code></td></tr>
  <tr><td class="dim">设计规范</td><td><code>tools/holo/HOLO_UI_DESIGN_SPEC.md</code></td></tr>
</table>

<h2>说明</h2>
<p class="dim">工具台是纯 Python（PySide6 + Pillow + numpy），只读贴图与截图，
不修改任何资产，也不涉及 C++ 或编译。双击 <code>tools/holo/holo_tools.cmd</code> 即可打开，
或从命令行：</p>
<pre>python Source/TestPlatform/Platform/tools/holo/holo_tools.py</pre>
"""


def create(ctx):
    box = QtWidgets.QTextBrowser()
    box.setOpenExternalLinks(True)
    box.setHtml(HTML)
    return box
