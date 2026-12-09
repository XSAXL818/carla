verdict: PASS

# T-019 启动窗口首帧闪现 / 过渡态跨屏验收报告

- 日期（UTC）：2026-12-09T08:00:00Z
- 任务书：`tasks/T-019.md`
- 目标脚本：
  - `Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1`（实机四组合 50 ms 采样验证）
  - `Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1`（同步套用同款带边框补偿 `-WinX/-WinY` 定位与初始位置优先校验，已通过 `pwsh` 解析与 `-ResolveOnly` 检查）
- 原始采样与脚本目录：`Unreal/CarlaUnreal/Saved/t019-flash/`（gitignored）
- 采样脚本：`Unreal/CarlaUnreal/Saved/t019-flash/probe_t019.ps1`

## 根因定位与修复位置

1. **UE 5.8 引擎源码机制（只读核查，未改引擎与 C++）**：
   - `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Source\Runtime\Engine\Private\GameEngine.cpp:563-672`：`UGameEngine::CreateGameWindow()` 仅在命令行**同时传入** `-WinX=` 与 `-WinY=` 时将 `AutoCenterType` 设为 `EAutoCenter::None`（第 567 行），从而跳过第 637 行读取 `Saved/Config/WindowsEditor/GameUserSettings.ini` 中 `DisplayIndex` 在上一会话显示器居中创窗的逻辑。
   - `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Source\Runtime\ApplicationCore\Private\Windows\WindowsWindow.cpp:164-203`：`FWindowsWindow::Initialize()` 将 `(WinX, WinY)` 视为**客户区左上角**，调用 `::AdjustWindowRectEx(&BorderRect, WindowStyle, false, WindowExStyle)`（本机 96 DPI 标准 `WS_OVERLAPPEDWINDOW | WS_EX_APPWINDOW` 实测 `BorderRect = {Left=-8, Top=-31, Right=8, Bottom=8}`），再计算 `WindowX += BorderRect.left`、`WindowY += BorderRect.top` 传给 `CreateWindowEx`。若直接传工作区 `(Left, Top)`，外框会落在 `(Left - 8, Top - 31)`，导致越界或跨屏；传入带边框补偿的客户区坐标后，首帧外框即精确对齐工作区原点。
   - `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Source\Runtime\SlateCore\Private\Widgets\SWindow.cpp:321-386` 与 `GameEngine.cpp:677`：`.AdjustInitialSizeAndPositionForDPIScale(false)`，且主/副屏目标位置 `(8, 31)` 与 `(-2552, 31)` 均在 `VirtualDisplayRect` 内，`SaneWindowPlacement` 保留 `EAutoCenter::None`。
2. **启动器修改**：
   - `Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1`：
     - 将 `DshWindowPlacement` 前移至分辨率夹紧与 `-ResolveOnly` 之前，新增 `AdjustWindowRectEx` / `TryGetStandardBorder`；
     - 在选定 `$targetScreen` 后计算补偿坐标 `$winX = $windowArea.Left - $borderLeft`（主屏 `8`、副屏 `-2552`）、`$winY = $windowArea.Top - $borderTop`（`31`），并在 `-game` 启动参数中同时传入 `"-WinX=$winX"` 与 `"-WinY=$winY"`；
     - 后置兜底循环先检未最大化且 `GetWindowRect` 已在目标 `work area` 内则跳过冗余 `SetWindowPos`（打印 `window placement attempt 1 (initial): ... inside <screen>? True`），并保留 900 ms 复检与三次越界重试。
   - `Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1`：同步加入 `HoloPlacement::TryGetStandardBorder`、`-WinX=$winX` / `-WinY=$winY` 传递及「已落位则跳过冗余 `SetWindowPos`」校验。

## 四组合高频率采样实测结果（间隔 `50 ms`，交替屏幕顺序）

为确保每次启动前 `GameUserSettings.ini` 中残存的窗口状态指向**另一块屏**，四组合按 `secondary -> primary -> secondary -> primary` 交替顺序串行执行，每轮均由 `probe_t019.ps1` 在拉起 `run-editor-lowquality.ps1` 进程**之前**开始记录 UTC 起始时间并按 `50 ms` 间隔持续监视主窗口（`≥ 640×360` 可见带标题顶层窗口）至出现后 `≥ 20 s` 且完成 `WINDOWCHECK` 与 UI 就绪；每轮前后均执行 `-Cleanup` 确认进程与端口全清。

