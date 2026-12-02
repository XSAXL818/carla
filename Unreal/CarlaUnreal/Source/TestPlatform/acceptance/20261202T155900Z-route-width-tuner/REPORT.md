# Acceptance — round 1 — 2026-12-02T15:59Z

Verdict: **PASS**

Task (raw, verbatim):

> 你要在 CARLA UE5 的测试平台项目里做一个「路线线宽实时调节工具」。只改后端 Python + 新增一个工具脚本，**不要碰 C++**、**不要改任何最终常量的值**（那是用户调完之后的事）。
>
> 项目根：`C:\GameProject\CarlaUE5\carla`
> 工作目录：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform`
>
> ### 背景（已经查证过的事实，不要重新摸索）
> 路线是用 `world.debug.draw_line` 逐段画的，代码在 `Platform/backend/app/session_runner.py`：
> - `:3161-3164` 画线循环，每段一个 `draw_line`
> - 重画节拍 `ROUTE_DRAW_EVERY_S = 1.0`（`:147`），`ROUTE_DRAW_LIFE_S = 3.0`（`:146`）
> - `_route_thickness()` 在 `:2544-2573`，当前是**屏幕像素**模式：`thickness = pixels * distance / ROUTE_FOCAL_PX`，最后被 `ROUTE_MIN_THICKNESS_M = 0.05` / `ROUTE_MAX_THICKNESS_M = 60.0` 夹取
> - 常量：`ROUTE_LINE_PIXELS = 26.0`（跟随，`:106`）、`ROUTE_OVERVIEW_LINE_PIXELS = 12.0`（俯瞰，`:107`）、`ROUTE_FOCAL_PX = 1604.6`（`:108`，实测标定值）、`ROUTE_DEFAULT_OVERVIEW_HEIGHT_M = 676.0`、`ROUTE_DEFAULT_FOLLOW_HEIGHT_M = 20.0`
> - 颜色 `ROUTE_COLOR_RGB = (0, 235, 255)`
> - 状态里已暴露 `width_px_follow`（`:3730`）
>
> 现有折算关系（写工具时要显示给用户看，务必算对）：
>
> | 视角 | 相机距离 | 26/12 px 折算世界宽度 | 占 3.5 m 车道 |
> |---|---|---|---|
> | 跟随 | 21.6 m | 0.35 m | 10% |
> | 俯瞰 | 676 m | 5.05 m | 144% |
>
> `carla.Waypoint.lane_width` 在 `chat_carla` 环境里确认存在（`hasattr` 为 True）。
>
> ### 要做的事
>
> #### 一、后端：把两个像素常量改成运行时可改
> 在 `session_runner.py` 里加一个模块级可变配置（**不要**用 `global` 散落各处，用一个 dict 或小 dataclass）：
>
> ```python
> _ROUTE_WIDTH = {
>     "mode": "pixels",          # "pixels" | "lane_ratio"
>     "follow_px": 26.0,
>     "overview_px": 12.0,
>     "lane_ratio": 0.10,        # 只在 mode == "lane_ratio" 时用
> }
> ```
>
> `_route_thickness()` 改成读这个 dict：
> - `mode == "pixels"`：保持现有公式不变（`pixels * distance / ROUTE_FOCAL_PX`），两个视角分别取 `follow_px` / `overview_px`
> - `mode == "lane_ratio"`：`thickness = lane_width * lane_ratio`，**与相机距离无关**；`lane_width` 取该段所在 waypoint 的车道宽度，取不到时用路线上已统计到的平均值，再取不到用 3.5 m 兜底
> - 两种模式都要过 `ROUTE_MIN_THICKNESS_M` / `ROUTE_MAX_THICKNESS_M` 夹取
>
> 车道宽度统计：在 `_cache_route_points()` 或路线规划处顺带记一份「路线上所有 waypoint 的 `lane_width` 平均值」，存进 session，供 `lane_ratio` 模式和状态接口使用。注意路线点当前可能只存了 `carla.Location`（画线只需要位置），**不要为此重构 `_route_points`**——单独存一个 `self._route_lane_width_avg` 即可。
>
> #### 二、后端：新增两个 HTTP 端点
> 在 `Platform/backend/app/main.py` 里（按现有风格加，注意路由顺序，静态路径要在参数路径之前）：
>
> **`GET /route/width`** 返回：
> ```json
> {
>   "mode": "pixels",
>   "follow_px": 26.0,
>   "overview_px": 12.0,
>   "lane_ratio": 0.10,
>   "lane_width_m": 3.5,
>   "derived": {
>     "follow_m": 0.35,
>     "follow_px_on_screen": 26.0,
>     "follow_lane_pct": 10.0,
>     "overview_m": 5.05,
>     "overview_px_on_screen": 12.0,
>     "overview_lane_pct": 144.0
>   },
>   "active_session": "20261202-..." 或 null
> }
> ```
> `derived` 里的数字要**用当前 mode 实际会算出的值**，不是固定写死的 26/12。`lane_width_m` 来自当前会话统计，没有会话就返回 3.5（CARLA 默认车道宽）。`follow_px_on_screen` 的含义是「当前模式下，跟随视角在屏幕上看起来多少像素」，即 `thickness_at_21.6m * ROUTE_FOCAL_PX / 21.6`。
>
> **`POST /route/width`** 接受：
> ```json
> { "mode": "lane_ratio", "follow_px": 26.0, "overview_px": 12.0, "lane_ratio": 0.10 }
> ```
> - 字段都可选，只改传了的
> - 校验：`follow_px`/`overview_px` 在 1–200 之间，`lane_ratio` 在 0.01–3.0 之间，`mode` 只能是两个值之一，否则 **400 + 明确中文文案**
> - 成功后**立即触发一次重画**：置 `bForceRouteDraw = True`（`session_runner.py:3147` 已有这个变量），不要让用户等 1 秒
> - 返回与 `GET` 相同的结构
>
> 没有活动会话时 `POST` 也要成功（用户可能先调参再加载地图），返回里 `active_session: null`。
>
> #### 三、新工具：PySide6 调参界面
> 新文件 `Platform/tools/route_width_tuner.py`，**只通过 HTTP 调后端，不 import carla**。
>
> 环境：`C:\SoftWare\MiniConda\envs\chat_carla\python.exe`，PySide6 6.11.1 已装（确认过）。不要新增依赖。
>
> 界面要求（用中文，风格简洁，深色主题贴近编辑器）：
>
> ```
> ┌─ 路线线宽调节 ──────────────────────────────┐
> │ 后端  http://127.0.0.1:8765   ● 已连接       │
> │ 会话  20261202-xxxx  preview                 │
> │ 车道宽 3.50 m                                │
> │                                              │
> │ 模式   (•) 屏幕像素   ( ) 车道比例            │
> │                                              │
> │ 跟随视角  [======●=========]   26.0 px       │
> │ 俯瞰视角  [===●============]   12.0 px       │
> │ 车道比例  [==●=============]   10 %          │
> │                                              │
> │ ── 折算 ────────────────────────────────────  │
> │ 跟随   0.35 m   占车道 10.0%   屏幕 26 px     │
> │ 俯瞰   5.05 m   占车道 144%    屏幕 12 px     │
> │                                              │
> │ [ 恢复默认 ]   [ 复制常量 ]                  │
> └──────────────────────────────────────────────┘
> ```
>
> - 三个滑块，未激活模式的那组置灰（但保留数值显示）
> - 滑块拖动时**实时** POST（加 80–120 ms 防抖，避免拖一次发几十个请求）
> - 折算区数字随拖动更新
> - 「恢复默认」= `follow_px 26, overview_px 12, lane_ratio 0.10, mode pixels`
> - 「复制常量」把当前值格式化成可粘贴的 Python 常量块放进剪贴板，例如：
>
> ```python
> ROUTE_LINE_PIXELS = 26.0
> ROUTE_OVERVIEW_LINE_PIXELS = 12.0
> # 或
> ROUTE_LANE_RATIO = 0.10
> ```
> - 后端连不上时界面照常显示但置灰，顶栏红点 + 一行提示，不要崩
> - 启动方式：`python Platform/tools/route_width_tuner.py`，可选参数 `--backend http://127.0.0.1:8765`
>
> #### 四、测试
> 在 `Platform/backend/tests/` 加 `test_route_width_api.py`，用**标准库 unittest**（这个项目没有 pytest），覆盖：
>
> - `_route_thickness()` 在 pixels 模式下的值与改动前一致（回归：默认值必须还是 26/12 的行为）
> - 切到 `lane_ratio` 模式后，thickness 与相机距离无关
> - 两个端点的参数校验（越界、非法 mode 都 400）
> - `POST` 后 `GET` 能读回
> - 没有活动会话时两个端点都不报 500
>
> 跑法：`cd Platform/backend && python -m unittest discover -s tests`（**不要加** `-t .`，会报 `ImportError: Start directory is not importable`）。
>
> #### 五、实拍验证（这条最重要，不要跳过）
> 必须给出**线宽真的变了**的视觉证据，不能只贴测试通过：
>
> 1. 起后端（8765），用 API 建一个 Town10HD 的 preview 会话（`POST /sessions/preview_map`），等 `state=preview` 且有路线
> 2. `POST /route/width` 依次设：`pixels 26/12`（默认）→ `pixels 8/4` → `pixels 60/30` → `lane_ratio 0.10` → `lane_ratio 0.50`
> 3. 每一步等 1.5 秒后**截图**（用 `PrintWindow(hwnd, hdc, 3)`，flag 2 会返回全黑；或用后端的 CARLA client 直接开相机抓图——优先用后者，更快更稳），保存到 `Saved/route-width-tuner/`
> 4. 用像素测量确认：同一条扫描线上青色像素数随设定值单调变化（写个几行的小脚本数 `(0,235,255)` 附近的像素即可）
> 5. 把测量结果和截图路径写进报告
>
> 我用过这套流程，编辑器/后端起一次很慢（编辑器 ~50 s、加载地图 ~40 s、preview ~5 s），所以**边跑边把日志写文件**，别攒着最后一起输出。
>
> ### 硬约束（必须遵守）
>
> - **Unreal 编辑器是单例**：任何时刻只有一个写者。如果你需要起编辑器，先确认没有别的 `UnrealEditor` 进程在跑；每次起进程带独立的 `-ABSLOG=<不同路径>`。
> - **不要 cook**、不要打包（这台机器 cook 会 30–45 分钟满载，之前崩过三次）。
> - 起编辑器时**不要并行跑其他重负载**（用户机器是笔记本，`Kernel-Processor-Power` 六小时 48 次降频事件）。
> - 不改任何最终常量值（`ROUTE_LINE_PIXELS` 等保持 26.0/12.0 作为默认），工具只是让它们运行时可改。
> - 不碰 C++、不碰 `STestPlatformUI.cpp`、不碰面板（那是另一个 agent 的地盘）。
> - 改完自己跑一遍 `python -m unittest discover -s tests`，把输出原文贴进报告。
>
> ### 交付报告要包含
>
> 1. 改了哪些文件、每个文件干什么（附关键行号）
> 2. 两个端点的实际响应样例（curl 或 python 请求的原文）
> 3. 五档设定的实测青色像素数表格 + 截图路径
> 4. 单元测试输出原文（`Ran N tests ... OK`）
> 5. 工具界面的截图（起起来截一张，证明能用）
> 6. 没做到的部分如实说明

