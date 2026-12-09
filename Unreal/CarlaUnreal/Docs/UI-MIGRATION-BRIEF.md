# 配置界面迁移需求（C++ 基座 + UMG）

> 这份文档自包含：接手的 agent 不需要读本会话历史，只需按这里的信息核对代码、实现、验收。
> 项目：`G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal`（引擎 `G:\Epic\EpicApps\UE_5.8_Carla`，UE 5.8 CARLA fork）
> 日期：2026-12-05

---

## 1. 用户是谁、真正要什么

原话（逐字）：

> 我想的是直接在ue编辑器上开发完就能看效果，没必要每次重新编译什么的
> 是否可以设计成C++为基座，UMG来设计，比方说界面要是改个宽度，那C++代码是不是就要重新编译？
> 我觉得可以设计成一个 actor，我直接在关卡中修改值找到一个最合适的再告诉你（此条已完成，不在本需求内）
> 按你想的推进吧

翻译：

1. **改界面尺寸/间距/颜色时，不要全量重编译、不要重启编辑器**。
2. 架构上取 **C++ 基座 + UMG 表现层**：业务逻辑、HTTP、状态机留 C++；版式、卡片、控件交给 UMG，可以在设计器里拖。
3. 但**不接受大爆炸重写**：当前界面 4364 行可用，迁移期间不能让它长期不可用。

---

## 2. 当前界面是什么（已核实，别重复调查）

| 项 | 事实 |
|---|---|
| 实现 | **纯 Slate**，无 UMG、无蓝图、无 CEF/WebBrowser |
| 文件 | `Source/TestPlatform/Private/STestPlatformUI.cpp`（4364 行）、`Public/STestPlatformUI.h`（647 行） |
| 控件树 | 162 处 `SNew(...)` / `SAssignNew(...)` |
| 挂载点 | `TestPlatformModule.cpp:448` → `UGameViewportClient::AddViewportWidgetContent(UI, 10)`（**游戏视口**，不是编辑器 overlay）→ UMG 技术上可行，`-game` 与 PIE 都能显示 |
| 硬编码尺寸 | `FMargin(...)` 112 处、字号 `F(n)` 31 处、命名宽度常量仅 3 个 → 改一个间距就要改 C++ |
| Live Coding | **实际是开的**（日志 `LogLiveCoding: Starting LiveCoding`、`Live coding succeeded`）。注意 `CarlaUnrealEditor.Target.cs:26` 有一行 `bWithLiveCoding = false`，**那行不代表实际行为**，别拿它当判据 |

界面结构（从 `STestPlatformUI.cpp` 的函数名可知）：`MakeTopBar` / `MakeLeftColumn`（地图卡）/ `MakeCenterOverlays`（中部 3D + chips + 路线选择）/ `MakeRightColumn`（算法参数、运行设置）/ `MakeBottomBar` / `MakeRunBar` / `MakeBackendGate` / `MakeLoadingOverlay`。

---

## 3. 推荐的迁移顺序（这是建议，接手 agent 可以有更好的方案，但要说明理由）

### 阶段 A：零风险前置（先做，半天到一天）

1. **把尺寸/间距/字号/颜色搬进已有的 `UTestPlatformSettings`**（`Public/TestPlatformSettings.h`，已有 `UPROPERTY(config, EditAnywhere)` 与 `Panel` 分类）。
   - 默认值必须与当前逐像素一致；改 `Saved/Config/WindowsEditor/Game.ini` 即生效，**零编译**。
   - 不动布局结构。
2. **确立 Live Coding 迭代路径**：改一个 `.cpp` 里的 `FMargin` 数值 → `Ctrl+Alt+F11` → **≤25 s 内在运行的编辑器里看到变化，不重启**。截图或日志证明。

### 阶段 B：试迁**一块**（本需求的验收对象）

- 候选：**天气预设卡区**（`STestPlatformUI.cpp` 的 `MakeWeatherCustomCard` 附近，6 个预设 card + 自定义卡）——骨架静态、动态部分少，最适合验证「设计器里改、视口里看」是否真的比纯 Slate 快。
- 做法：
  1. 新增 `UConfigPageWidget : UUserWidget`（C++ 基类），暴露 `SetWeatherCatalog / SetSelection / OnWeatherChanged` 之类的接口；**业务逻辑全在 C++，蓝图只做版式与绑定**，不让蓝图持有状态。
  2. 新建 WBP 资产放 `Content/TestPlatform/UI/`（该目录已在 git 跟踪白名单里）。
  3. `TestPlatform.Build.cs` 加 `UMG` 依赖（Slate 已有）。
  4. 加控制台开关 `TestPlatform.UiImpl 0|1`：0 = 现 Slate，1 = 新 UMG 块；两套并存便于对比与回退。
  5. 只迁选定的那一块，其余区域保持 Slate。

