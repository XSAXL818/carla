# CarlaUnreal 项目计划

- 档位：**标准**（多任务、跨会话；逐任务证据落盘，独立验收裁决）
- interaction mode: execute
- 建立：2026-12-03 by ue-plan（本文件整体重写：上一个目标「彩蛋立方体」已 dropped，编号 T-001~T-006 不复用）
- 项目根：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal`
- 引擎：UE 5.8 CARLA fork（`G:\Epic\EpicApps\UE_5.8_Carla`）

## 目标

把 SaaS 项目（`G:\Epic\UEProject\SaaS`）已经做成型的**赛车路径线条**接进本平台，作为**第三档渲染器**与既有的 `debug` 线、几何带**并存**。

效果定义（照 `G:\Epic\UEProject\SaaS\Saved\AgentEvidence\impl-pathline\NOTES.md`）：沿路线铺一条发光箭头带，箭头朝行驶方向滚动；车跑过的部分消失（吃豆人），车头有一小块高光。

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

## 任务清单

- [x] T-007 起点盘点 + 材质基线探针（只读） | status: done（12-03 19:54；材质可用零贴图依赖，带子不可见=CarProgress 0.35 遮 41% + 占位方块遮挡） | owner: ue-dev | acceptance: 4 个既有资产的能力与缺口写进任务书；`M_RacingLineFX` 的参数清单与编译状态有日志证据；判定「复用 or 重做」 | sheet: tasks/T-007.md
- [ ] T-008 赛车线 Assets（箭头贴图 + 材质 + MI） | status: todo | owner: ue-dev | acceptance: 贴图 R/G 通道正确、sRGB 关；材质编译无 `Default Material will be used`；参数可在 MID 上写并回读 | sheet: tasks/T-008.md
- [x] T-009 赛车线渲染器（Actor + UV 约定 + 后端 + 面板） | status: done-with-gap（12-04 05:2x：运行态交付完成、三档并存、Chaikin 光滑修好急弯、17 个 EditAnywhere 参数；**编辑器视口预览未交付**，四轮未定位，见 T-009 第 8~11 轮） | owner: ue-dev | acceptance: `renderer=racing` 可选可生效；UV.x=弧长(米)；宽度 350 cm；`Build.bat` 成功；后端 169 tests OK；老路径不退化 | sheet: tasks/T-009.md
- [x] T-010 运行态验证与证据 | status: done（`acceptance/evidence-racing-line/` 10 图 + 9 脚本 + README；宽度 3.18–3.5 m；`mesh` 回归经复核**无回归**——上轮 cyan 0.000% 是检测器误判） | owner: ue-dev | acceptance: 两视角 + 像素判定 + 吃豆人两时刻 + 老渲染器回归落盘 | sheet: tasks/T-010.md
- [ ] T-011 独立验收 | status: doing（12-04 05:30 派出 `accept-racing-line`） | owner: ue-acceptance | acceptance: `acceptance/<ts>-racing-line.md` 首行 `verdict:`，逐条带自跑证据 | sheet: tasks/T-011.md
- [ ] T-012 入库（gitignore / CHANGELOG / 文档 / 提交） | status: doing（准备中） | owner: ue-dev | acceptance: `.gitignore` 放行 `Content/PathLine/`；CHANGELOG 有一条；工作树干净且已推送 | sheet: tasks/T-012.md
- [ ] T-013 UI 架构：C++ 基座 + UMG 配置页（渐进迁移） | status: todo | owner: ue-dev | acceptance: ①一块界面迁到 UMG 后与 Slate 版逐像素对比差异 < 1 px；②改宽度/间距只需在设计器里改，零编译；③Live Coding 迭代路径有实测记录 | sheet: tasks/T-013.md
- [ ] T-014 启动器：窗口尺寸/位置按目标显示器夹紧 | status: todo | owner: ue-dev | acceptance: 主屏/副屏 × 1920/1280 四种组合，`GetWindowRect` 四边都不越出目标屏 work area，不再跨屏 | sheet: tasks/T-014.md
- [ ] T-015 俯瞰相机压低 + 删 L_PathLineTest 旧灰带 | status: todo | owner: ue-dev | acceptance: 俯瞰改斜视后路线四边仍在面板自由区内、观感更贴地；`L_PathLineTest` 只剩 `RacingLine_Test` | sheet: tasks/T-015.md

## 范围外 / 历史

- 彩蛋立方体（T-001~T-006）：已 `dropped`，不复活；其资产由用户删除。
- 打包 / cook 线：2026-11-26 已被用户砍掉，本计划不涉及。
- SaaS 侧的 `APathLineDemoCar`（演示车、追尾相机、循环重置）：不移植，本平台的车是 CARLA ego。
- 路径提示的材质图 `M_RouteHint`（旧的顶点色路径）：不在本里程碑内；它现在是未提交删除状态，处理见 T-012 的说明。

## 更新记录

- 2026-12-03：重写本计划，目标改为「赛车路径线条（第三渲染器，并存）」。用户已拍板四条（并存 / 3.5 m / 不做循环恢复 / 既有 4 资产当起点）。上一个目标全部标 dropped。
- 2026-12-04：T-009 三条验收阻断已返修，等第二轮独立验收。