Project: `C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal`

## Environment provenance

- Unreal MCP endpoint: **未使用** — 本任务无编辑器面（纯 Python 后端 + PySide6 工具）。取证开始时 `Get-Process UnrealEditor*` 计数 = 0，无 PIE 可做，无 build。
- Editor PID / projectName: none（无编辑器进程）。
- MCP session id: n/a（未建立 MCP 会话，故无 "Unknown session id" 类误判风险）。
- PIE state at start / end: n/a。
- Build command: n/a（无 C++ 改动；`git diff --stat` 无 C++ 文件）。
- Backend under test: `http://127.0.0.1:8765`（pid 30056，`pythonw.exe run.py`）+ 我另起的一台干净实例 `http://127.0.0.1:8799`（pid 17472，测完已 `Stop-Process`，8799 已关闭）。
- Python: `C:\SoftWare\MiniConda\envs\chat_carla\python.exe`（`launch.ps1 -Check` 解析结果）。
- Repo HEAD: `751efc83f`；工作树改动见下表。
- CARLA 模拟器：取证期间**未运行**（2000 端口空闲；8765 的 `/health` 报 `CARLA 未运行`，会话 `state="error"`）。

## 改动范围（我自己 `git status/diff` 取得）

```
 Unreal/CarlaUnreal/Docs/BUGS-PENDING.md            |  68 ++++++++
 .../TestPlatform/Platform/backend/app/main.py      | 132 +++++++++++++-
 .../Platform/backend/app/session_runner.py         | 189 ++++++++++++++++++++-
```
未跟踪：`Platform/backend/tests/test_route_width_api.py`、`Platform/tools/route_width_tuner.py`。
`Docs/BUGS-PENDING.md` mtime `2026-12-02 22:55:48`，早于实现开工（`run.log` 首行 23:13:39），内容是 B12（`carla_bridge._probe()` 每 5 s 新建 client），与本任务无关 → 判为别人的既有改动，不计入本任务越界。**除这 5 项外无任何 C++/`STestPlatformUI.cpp`/面板改动。**