### 阶段 C：用证据决定要不要继续（不要直接迁整页）

- 逐像素对比：同窗口尺寸、同数据、同状态下，Slate 版与 UMG 版各截一张整窗图，用脚本比较，**差异 < 1 px**。
- 改一个宽度：在 UMG 设计器里改 → 重开面板 → 截图证明生效，**没有编译 C++**。
- 如果试下来不划算（设计器里改并不比改数值快，或动态绑定太绕），**停在阶段 A**，不要为"架构正确"付整页重写的代价。
- 划算才按屏幕逐步迁：地图列 → 车型网格 → 算法参数区 → 底部运行条；`RunBar` 与后端闸门状态机重的最后迁或保留 Slate。

---

## 4. 硬约束（必须遵守）

1. **不能破坏已经验收通过的功能**：赛车线（三档渲染、`renderer=racing`、`racing_width_m`、面板宽度控件）、后端闸门、吃豆人、路径提示开关、相机 rig。改完必须回归这几条。
2. **编辑器是单例**：一次只起一个；编译前关掉所有 `UnrealEditor*`；编译用 `Build.bat CarlaUnrealEditor Win64 Development ... -WaitMutex`（编 Game target 不生效）。
3. **窗口别跨屏**：本机主屏 1920×1080（x=0..1920），副屏 1707×1067（x=-2560..-853）。一律用 `Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1`（已支持 `-Monitor primary`，默认），它会按 work area 夹紧并纠正窗口位置。
4. **绝不 `save_current_level` 到 `Content/Carla/**`**：`Town10HD_Opt.umap` 曾因 `save_map` 不切当前世界被误存，字节已不可逆（内容正常，已入 CHANGELOG）。
5. **提交信息用中文**（保留 `type(scope):` 的 ASCII 前缀）；**不提交验收证据**（截图/日志/采集脚本），只提交代码、文档、构建所需资产与 `acceptance/*.md` 报告。规则写在 `AGENTS.md` 与 `Unreal/CarlaUnreal/.gitignore`。
6. 后端解释器：`C:\SoftWare\MiniConda\envs\chat_carla\python.exe`；测试 `python -m unittest discover -s tests -q`（当前 256 条全绿）。
7. delivery gate：产品代码改动必须有**比它更新**且首行 `verdict: PASS`（或 `判定：PASS`）的 `acceptance/*.md` 报告，否则 `git commit` 会被拒。

---

## 5. 怎样算做完（验收标准）

| # | 判据 | 证据 |
|---|---|---|
| A1 | 改一个 `FMargin`/字号后，Live Coding ≤25 s 生效、编辑器不重启 | 日志 + 前后截图 |
| A2 | 一个面板尺寸/间距值从 C++ 字面量搬进 `UTestPlatformSettings`，改 ini 后重启即变、**零编译** | ini diff + 两张截图 |
| B1 | 选定那一块（天气卡）在 UMG 里显示，与 Slate 版**逐像素差异 < 1 px** | 对比脚本输出 + 两整窗图 |
| B2 | `TestPlatform.UiImpl 0|1` 两档都能工作，可回退 | 两档截图 |
| B3 | 改变 UMG 设计器中一个 Width 后，界面变化生效且未编译 C++ | 设计器截图 + 面板截图 |
| R1 | 回归：赛车线三档切换、吃豆人、路径提示开关、停止后路线仍在、面板宽度控件 | 独立验收报告 `verdict: PASS` |
| R2 | 后端 256 测试全绿；`Build.bat` `Result: Succeeded` + DLL mtime 是刚编的 | 日志 |

---

## 6. 现在工作树的状态（接手时先核一遍）

- 远端与本地 `dev` 同步于 `edfbad6d6`（赛车线全部已入库）。
- **未跟踪的临时脚本**（非产品代码，别提交）：`Source/TestPlatform/_r15_cal.py`、`Source/TestPlatform/Platform/backend/_r15_model.py`。
- **本地保留、不入库**：`Content/PathLine/Debug/`（19 个探针资产）、`L_PmcProbe.umap`、`MI_R6H_00..05`、`L_Town10HD_Tune.umap`（37 MB 整图副本）。
- 要重建 `L_Town10HD_Tune`：`load_map(Town10HD_Opt)` → `save_map(副本)` → **`load_map(副本)`（这步不能少）** → 放 `ARacingLineActor` → `save_current_level()`。

---

## 7. 一句话总结

**把「改宽度要重编译的纯 Slate 配置页」变成「C++ 管逻辑、UMG 管版式、尺寸走配置、Live Coding 做即时迭代」的架构，先用一块界面证明收益，再决定是否全迁。**