| 组合 | 显示器 (`work area`) | 请求 / 实发 | `WinX, WinY` | 起始 UTC / 首窗时刻 | 采样总数 | 唯一矩形数 / 实测矩形 | 跨屏采样 (`straddles`) | 越界采样 (`outOfWorkArea`) | 启动器自检（`attempt 1` / `WINDOWCHECK`） |
|---|---|---|---|---|---|---|---|---|---|
| 1. `combo1-secondary-1920x1080` | `DISPLAY1` (`L-2560..R-853 T0..B1019`, `1707x1019`) | `1920x1080` → `1691x980` | `-2552, 31` | `07:54:46.675Z` / `+20818 ms` | 565 (`20818..55869 ms`) | 1 组：`L=-2560 T=0 R=-853 B=1019 (1707x1019)` | **0** | **0** | `attempt 1 (initial): ... inside DISPLAY1? True` / `WINDOWCHECK ... inside=True` |
| 2. `combo2-primary-1920x1080` | `DISPLAY2` (`L0..R1920 T0..B1032`, `1920x1032`) | `1920x1080` → `1904x993` | `8, 31` | `07:56:22.295Z` / `+16678 ms` | 504 (`16678..48007 ms`) | 1 组：`L=0 T=0 R=1920 B=1032 (1920x1032)` | **0** | **0** | `attempt 1 (initial): ... inside DISPLAY2? True` / `WINDOWCHECK ... inside=True` |
| 3. `combo3-secondary-1280x720` | `DISPLAY1` (`L-2560..R-853 T0..B1019`, `1707x1019`) | `1280x720`（未夹紧） | `-2552, 31` | `07:57:20.842Z` / `+16370 ms` | 503 (`16370..47597 ms`) | 1 组：`L=-2560 T=0 R=-1264 B=759 (1296x759)` | **0** | **0** | `attempt 1 (initial): ... inside DISPLAY1? True` / `WINDOWCHECK ... inside=True` |
| 4. `combo4-primary-1280x720` | `DISPLAY2` (`L0..R1920 T0..B1032`, `1920x1032`) | `1280x720`（未夹紧） | `8, 31` | `07:58:19.098Z` / `+16242 ms` | 500 (`16242..47334 ms`) | 1 组：`L=0 T=0 R=1296 B=759 (1296x759)` | **0** | **0** | `attempt 1 (initial): ... inside DISPLAY2? True` / `WINDOWCHECK ... inside=True` |

合计：**2,072 次连续 50 ms 采样**，4 组均从 `SAMPLE 0`（窗口首次出现当帧）起到整个启动与 UI 就绪阶段保持单一矩形不变，未触发任何过渡态跨屏、未触发工作区越界，也未触发后置 `SetWindowPos` 补救。

## 验收判据逐条结论

| 判据 | 结果 | 实测证据 |
|---|---|---|
| 1. 跨屏采样点归零（全序列为 0） | PASS | 四组 `STRADDLES_COUNT` 均为 `0`（合计 2,072 次采样，0 次相交两屏） |
| 2. 越界采样点归零（无 `insideTarget=False`） | PASS | 四组 `OUT_OF_WORK_AREA_COUNT` 均为 `0`，所有 `SAMPLE 0..N` 均为 `insideTarget=True` |
| 3. 采样密度 ≥ 100 ms 且从进程启动前监视 | PASS | `INTERVAL_MS: 50`，先于 `pwsh .../run-editor-lowquality.ps1` 启动记录 `PROBE_START_UTC` 与高精度计时 |
| 4. 四组合全覆盖 | PASS | `Saved/t019-flash/combo1..combo4.{txt,json,launcher.log}` 覆盖 `secondary/primary × 1920x1080/1280x720` |
| 5. 修复位置有据 + 关键日志行 | PASS | 见「根因定位与修复位置」；各组 `.launcher.log` 均有 `launching CARLA ... winX=... winY=...` 与 `window placement attempt 1 (initial): ... inside ...? True` |
| 6. 回归不破（T-014 最终落位 + 脚本质量 + 闸门） | PASS | 四组 `WINDOWCHECK ... inside=True`；`run-editor-lowquality.ps1` 保持 UTF-8 BOM (`EF BB BF`) 且 PS 5.1/pwsh 解析均 0 错（`PS51_parse_run_editor=0`, `pwsh_parse_run_editor=0`, `pwsh_parse_run_holo=0`）；`test_delivery_gate.py` `18 passed in 11.42s` |
| 7. 首帧起点的可解释 | PASS | 非后置隐藏等待方案；通过成对传递带边框补偿的 `-WinX/-WinY` 让引擎在 `CreateWindowEx` 首帧即于目标屏工作区创窗，`SAMPLE 0` 起全程可见即合规 |
| 8. 不改判据迁就实现 | PASS | 全程按「每一个采样点」判定并实测通过，未回退至「最终落位」口径 |

## 收尾状态

- 仅修改 `Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1` 与 `run-holo-cockpit.ps1`（属于 `test_delivery_gate.py` `PRODUCT_EXEMPT_MARKERS` `/Platform/tools/` 范围），`Saved/t019-flash/` 未入库（`git status --short` 不含 `Saved/`）。
- 最终 `run-editor-lowquality.ps1 -Cleanup`：`remaining_ue=0 remaining_run_py=0`，`PORTCHECK port=6256 state=FREE`、`port=8765 state=FREE`、`port=2000 state=FREE`。