## L1 checks (objective)

| Check | Command/tool | Raw result | Passed |
|---|---|---|---|
| 常量字面值未变 | `Select-String session_runner.py '^ROUTE_'` | `:106 ROUTE_LINE_PIXELS = 26.0`、`:107 ROUTE_OVERVIEW_LINE_PIXELS = 12.0`、`:108 ROUTE_FOCAL_PX = 1604.6`、`:115 ROUTE_MIN_THICKNESS_M = 0.05`、`:116 ROUTE_MAX_THICKNESS_M = 60.0` | yes |
| `_ROUTE_WIDTH` 是模块级 dict + 锁 | 同上 | `:165 _ROUTE_WIDTH = {`、`:171 _ROUTE_WIDTH_LOCK = threading.Lock()`、`:172 _ROUTE_WIDTH_MODES = ("pixels", "lane_ratio")`、`:182 _route_width_snapshot()`、`:193 _route_width_update(patch)`、`:207 _route_thickness_for(distance_m, *, follow, ...)` | yes |
| 两种模式都夹取 | 读 `_route_thickness_for` | 两条分支最后都 `max(min(...))` 到 `ROUTE_MIN_THICKNESS_M/ROUTE_MAX_THICKNESS_M` | yes |
| lane_width 三级回退 | 读 `_cache_route_points`/`_route_thickness` | 每段 `_route_lane_widths[i]` → 缺失用 `self._route_lane_width_avg` → 再缺用 `3.5`（`ROUTE_FALLBACK_LANE_WIDTH_M`）；`_route_points` 仍是纯 Location，未重构 | yes |
| "立即重画"真的接上了 | 读 `:3279/3289/3293/3299` + `:2657 request_route_redraw` | tick 内 `bForceRouteDraw = False`；若 `_route_redraw_pending` 则 `self.world.debug.clear_debug_shape()` → `bForceRouteDraw = True` 同一 tick 重画（`bForceRouteDraw` 保持局部变量，标志存在 session，HTTP 线程只置标志） | yes |
| 单元测试（全量，我自己跑） | `cd Platform/backend && python -m unittest discover -s tests` | `Ran 156 tests in 10.365s` / `OK`（授权告警 `[session loop-wiring] 运行 tick 连续 5 次超出预算，降频到 20.0 Hz`） | yes |
| 单元测试（本任务新增） | `python -m unittest tests.test_route_width_api -v` | `Ran 23 tests` / `OK` | yes |
| 回归（既有） | `python -m unittest tests.test_route_thickness -v` | `Ran 15 tests` / `OK` | yes |
| GET 无会话 | 干净后端 8799 `GET /route/width` | `{"mode":"pixels","follow_px":26.0,"overview_px":12.0,"lane_ratio":0.1,"lane_width_m":3.5,"derived":{"follow_m":0.35,"follow_px_on_screen":26.0,"follow_lane_pct":10.0,"overview_m":5.06,"overview_px_on_screen":12.0,"overview_lane_pct":144.4},"active_session":null}` | yes |
| POST 无会话 | 同上 `POST {"mode":"lane_ratio","lane_ratio":0.25}` | `200`，`follow_m 0.88 / follow_px_on_screen 65.0 / overview_m 0.88 / overview_px_on_screen 2.1 / pct 25.0 / active_session null`；GET 回读一致 | yes |
| 校验 400 + 中文 | 8765 与 8799 | `{"mode":"bogus"}` → `400 {"detail":"mode 只能是 pixels 或 lane_ratio（收到 bogus）"}`；`{"lane_ratio":3.01}`→400；`{"follow_px":true}`→400；坏 JSON→400；`follow_px` 1/200、`lane_ratio` 0.01/3.0 → 200（边界含）；`{}` → 200 不变 | yes |
| 工具不 import carla | `grep -n carla route_width_tuner.py` | 只有文件头注释两行提到 carla；import 仅 `argparse/sys/json/urllib.*` + `PySide6` | yes |
| 工具真的能用（我自建 harness 跑交付文件） | `QT_QPA_PLATFORM=offscreen python accept_ui_harness.py` | 见下方 raw JSON | yes |
| 单例/进程卫生 | `Get-Process`/`Get-NetTCPConnection` | 取证前 0 个 UnrealEditor；我起的 8799 已关闭；8765 仍 200 | yes |

