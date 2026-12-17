# 全息座舱（Holo Cockpit）美术生成管线

CARLA UE5 测试平台「全息座舱」界面（WBP_CarlaHoloCockpit / L_HoloConfigUi）的美术不是手工画的：
座舱本体 = **9 张区域贴图** + **140 个 UMG TextBlock**。贴图，以及这 140 条文本的
字号 / 颜色 / 位置 / 内容，全部由本目录下的 Python 脚本生成。

把这批脚本从临时目录（Saved/holo）搬进版本库的目的只有一个：**排版可复现、可评审**。
拿到仓库的人都能跑出同一套贴图与同一份排版文件；评审时看的是 diff，
而不是"某人本地 Saved 里的某个 png"。

## 文件

| 文件 | 作用 |
| --- | --- |
| gen_common.py | 绘图底座：4x 超采样 Layer、字体度量、颜色助手，以及 add_text / add_para / seg_ctrl / checkbox 等布局登记函数 |
| gen_textures.py | 版式真源：6 级字号 + 配色 + 每个区域的几何 + 140 条文本；产出贴图、layout_v2.json、hotspots.json、preview_v2.png 和 C++ 几何头 |
| apply_layout.py | 在 UE 内运行：导入 9 张贴图，并按 layout_v2.json 重刷 140 个 TextBlock |
| holo_tools.py | **调试工具台**（Qt）：固定界面，左侧列出全部小工具；新工具放进 panels/ 自动出现 |
| holo_tools.cmd | 双击打开工具台（pythonw，无黑框） |
| panels/*.py | 工具台面板：opacity（底板透明度）/ textures（贴图检查器）/ about（使用说明） |
| opacity_tuner.py | 底板透明度面板的实现，也可单独运行 |
| HOLO_UI_DESIGN_SPEC.md | 座舱视觉规范：配色、半透明底板、弧屏、地图卡片、全景斜度顶栏 |
| TYPOGRAPHY_SPEC.md | **字体排印美术规范 v1.0**：三套专属字体架构、七级字阶、金属字体材质与中英混排纪律 |
| fonts/build_carla_fonts.py | 自研 `CarlaHoloDisplay.ttf` / `CarlaHoloMono.ttf` 矢量字体生成 + NotoSansSC 定制静态字重切分 |
| fonts/build_ue_fonts.py | 在 UE 内导入 5 个 Inline `UFontFace`、组装 3 个复合 `UFont` 并生成 2 个金属 `FontMaterial` |
| fonts/render_specimen.py | 渲染 1920×1460 全字阶视觉样本图（含旧默认字体 vs 新体系直出对比） |
| prep_map_shots.py | 地图卡片的截图裁剪：把人工截的关卡图裁成 16:9、缩到 704x396，交给 apply_layout.py 导入 |
| render_map_shots.py | 地图卡片的自动取景渲染：起模拟器、load_world、俯拍每张关卡，产出同样的 T_Map_*.png |
| gen_build.py | **历史参考**：当初 MCP 通道用的 build_chunk0..3.py 生成器；MCP 通道已失效，不要执行 |
| layout.json | 旧基线排版（v1），生成器拿它做 140 条文本的顺序 guard |
| layout_v2.json | 当前排版（v2），生成器写出、apply_layout.py 读取 |
| README.md | 本文件 |

## 依赖

- Python 3（本项目用 <conda>/envs/chat_carla/python.exe）
  - Pillow（绘制）、numpy（渐变）、fontTools（查字体 cmap 覆盖率，找不到字就回退 CJK 字体）
- UE 字体目录：<引擎>/Engine/Content/Slate/Fonts，需要
  Roboto-Regular.ttf / Roboto-Bold.ttf / DroidSansMono.ttf / DroidSansFallback.ttf
- apply_layout.py 必须在 UE 编辑器里跑（它用 unreal Python API）

## 环境变量

脚本里没有任何机器绝对路径，全部由环境变量 + 相对脚本位置推导。

| 变量 | 含义 | 默认值 |
| --- | --- | --- |
| HOLO_ROOT | 工作目录：贴图 / 预览 / hotspots / 报告 | <工程根>/Saved/holo |
| HOLO_TEX_OUT | 贴图输出目录 | <HOLO_ROOT>/tex |
| HOLO_LAYOUT_OUT | layout_v2.json 输出路径 | <脚本目录>/layout_v2.json |
| HOLO_BASELINE | 140 条文本的顺序基线 | <脚本目录>/layout.json |
| HOLO_GEOMETRY_HEADER | 生成的 C++ 几何头 | <工程根>/Source/TestPlatform/Private/TestPlatformHoloGeometry.h |
| HOLO_HOTSPOTS_OUT | hotspots.json 输出路径 | <HOLO_ROOT>/hotspots.json |
| HOLO_PREVIEW_OUT | preview_v2.png 输出路径 | <HOLO_ROOT>/preview_v2.png |
| HOLO_FONT_DIR | UE 字体目录（直接指向 Slate/Fonts） | 由下面两个变量推导 |
| UE_ENGINE_ROOT | UE 引擎根目录 | 无（必须设置，或改用 TESTPLATFORM_UE_ENGINE） |
| TESTPLATFORM_UE_ENGINE | 同上，备用名 | 无 |
| HOLO_LAYOUT | apply_layout.py 读的排版文件 | <脚本目录>/layout_v2.json |
| HOLO_COMPACT | gen_build.py 读的紧凑排版 | <HOLO_ROOT>/layout_compact.json |

在别的机器上（PowerShell）：

    $env:UE_ENGINE_ROOT = "<你的 UE 引擎根目录>"   # UE 引擎根目录
    $env:HOLO_ROOT      = "<工程根>/Saved/holo"

找不到字体目录时，脚本会直接报错并提示该设哪个变量（不会静默画错字形）。

## 跑一遍：生成贴图

    $env:UE_ENGINE_ROOT = "<你的 UE 引擎根目录>"
    & "<conda>/envs/chat_carla/python.exe" "Source/TestPlatform/Platform/tools/holo/gen_textures.py"

**输入**：layout.json（顺序基线）+ UE 字体
**输出**：

- 9 张区域贴图 -> <HOLO_ROOT>/tex/T_Holo*.png（构建产物，**不入库**）
- layout_v2.json -> 脚本目录（**入库**，当前排版真源）
- hotspots.json / preview_v2.png -> <HOLO_ROOT>（构建产物，不入库）
- TestPlatformHoloGeometry.h -> Source/TestPlatform/Private/（**入库**，生成的）

命令行参数（可替代同名环境变量）：
--root、--out-dir、--layout-out、--baseline、--header-out、--hotspots-out、--preview-out。

例如只想验证、不想动仓库里的产物：

    & "<conda>/envs/chat_carla/python.exe" "Source/TestPlatform/Platform/tools/holo/gen_textures.py" --layout-out "Saved/holo/layout_v2.json" --header-out "Saved/holo/TestPlatformHoloGeometry.h"

## 跑一遍：应用到 UMG

在 **UE 编辑器内**（Output Log -> Python 控制台）：

    exec(open(r'<工程根>/Source/TestPlatform/Platform/tools/holo/apply_layout.py').read())

它会：

1. 把 <HOLO_ROOT>/tex/*.png 重新导入 /Game/TestPlatform/UI/Holo/Tex（覆盖同名资产）；
2. 按 layout_v2.json 逐个刷 140 个 TextBlock（T000..T139）的
   文本 / 字号（px x 0.75 = UMG point）/ 颜色 / 对齐 / 位置 / z 序；
3. 保存 WBP_CarlaHoloCockpit，并把结果写到 <HOLO_ROOT>/apply_layout_report.json。

注意：这个脚本会**修改 UMG 资产**（Content/ 下的 WBP），只在确认要刷样式时才跑。

## 调试工具台（holo_tools.py）

日常调参都在这里：双击 `holo_tools.cmd`，或

    & "<conda>/envs/chat_carla/python.exe" "Source/TestPlatform/Platform/tools/holo/holo_tools.py"

- **01 底板透明度**：实时合成 T_HoloBg + 9 个模块层，拖 alpha 看效果；
  下面那行就是写回 gen_textures.py 的 `alpha_stops`，可直接复制；
- **02 贴图检查器**：逐个看区域贴图的 RGB / Alpha / 棋盘叠加，用来判断「这块底色哪来的」；
- **03 使用说明**：启动器用法与新增工具的模板。

新增工具：在 `panels/` 下新建一个 `.py`，给出 `ID / ORDER / TITLE / SUBTITLE / create(ctx)`，
保存后在工具台里按 F5 即可，不需要改启动器、不需要重启。
工具台是纯 Python（PySide6 + Pillow + numpy），只读贴图与截图，不改资产，不涉及 C++ 与编译。

快捷键：Ctrl+1..9 切换工具，Ctrl+R 重新读取贴图，F5 重扫 panels/。

## 地图卡片的截图

左栏现在是**可滚动的地图列表**，每张卡片里放的是**该关卡自己的真实画面**。
卡片图区是 350x197（16:9，和游戏窗口同比例），在座舱里由 Slate 的 SImage 贴上去。

截图有两条路，产出同名同规格的文件（`T_Map_<MapId>.png`，704x396）：

**A. 自动渲染**（render_map_shots.py）

    & "<conda>/envs/chat_carla/python.exe" "Source/TestPlatform/Platform/tools/holo/render_map_shots.py" --engine-root "<你的 UE 引擎根目录>" --port 2030

它自己起模拟器、逐张 load_world、在建成区上空架一台 RGB 相机俯拍，收尾一定把
模拟器关掉。取景是解出来的：相机位置由建成区包围盒和高度决定，
只解 (yaw, pitch) 让建成区居中并刚好装满画面（离屏验证 fill=0.94、居中偏差 < 0.2 px）。
**这个脚本需要独占引擎**：跑之前先关掉本工程的 UnrealEditor。

**B. 人工截图**（prep_map_shots.py）

模拟器或客户端窗口里手动截 4 张图，存到 `<HOLO_ROOT>/shots_raw/`，
文件名 `T_Map_Town10HD.png` / `T_Map_Town01.png` / `T_Map_Town04.png` / `T_Map_Town07.png`
（扩展名 png/jpg/jpeg/bmp/webp 都行，`Town10HD.png` 这种简写也认），然后：

    & "<conda>/envs/chat_carla/python.exe" "Source/TestPlatform/Platform/tools/holo/prep_map_shots.py"

它会居中裁到 16:9、缩到 704x396，存成 `<HOLO_ROOT>/shots/T_Map_<MapId>.png`。
也可以显式指定：`--map Town10HD=D:/tmp/a.png`。

两条路都汇到同一处：`apply_layout.py` 把 `<HOLO_ROOT>/shots/T_Map_*.png` 导入
`/Game/TestPlatform/UI/Holo/Shots`，座舱按 `T_Map_<MapId>` 的名字找。

## 约定

- **Source/TestPlatform/Private/TestPlatformHoloGeometry.h 由 gen_textures.py 生成，不要手改。**
  里面的每个矩形都是座舱 1920x1080 设计稿里的像素坐标，热区因此不会和它压着的那张画错位。
  改了贴图或版式就重跑生成器，让它重写这个头。
- layout.json / layout_v2.json 是排版真源，**入库**；贴图 png 是构建产物，**不入库**。
- **想让某条文本不出现在界面上，不要删掉它的登记。** 140 条文本的顺序就是
  UMG TextBlock 的索引（T000..T139），删一条会让后面所有索引整体错位。
  正确做法是给它打 `"hidden": true`（gen_common.add_text 的 hidden 参数）：
  apply_layout.py 会把对应的 TextBlock 置成 Collapsed，预览图也跳过它。
  现在打了 hidden 的是 25 条：
  - 左栏整组旧文本 T009..T029（01 编号、中文标题、搜索框、旧卡片说明）——
    左栏已经是可滚动的地图卡片列表，这些文字一个都不该出现；
    C++ 里那段 SetVisible(9..29,false) 是同一件事的运行时兜底。
  - 编号下的英文副标题：T065（03 天气）、T091（04 智驾）、T109（05 运行）、T127（06 摘要）。
- 140 条文本的顺序就是 UMG TextBlock 的索引（T000..T139）：顺序一变，
  apply_layout.py 就会把样式刷到错误的控件上。所以生成器每次都会拿 layout.json
  做顺序 guard，条数或顺序变了会直接 assert 失败。
  目前只允许两处内容变化（见 gen_textures.py 里的 ALLOWED）：

  - index 5：顶栏 SERVER 行 —— 曾经烘焙的是假串
    "● SERVER: 127.0.0.1:2000 | REAL-TIME SYNC"（写死了面板并不假设的端点，
    还在模拟器不在时一直宣称实时同步），现改为中性占位 "● SERVER — · 未连接"。
    真实端点与连接状态由后端上报，运行时由
    TestPlatformHoloHost::RefreshTexts() 用 SetText 覆盖。
  - index 6：假的性能行 -> "● 后端目录实时同步"

- 字号只有 6 级（gen_textures.py 的 type scale），写入 UMG 时统一 x 0.75：

| 级别 | px | UMG point | 颜色 | 用途 |
| --- | --- | --- | --- | --- |
| H1 | 24 | 18 | #ffffff | 页面标题 |
| H2 | 20 | 15 | #eef8ff | 区块标题 |
| H3 | 16 | 12 | #22d3ee | 卡片 / 行标题 |
| B1 | 14 | 10.5 | #cfe3f2 | 控件正文 |
| B2 | 13 | 9.75 | #8fb2cc | 次要信息 |
| C  | 12 | 9 | #6f8ea8 | 说明 / 等宽脚注 |


## 座舱窗口尺寸：钉死 1600×900（不用比例锁）

座舱窗口的尺寸是**钉死**的，不是「按比例可缩放」。这是二选一里的一个，这里写清楚为什么，
以及它是怎么做到的（都在 `TestPlatformModule.cpp` 的 `LockViewportWindow` 里）。

**为什么不走「比例锁定」（WM_SIZING）**：

- 座舱美术在**任何**窗口尺寸下都是等比缩放的：根节点是 `SScaleBox` + `Stretch(ScaleToFit)`，
  里面套一个 `SBox(1600x900)`（`TestPlatformHoloHost.cpp`）。所以比例锁买不到任何画面收益，
  只能让窗口变大变小，而座舱的热区、截图取证都是按像素对到 1600×900 画布上的。
- 真正的「拖动时保持 16:9」只能靠 `WM_SIZING`，那要替换引擎的窗口过程
  （`FWindowsApplication::MessageProc`）。引擎没有给这个钩子，外部子类化会和引擎自己的
  消息处理抢同一个窗口过程，属于拿引擎稳定性赌一个像素级收益。
- 引擎**原生**支持另一种钉法：`WM_GETMINMAXINFO` 读的是 Slate 的 `FWindowSizeLimits`
  （`WindowsApplication.cpp:3026`），把 min 和 max 设成同一个值即可，不需要子类化。

**钉死怎么做到的（以及它原本差在哪）**：

只靠引擎的 min==max 其实钉不住，有两个洞：

1. 引擎在 `WM_GETMINMAXINFO` 里只给 **max** 加了系统边框，min 没加
   （`AdjustWindowRectEx` 的差值），所以窗口还能被拖小一个边框（16×39 px）。
2. 窗口带 `WS_MAXIMIZEBOX` 时可以最大化，而**最大化窗口不看 track size**——这一下就把
   「钉死」整个破掉。

所以额外做了一步：把窗口样式里的 `WS_THICKFRAME` 和 `WS_MAXIMIZEBOX` 摘掉
（`HoloWindowLock::Freeze`，只改样式、不碰窗口过程），并把客户区尺寸原样还回去
（摘掉边框会把它的像素还给客户区）。摘掉之后：

- 用户拖不动边框（没有可拖的尺寸框），
- 最大化按钮**点了没反应**（实测：点击标题栏最大化按钮、标题栏双击，`IS_ZOOMED` 仍是 False，
  客户区仍是 1600×900；只有程序化发 `WM_SYSCOMMAND/SC_MAXIMIZE` 会把 zoomed 标志置上，
  但窗口尺寸一点没变，`SC_RESTORE` 即可复位），
- 键盘缩放这条路也因为没有 `WS_THICKFRAME` 而走不通（机制上关闭，未单独实测），
- 客户区仍然是 **1600×900**——热区与画面的像素对应关系不变。

实测（`Saved/holo/holo-window.ps1` 直接向窗口发 `WM_GETMINMAXINFO` 回读）：

| | 改之前 | 改之后 |
| --- | --- | --- |
| STYLE | `0x14CF0000` | `0x14CA0000` |
| WS_THICKFRAME | True | **False** |
| WS_MAXIMIZEBOX | True | **False** |
| CLIENT | 1600x900 | **1600x900**（不变） |
| TRACK_MIN / MAX | 1600x900 / 1616x939 | 同上（框没了，拖不动就是钉死） |

日志里每次都会留一行：`window size lock: took the sizing frame and the maximise button away ...`，
紧接着是引擎自己的那行 `window size lock: pinned ... to 1600x900 (min == max, DPI scale 1.00)`。

## 验收用的测试工具（在本目录下）

| 文件 | 作用 |
| --- | --- |
| holo-window.ps1 | 窗口探针：向窗口发 `WM_GETMINMAXINFO` 回读尺寸约束、读 `GWL_STYLE`、报客户区尺寸 |
| delay-proxy.ps1 | 把后端回答压后的代理：`-DelaySeconds`（`/sessions/current`）与 `-GateDelaySeconds`（`/maps`、`/health`），用来把闸门竞态的时序**确定化** |
| race-cycle.ps1 | 闸门竞态的整场演练：造一条遗留的 error 会话、起座舱、等竞态出现 |

这三个脚本只用于验收取证，不参与运行时；它们用的是 `mavis-trash` 之外的方式清理即可。

## gen_build.py（历史参考）

gen_build.py 把 layout_compact.json 拆成 build_chunk0..3.py —— 那是当初通过
UE 内 MCP 通道（UMGToolSet / ObjectTools.set_properties）批量搭 UMG 控件时用的。

**该 MCP 通道在本项目已失效**，这些 chunk 脚本不要执行；文件仅作为历史留档，
说明座舱控件当初是怎么批量搭起来的。现在要刷样式请用 apply_layout.py。
