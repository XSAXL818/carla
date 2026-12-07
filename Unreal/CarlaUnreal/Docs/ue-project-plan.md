# CarlaUnreal 项目计划

- 档位：**标准**（多任务、跨会话；逐任务证据落盘，独立验收裁决）
- interaction mode: execute
- 建立：2026-12-03 by ue-plan（本文件整体重写：上一个目标「彩蛋立方体」已 dropped，编号 T-001~T-006 不复用）
- 最近对账：2026-12-07 by carla-plan（补 12-06~12-07 全息座舱工作线；按验收报告回写 T-008 / T-009 / T-011 / T-012 / T-013 / T-015；**T-014 不标 done**（见任务清单里的差在哪）；登记端口待验证项并开 T-016；B12 / B5 排为 T-017 / T-018）
- 项目根：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal`
- git 仓库根：`C:\GameProject\CarlaUE5\carla`，分支 `dev`
- 引擎：UE 5.8 CARLA fork（`G:\Epic\EpicApps\UE_5.8_Carla`）
- 基线：HEAD = `6b05e7678`（2026-12-07 10:20，"全息座舱新界面，并修复闸门竞态与窗口尺寸钉死"），与 `origin/dev` 一致

## 目标

### M2 目标（已收口，2026-12-05）

把 SaaS 项目（`G:\Epic\UEProject\SaaS`）已经做成型的**赛车路径线条**接进本平台，作为**第三档渲染器**与既有的 `debug` 线、几何带**并存**。

效果定义（照 `G:\Epic\UEProject\SaaS\Saved\AgentEvidence\impl-pathline\NOTES.md`）：沿路线铺一条发光箭头带，箭头朝行驶方向滚动；车跑过的部分消失（吃豆人），车头有一小块高光。

收口依据：`acceptance/20261204T1945Z-racing-line-r5.md`（verdict: PASS，12 条用户级判据全过）+ 入库完成（见 T-012）。

### M3 目标（当前阶段，2026-12-06 起）

把配置界面换成**全息座舱**（`WBP_CarlaHoloCockpit` / `L_HoloConfigUi` / C++ 基座 `TestPlatformHoloHost`），老的原生面板（`STestPlatformUI` / `L_TestPlatformEntry`）按用户划走，不在新一批的判定范围内。

用户原话（口径，逐字引用自验收报告）：

- 「你看这个终端跑的信息，不要有这个」—— `acceptance/20261206T160000Z-preview-no-starve.md`
- 「现在的设计理念是每个功能被叫做卡片，同时为卡片分配编号，很显然这个地图把原先的编号和题目都删除，另外把其他编号下对应的英文解释删除」—— `acceptance/2026-12-07T0830Z-holo-cockpit-english-subtitles.md`
- 「1920 下底部弧线蹭图例：我觉得俯瞰**向下一点**吧，感觉有点**离地面太远了**」／「L_PathLineTest 里那条旧灰带（老 SplineMeshActor 画的）：**删掉**吧」—— `acceptance/20261205T044500Z-overview-pitch.md`（T-015）

界面架构方向（`Docs/UI-MIGRATION-BRIEF.md` §1，逐字）：

> 我想的是直接在ue编辑器上开发完就能看效果，没必要每次重新编译什么的
> 是否可以设计成C++为基座，UMG来设计，比方说界面要是改个宽度，那C++代码是不是就要重新编译？

## 用户决定（2026-12-03 19:22，原话口径）

1. **并存**，新功能优先不改老项目代码 → 新增 `renderer=racing`，不动 `debug` 与 `mesh` 两条既有路径的行为。
2. **宽度 3.5 m**（「可以实时在地图上量，一般是 3.5 米」）→ 竞赛线按**世界尺寸**定宽，默认 350 cm；`lane_ratio` 模式按下发实测车道宽换算（1.0 × 车道 ≈ 3.5 m）。
3. **不做「跑完一圈自动恢复整条线」** → 不实现 SaaS 的 `RestartDistance` 重置语义；进度只随当前会话走。
4. `Content/PathLine` 下已有的 4 个资产**当起点**，不推翻重做（先盘点再决定复用/补齐）。

## 前置事实（2026-12-03 19:2x 实测）

- 当前平台已有 `ARouteHintActor`（`Source/TestPlatform`）：折线 → ribbon 几何，箭头**烤进几何**，吃豆人由材质标量切；兜底材质是引擎 `VertexColorMaterial`（lit，阴影里发暗），`M_RouteHint.uasset` 当前处于未提交的删除状态。
- 后端 `session_runner.py` 的 `_ROUTE_WIDTH` 字段：`mode / follow_px / overview_px / lane_ratio / renderer / color`；`_ROUTE_RENDERERS = {mesh, debug}`；`main.py:193` 校验 renderer 取值；`GET/POST /route/width` 是唯一调参口。
- 面板顶栏有 renderer 切换 chip（`STestPlatformUI.cpp` 的 `RunRendererLabel`，两档：`渲染：几何` / `渲染：线条`）。
- `Content/PathLine/` 有 4 个未跟踪资产（`L_PathLineTest.umap`、`M_RacingLineFX`、`MI_PathLineRacing`、`MI_RacingLineFX`，12-03 13:47–14:52），来源是同日另一路自动化；`playbook` 已记录当时的材质 pin 名与「半透明线网格默认投阴影→黑条」两条坑。
- **无编辑器在跑**；端口 2000/2001/2002/6256/8000/8765 全空 → 无头路径（`UnrealEditor-Cmd -run=pythonscript`、`Build.bat`）当前可用。
- `CarlaUnreal/.gitignore` 第 18 行 `/Content/*` 会忽略 `Content/PathLine/`，新资产不纳入版本管理就会在换机/回滚时丢失。

## 里程碑

### M2 赛车线可验收 — 目标 2026-12-04

- 判据（全部要落盘证据，不接受自述）：
  1. `renderer=racing` 时，**俯瞰**与**追车**两个视角都能看到箭头带，宽度实测 ≈350 cm（±10%），箭头朝行驶方向滚动；
  2. 同一会话两个时刻对比：车身后已走段消失、前方仍在（吃豆人）；
  3. **回归**：把 renderer 切回 `mesh` / `debug` 时行为与改动前一致（两条老路径不退化）；
  4. 独立验收（新上下文验收员，只给需求原话 + 项目路径）判 PASS。
- 未达成：对应任务回退 `blocked` 并写缺口，不降级判据。
- **实际收口**：第 5 轮独立验收 `acceptance/20261204T1945Z-racing-line-r5.md` verdict: PASS；入库见 T-012。

### M3 全息座舱界面（12-06 ~ 12-07）— 已交付

交付物：`WBP_CarlaHoloCockpit`、`L_HoloConfigUi`、C++ 基座 `TestPlatformHoloHost`（+ `TestPlatformWidgetBuilder` / `TestPlatformUiStyle` / `ConfigPageWidget` / `TestPlatformHoloGeometry.h`）、`Source/TestPlatform/Platform/tools/holo/**`、`run-holo-cockpit.ps1`，以及闸门竞态修复与窗口尺寸钉死（commit `6b05e7678`）。

验收轮次与 verdict（全部出自 `acceptance/`）：

| 轮次 | 报告 | verdict | 覆盖内容 |
|---|---|---|---|
| 1 | `20261206T164500Z-holo-cockpit.md` | PASS | 资产/几何一致性、6 级字号、视口手势、无伪造；B（配色绑定）与 E（假数据）部分符合，§F 列风险清单 |
| 2 | `2026-12-06T1800Z-holo-cockpit-r2.md` | PASS | 第二轮复核，范围与取证配方定稿 |
| 3 | `2026-12-06T2235Z-holo-cockpit-left.md` | **FAIL** | 左栏改版：F-1 引擎 GC 致启动约 60 s 必崩；F-2 列表结构可滚但功能永远滚不动 |
| 4 | `2026-12-06T2330Z-holo-cockpit-left-fix.md` | PASS | F-1 / F-2 修复复验：实机连跑 9 分 06 s，`Critical error` 0；滚轮实测内容位移 66 屏幕像素 |
| 5 | `2026-12-07T0315Z-holo-cockpit-left-interaction.md` | PASS | 点选地图卡 → ACTIVE 徽标迁移（补验） |
| 6 | `2026-12-07T0830Z-holo-cockpit-english-subtitles.md` | PASS | 删除编号下的英文副标题（03/04/05/06），保留编号与中文标题 |
| 7 | `2026-12-07T0145Z-holo-cockpit-gate-race-and-window-lock.md` | PASS | 闸门竞态（error 归属改「本次请求自己创建的会话 id」）+ 窗口钉死 1600×900（摘 `WS_THICKFRAME` / `WS_MAXIMIZEBOX`） |
| — | `20261206T160000Z-preview-no-starve.md` | PASS | 预览不再被降到 0.5 Hz（编辑器不再被饿死）+ 终端噪音消除（纯后端，commit `6d656e8f8`） |

遗留（首轮 §F / §B / §E，已如实留在报告里，不在本计划内消化）：配色按角色而非按级绑定、6 级字号常量只存在于未入库的 `Saved/holo/gen_textures_v2.py`、顶栏仍有静态服务器地址与同步断言、左栏右栏仍有装饰性假数据。

**范围声明**：老的原生面板（`STestPlatformUI` / `L_TestPlatformEntry`）按用户划走，不在 M3 判定范围内（`acceptance/20261206T164500Z-holo-cockpit.md` 范围声明）。

## 任务清单

- [x] T-007 起点盘点 + 材质基线探针（只读） | status: done（12-03 19:54；材质可用零贴图依赖，带子不可见=CarProgress 0.35 遮 41% + 占位方块遮挡） | owner: ue-dev | acceptance: 4 个既有资产的能力与缺口写进任务书；`M_RacingLineFX` 的参数清单与编译状态有日志证据；判定「复用 or 重做」 | sheet: tasks/T-007.md
- [x] T-008 赛车线 Assets（箭头贴图 + 材质 + MI） | status: done（2026-12-07 对账，依据 `acceptance/20261204T1945Z-racing-line-r5.md` verdict: PASS；**残留**：本任务书「贴图 R/G 通道正确、sRGB 关」未在独立验收报告里单列取证，r5 未逐项列 sRGB，由 r5 整体 PASS + T-008 自身日志（`Default Material will be used`=0、recompile 无错）兜底） | owner: ue-dev | acceptance: 贴图 R/G 通道正确、sRGB 关；材质编译无 `Default Material will be used`；参数可在 MID 上写并回读 | sheet: tasks/T-008.md
- [x] T-009 赛车线渲染器（Actor + UV 约定 + 后端 + 面板） | status: done（2026-12-07 对账：12-04 记的「编辑器视口预览未交付」缺口，由 r5 判据 7「真编辑器视口预览 L_PathLineTest / L_Town10HD_Tune」PASS 补上；三档并存、Chaikin 光滑、17 个 EditAnywhere 参数不变） | owner: ue-dev | acceptance: `renderer=racing` 可选可生效；UV.x=弧长(米)；宽度 350 cm；`Build.bat` 成功；后端 169 tests OK；老路径不退化 | sheet: tasks/T-009.md
- [x] T-010 运行态验证与证据 | status: done（`acceptance/evidence-racing-line/` 10 图 + 9 脚本 + README；宽度 3.18–3.5 m；`mesh` 回归经复核**无回归**——上轮 cyan 0.000% 是检测器误判） | owner: ue-dev | acceptance: 两视角 + 像素判定 + 吃豆人两时刻 + 老渲染器回归落盘 | sheet: tasks/T-010.md
- [x] T-011 独立验收 | status: done（2026-12-07 对账：`acceptance/20261204T1945Z-racing-line-r5.md` 首行 `verdict: PASS`，12 条逐条带自跑证据；前四轮 r1 `20261203T221059Z` / r2 `20261203T2328Z` / r4 `20261204T185153Z` 均 FAIL，r5 才收口） | owner: ue-acceptance | acceptance: `acceptance/<ts>-racing-line.md` 首行 `verdict:`，逐条带自跑证据 | sheet: tasks/T-011.md
- [x] T-012 入库（gitignore / CHANGELOG / 文档 / 提交） | status: done（2026-12-07 对账：`Content/PathLine/` 已跟踪 27 个文件（`git ls-files`）；`.gitignore:29-30` 放行；`CHANGELOG.md:81` 有赛车线条目；HEAD == `origin/dev`（`6b05e7678`）；任务书里「5 个删除待用户决定」已由 `Docs/ue-decisions.md` 2026-12-03「恢复被删的 5 个 TestPlatform 资产」决策关闭，4 个路径 + `OpenDrive/L_TestPlatformEntry.xodr` 现均在跟踪中） | owner: ue-dev | acceptance: `.gitignore` 放行 `Content/PathLine/`；CHANGELOG 有一条；工作树干净且已推送 | sheet: tasks/T-012.md
- [ ] T-013 UI 架构：C++ 基座 + UMG 配置页（渐进迁移） | status: failed（`acceptance/20261205T144500Z-ui-migration.md` verdict: **FAIL**，A1 不成立——Live Coding 实测 57.904 s > 25 s 上限；A2 由不成立改判成立，B1/B2/B3/R1/R2 维持成立）→ 该方向被 12-06 起的全息座舱线取代（见 M3），**不标 done** | owner: ue-dev | acceptance: ①一块界面迁到 UMG 后与 Slate 版逐像素对比差异 < 1 px；②改宽度/间距只需在设计器里改，零编译；③Live Coding 迭代路径有实测记录 | sheet: tasks/T-013.md
- [ ] T-014 启动器：窗口尺寸/位置按目标显示器夹紧 | status: **部分覆盖 / 仍待独立验收**（2026-12-07 对账：任务书里的四组合自测证据在 `C:\Temp\t014\`（本机临时目录，未入库）；**12-07 那份 PASS 报告不覆盖本任务**——它判的是「比例锁 vs 钉死二选一 + OS 级钉死 1600×900 + 客户区固定 1600×900」，与本任务的「按目标屏 work area 夹紧、不跨屏」是不同交付物；`acceptance/2026-12-06T1800Z-holo-cockpit-r2.md` 只顺带记录了主屏 1600×900 的 `WINDOWCHECK inside=True`（座舱启动器自检），**四组合（主屏/副屏 × 1920/1280）无一经独立验收**） | owner: ue-dev | acceptance: 主屏/副屏 × 1920/1280 四种组合，`GetWindowRect` 四边都不越出目标屏 work area，不再跨屏 | sheet: tasks/T-014.md
- [x] T-015 俯瞰相机压低 + 删 L_PathLineTest 旧灰带 | status: done（2026-12-07 对账，依据 `acceptance/20261205T044500Z-overview-pitch.md` verdict: PASS：更贴地 PASS、四边不裁 PASS、旧灰带已删 PASS；第 4 条 `debug` 渲染器子项因验收 agent 中断标 unverified，报告已注明并由 r5 覆盖） | owner: ue-dev | acceptance: 俯瞰改斜视后路线四边仍在面板自由区内、观感更贴地；`L_PathLineTest` 只剩 `RacingLine_Test` | sheet: tasks/T-015.md
- [ ] T-016 端口待验证两项（先起编辑器再起后端 / 反序时 MCP 静默失效） | status: todo（只写验证配方、判定标准、证据落盘位置，**不预设结论**） | owner: ue-dev（取证）/ ue-acceptance（独立裁决） | acceptance: 见任务书 | sheet: tasks/T-016.md
- [ ] T-017 B12：探测 client 复用（B12a）+ `/sessions/current` 轮询最小间隔（B12b） | status: todo（BUGS-PENDING 已定位，**待用户下令开工**；不与 T-016 撞号） | owner: ue-dev | acceptance: 见任务书 | sheet: tasks/T-017.md
- [ ] T-018 B5：编辑器同一进程内第二次 `load_world` 挂死的复现探针 | status: todo（先复现与根因定位，**不改行为**；不与 T-016/T-017 撞号） | owner: ue-dev | acceptance: 见任务书 | sheet: tasks/T-018.md
- [x] 全息座舱界面线（12-06 ~ 12-07，M3 工作线） | status: done（7 轮独立验收：6 PASS + 1 FAIL 返修复验；交付 commit `6b05e7678`，含闸门竞态与窗口尺寸钉死） | owner: ue-dev / ue-acceptance | acceptance: `acceptance/2026-12-07T0145Z-holo-cockpit-gate-race-and-window-lock.md` 等 7 份报告的逐条判定 | sheet: 无（交付期未建任务书，按验收报告链裁决；底账见 M3 里程碑表）

## 端口待验证项（登记，2026-12-07）

来源：端口裁决（用户 2026-12-07 拍板，Chief 同步）——CARLA 组 UE 编辑器 MCP = `http://127.0.0.1:6256/mcp`；8000 归 CARLA TrafficManager（后端 `CARLA_TM_PORT` 默认值，被占则 preflight 改绑 8001），也是 SaaS 官方 UE 组 MCP 的位置，不往 8000 挪。生效配置是项目已入库的 `Config/DefaultEditorPerProjectUserSettings.ini` 的 `ServerPortNumber=6256`（11:04 实测生效）。文档口径与现实一致、不需改动：`Docs/ref_ports.md` 与 `Docs/agent_skills.md`（**在仓库根 `C:\GameProject\CarlaUE5\carla\Docs\`，不在 `Unreal\CarlaUnreal\Docs\` 下**）、群公告「CARLA 组 6256 / 官方 UE 组 8000」。交接文档：`Unreal/CarlaUnreal/Docs/HANDOFF-2026-12-07-minimax-bot.md`。

两项**读代码推断、尚未端到端实测**的项（承载于 T-016）：

| 编号 | 待验证项 | 当前依据 | 风险前提 |
|---|---|---|---|
| a | 「先起编辑器、再起后端」的顺序规则 | `ensure_tm_port()` 直接调用已验证（8000 被占 → rebind 8001，report 记 `port_rebound`）；**完整 spawn 链路未重跑** | 端口已裁决 6256 后前提不成立；但 per-user ini 今天上午曾把端口顶到 8000（10:29 / 10:41 日志），有复发可能 |
| b | 「反序时编辑器 MCP 静默失效」 | 机制来自 `HttpServerModule.cpp:118/162`（端口被占则路由注册成功但没有监听器）；**未实跑复现** | 同上 |

**判读要点**：插件那行 `Starting MCP server on port N` 在监听失败时照打不误，只看它会被骗。真正的信号是 `LogHttpServerModule: Warning: [GetHttpRouter] failed to start listening on port ...!`（`HttpServerModule.cpp:162`）。

动 6256/8000 前的归属规程：先 `Get-NetTCPConnection -LocalPort 8000` 拿 `OwningProcess`，再 `Get-CimInstance Win32_Process` 看该 pid 命令行里的 `.uproject`，确认属于哪个工程再操作；同时只能开一个编辑器。

## 范围外 / 历史

- 彩蛋立方体（T-001~T-006）：已 `dropped`，不复活；其资产由用户删除。
- 打包 / cook 线：2026-11-26 已被用户砍掉，本计划不涉及（BUGS-PENDING 的 B10「发行版找不到后端」因此仍挂着 🔴，但不排进本计划）。
- SaaS 侧的 `APathLineDemoCar`（演示车、追尾相机、循环重置）：不移植，本平台的车是 CARLA ego。
- 路径提示的材质图 `M_RouteHint`（旧的顶点色路径）：不在本里程碑内；它现在是未提交删除状态，处理见 T-012 的说明。
- 老的原生面板（`STestPlatformUI` / `L_TestPlatformEntry` / `L_TestPlatformEntry` 地图）：按用户划走，M3 不判定。

## 更新记录

- 2026-12-03：重写本计划，目标改为「赛车路径线条（第三渲染器，并存）」。用户已拍板四条（并存 / 3.5 m / 不做循环恢复 / 既有 4 资产当起点）。上一个目标全部标 dropped。
- 2026-12-04：T-009 三条验收阻断已返修，等第二轮独立验收。
- 2026-12-05：M2 收口——r5 独立验收 PASS；俯瞰 -75° 与删旧灰带独立验收 PASS（T-015）。
- 2026-12-07：补 M3 全息座舱界面线（7 轮验收链：6 PASS + 1 FAIL 返修复验，交付 `6b05e7678`）；按验收报告回写 T-008 / T-009 / T-011 / T-012 / T-013 / T-015 的状态；**T-014 标部分覆盖/仍待独立验收**（12-07 那份 PASS 报告是尺寸钉死，不是跨屏夹紧）；新增「端口待验证项」登记并开 T-016；B12 / B5 排为 T-017 / T-018。