UI harness raw result（摘要，全文见 `accept_ui_harness.json`）：

```json
{"title":"路线线宽调节","connected":true,"conn_label":"已连接","dot_style":"color: #7fd1c7;",
 "session_label":"20261202-233724-cdace2  error","lane_label":"3.50 m",
 "follow_value":"26.0 px","overview_value":"12.0 px","ratio_value":"50.0 %",
 "derived_follow":["0.35 m","占车道 10.0%","屏幕 26.0 px"],
 "derived_overview":["5.06 m","占车道 144.4%","屏幕 12.0 px"],
 "after_drag_follow_value":"16.0 px","after_drag_backend":16.0,"after_drag_derived_follow_m":"0.22 m",
 "ratio_mode_backend":"lane_ratio","pixel_sliders_enabled_in_ratio":[false,false],
 "ratio_slider_enabled_in_ratio":true,"ratio_value":"50.0 %","ratio_backend":0.5,
 "derived_after_ratio":["1.75 m","占车道 50.0%","屏幕 130.0 px"],
 "clipboard":"# 模式: lane_ratio（与相机距离无关）\nROUTE_LANE_RATIO = 0.50\nROUTE_LINE_PIXELS = 16.0\nROUTE_OVERVIEW_LINE_PIXELS = 12.0\n",
 "after_reset":{"mode":"pixels","follow_px":26.0,"overview_px":12.0,"lane_ratio":0.1},
 "after_reset_widgets":["26.0 px","12.0 px","10.0 %",true],
 "offline_connected":false,"offline_dot_style":"color: #c0504d;",
 "offline_widgets_enabled":[false,false,false],"offline_still_alive":true}
```

## L2 checks (visual)

| Screenshot path | What was inspected | Observed | Uncertainty |
|---|---|---|---|
| `acceptance/20261202T155900Z-route-width-tuner/accept_tuner_ui.png` | 交付版 `route_width_tuner.py`（mtime 23:46:44）实际渲染 | 深色、中文；标题「路线线宽调节」；后端 + 绿点「已连接」；会话 `20261202-233724-cdace2 error`；车道宽 `3.50 m`；模式「屏幕像素」选中；三滑块（比例为灰色禁用态）；折算两行 `0.35 m / 10.0% / 26.0 px`、`5.06 m / 144.4% / 12.0 px`；按钮「恢复默认」「复制常量」 | 字体经 `QT_QPA_FONTDIR=C:\Windows\Fonts` 注入，字形正确 |
| `accept_tuner_ui_ratio.png` | 切到 lane_ratio 后的同一窗口 | 比例滑块变亮可拖，两个像素滑块变灰、数值保留；折算行与后端 0.50 一致（1.75 m / 50% / 130 px） | 无 |
| `accept_tuner_ui_offline.png` | 指向不存在的 8799 | 红点 + 「未连接：…WinError 10061…」，所有控件灰，窗口存活 | 无 |
| `01_pixels_26_12.png` … `05_lane_ratio_050.png`（1280×720，同机位同相机） | 路线带宽度随档位变化 | 01 可见约 65–75 px 宽青带；03 明显粗得多（约 160–200 px）；04 是细线（约 4–5 px）；05 约为 04 的 4–5 倍；02 介于 01 与 04 之间 | 03 有一处平直截断边，见"问题/观察" |
| `measurements.md` + 我复算的 `accept_measure_own.json` | 独立像素统计（阈值 r≤110 & g≥150 & b≥150 & b≥g） | cyan_total 54948 / 23729 / 124374 / 4765 / 24289；固定行 y450/520/590/660/715 最长 run：(138,30,263)(152,34,295)(170,39,262)(199,47,411)(235,56,357)；(04/05) (6,31)(6,35)(8,39)(10,47)(11,57)。两组内全部单调不减 | 行弦长≠垂直宽度（路线弯曲/交叉），只做同指标跨档比较 |

## Problems found (adversarial)

未发现阻断问题。复核式对抗检查逐条结果：

1. **常量是否被改**：无。26.0/12.0/1604.6/0.05/60.0 字面值原样；`tests/test_route_thickness.py` 未改且 15 tests OK。
2. **`bForceRouteDraw` 是 tick 局部变量**，HTTP 线程改不到 —— 实现用 `session_runner.py:1237` 的注释说清了原因，改为 session 上的 `_route_redraw_pending`，`:3289` 真的调用 `world.debug.clear_debug_shape()` 再置 `bForceRouteDraw = True` 同 tick 重画。**不是**只等下一拍。
3. **旧宽度残留**：若不清屏，3 s 生命期内的旧粗线会叠加。02 档总青面积 23729 只有 01 档 54948 的 43%，04 档 4765 远低于 60/30 档的 124374 —— 抓图时画面上不存在旧宽度的线，与"清屏 + 同 tick 重画"一致。
4. **lane_ratio 与距离无关**：`_route_thickness_for` 该分支不读 `distance_m`；实测 lane_ratio 0.25 时 derived `follow_m == overview_m == 0.88`，而 pixels 模式下两者是 0.35 vs 5.06 —— 行为不同，符合定义。
5. **无会话 POST**：干净实例 8799 上 200 + `active_session: null`，且状态持久（GET 回读）；参数落库后即使没有会话也保存。
6. **工具 import carla**：没有；offline 路径、剪贴板、复位均实际跑通。
7. **越界改动**：仅 4 个应改路径（另 1 个 docs 改动早于开工、内容无关）。
8. **路由顺序**：`main.py` 只有 `:239 GET /route/width`、`:245 POST /route/width` 两条 `/route*` 路由，无参数路径可遮蔽。

观察（不构成 FAIL）：

- **"立即重画"的实际延迟取决于会话 tick 频率。** 标志在下一个 tick 被消费；preview-degraded 会话实测只有 0.5 Hz（`GET /sessions/current` 报 `tick_hz 0.498`），此时最坏 ~2 s 才被消费；正常会话 20–50 Hz 时是 1 帧内。抓图证据显示 1.5 s 内画面已变。
- **`measurements.md` 里 03 档"实测垂直宽度 93.94 px"与理论 162.8 px 差 58%**，实现者自己标注了"粗带/重叠时 2A/P 法失效"。该档的**方向性结论（最粗）仍成立**：青色总量 124374 是五档最大，固定行 run 263/295/411 也是最大。同理我自己写的"弦长×sinθ"估计器也失败（137/31/269/6/32 vs 理论 65/21.7/163/4.5/22.5），已弃用，仅记录方法失败。
- **`GET derived` 的 overview 值用 676.0 m 而非实际 preview 机位 676.18 m**，`5.0555 → 5.06`（任务书表格写的 5.05 是截断值）；`144.4` vs 任务书写的 `144`。差异 <0.4%，不影响任何判据。
- 工具文件 mtime 23:46:44 晚于实现者自己的 UI 截图 23:44:31 → 我不用那张截图作证据，改用我自己 23:56 跑当前文件得到的 3 张截图与 JSON。
- `offline_conn_label` 把 urllib 原始异常整行塞进顶栏（`未连接：<urlopen error [WinError 10061] 由于目标计算机积极拒绝，无法连接。>`），功能正确但文案偏技术化；属观感，不判缺陷。

## L3 — human decision needed

- **唯一需要人看的问题**：这个深色调参面板的视觉观感是否就是你要的（尺寸 520×430、字号偏小、比例滑块在 pixels 模式下整条灰到底）。
  截图：`accept_tuner_ui.png`（pixels 模式）、`accept_tuner_ui_ratio.png`（lane_ratio 模式）。
  不影响 PASS；功能判据已全部客观通过。

## Checks I could not perform

- **模拟器在线的重新实拍** — CARLA 未运行；`GET /sessions/current` 的会话处于 `state:"error"`（`tick 失败：time-out of 30000ms while waiting for the simulator`）。我**没有**重起编辑器/模拟器重拍：现有 5 张 PNG 的 mtime（23:37:48–23:38:03）晚于后端源码最后修改（main.py 23:16:52、session_runner.py 23:16:05、测试 23:18:24），即它们确实是最终代码产出的画面；且我用独立脚本复算的青色像素数在两组内严格单调，与公式预测值一致。**若要"亲手重拍"，需要起 UnrealEditor（约 50 s）+ 加载 Town10HD（约 40 s）+ 一个 preview 会话**，属本机允许但耗时的动作，我没做，故把这条列为"未做的检查"，而非"通过"。
- **POST→画面变化的端到端时延测量** — 无模拟器时无法测；只有代码路径（同 tick 消费标志 + 清屏）与抓图（1.5 s 内已变）两段间接证据。
- **跨会话车道宽平均值的实机验证** — 当前会话处于 error，`lane_width_m` 恒为 3.5；逐段 `lane_width` 取值路径由单元测试与代码读取确认，未在活车上观察到非 3.5 的值。

## Evidence files

全部在 `Source/TestPlatform/acceptance/20261202T155900Z-route-width-tuner/`（`accept_*` 为我生成；`01..05*.png`、`measurements.*`、`api_samples.json`、`capture.log`、`capture_measure.py`、`run.log` 为产品自带的实拍/日志证据，原样复制）：
`accept_unittest.log`、`accept_nosession.log`、`accept_backend8799.log`、`accept_measure_own.py/.json/.log`、`accept_width_own.py/.json/.log`、`accept_ui_harness.py/.json/.log`、`accept_tuner_ui.png`、`accept_tuner_ui_ratio.png`、`accept_tuner_ui_offline.png`。
