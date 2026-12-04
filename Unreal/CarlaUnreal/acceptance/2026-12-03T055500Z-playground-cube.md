# 验收判决：playground-cube（TestPlayground / BP_FloatingCube）

- 判决：**BLOCKED**
- 时间：2026-12-03 13:55 本地（UTC+8，即 05:55Z）
- 角色：独立验收方，只读；未修改任何 .umap/.uasset/.cpp/.ini；未 git add/commit
- 结论一句话：检查 A 未能执行（编辑器被另一路自动化占用），检查 B、C 无法完整取证，检查 D 基本通过但 Instance Editable 未验证。

## 阻塞原因

- 闸门未通过。编辑器当前关卡为 `/Game/PathLine/L_PathLineTest`，另一路自动化在 13:44–13:47 反复启停 PIE 并切换 `Overview`、`World_5` 等关卡（日志 `LogWorld` / `LogPlayLevel`，本地 +8）。`LogTestPlatform` 仍在轮询 `127.0.0.1:8765` 并报告后端已消失。证据：`accept/gate-editor-state.txt`。
- 本轮 13:46:13 我的 StartPIE 落在对方关卡上，随即被对方 CleanupWorld 结束。我没有对对方会话调用 StopPIE，`IsPIERunning` 为 false。
- 世界时钟不可观测。`GetTimeSeconds` 只存在于 BP 图内，任何已暴露的工具都读不到它。因此即使编辑器空闲，也无法在不循环论证的前提下独立取得"自转周期 = 4 ± 0.1 s"的绝对值。只能非循环地验证振幅（cm）与两个周期的比值（P_bob : P_rot = 1 : 2）。

## 逐项检查表

| 项 | 判据 | 实测 | 证据 | 结论 |
|---|---|---|---|---|
| A 运动学 | ≥6 采样、墙钟 ≥40 s | 0 采样（闸门未过） | `accept/gate-editor-state.txt` | BLOCKED |
| A 时钟可观测性 | 世界时间可独立读取 | 无可读接口 | 工具清单（Object/Scene/BlueprintTools） | BLOCKED |
| B 资产隔离 | git 层相对 HEAD 零改动 | git.exe 启动被沙箱拒（dotnet 管道 ACL），无法 `git status` / `diff`。时间戳扫描见下 | `accept/testplayground-file-list.txt` | BLOCKED |
| C 关卡纯度 | 地板 + 光照 + 1 实例，不引用 CARLA 资产 | 未加载关卡，无完整 actor 表。字节扫描：`/Game/Carla` 引用 0 处 | `accept/umap-bytescan.txt` | BLOCKED |
| D 蓝图实现 | 默认值 4 / 30 / 2；Tick 公式；BeginPlay 记录 | 见下方 D 细项 | `accept/bp-cdo-defaults-raw.json`、`accept/bp-eventgraph-summary.txt` | PARTIAL（Instance Editable 未验证） |

### 检查 B 细项（时间戳替代扫描）

- `Content/Carla`：当日修改 0。`Config`：当日修改 0。
- `Source`：当日修改 245 个，其中 1096 个 `Source/TestPlatform/Platform/runs/` 运行目录下的产物，另有 20 个非运行产物源码，例如 `Source/TestPlatform/Private/TestPlatformModule.cpp`（11:19）、`STestPlatformUI.cpp`（09:52）、`RouteHintActor.cpp`（09:08）、`TestPlatform.Build.cs`（05:08）。这些属于其他工作流，需确认是否在 HEAD 中。
- `Plugins` 17 个、`Binaries` 8 个构建产物，修改时间 11:20–11:22。
- `Content/TestPlayground/` 仅 2 个文件：`TestPlayground.umap`（40839 B）、`Blueprints/BP_FloatingCube.uasset`（89803 B）。
- 结论：新增仅落在 `Content/TestPlayground/` 这一点成立；但"其余零改动"无法证明，且 `Source` 有当日非 Playground 改动。

### 检查 C 细项

- 字节扫描结果：`/Script/Carla` 1 处，`AutowareWorldSettings` 1 处，`/Game/Carla` 0 处。
- actor 名称（字节扫描）：`BP_FloatingCube_C_0`、`PlayerStart_0`、`SkyAtmosphere_0`、`SkyLight_0`、`ExponentialHeightFog_0`、`DirectionalLight`、`StaticMeshActor_1`。地板 Z=0 与实例 `(0,0,150)` 未能独立验证。
- **AutowareWorldSettings 判定**：它是 CARLA 插件的 C++ 类（`/Script/Carla`），不是内容资产。字面上不属于"引用 CARLA 资产"，但它把关卡的 WorldSettings 绑定到 CARLA 插件模块，使该关卡依赖 Carla 模块，也违背"关卡纯度 / 不碰现有 CARLA 资产"的验收意图。我判为**不合格**，应改回引擎默认 WorldSettings（`/Script/Engine.WorldSettings`）。

### 检查 D 细项（独立重读）

- CDO 默认值：`RotationPeriod = 4`、`BobAmplitude = 30`、`BobPeriod = 2`，符合。
- BeginPlay：`SetBaseLocation ← GetActorLocation`，`SetStartTime ← GetTimeSeconds`，符合。
- Tick：`t = GetTimeSeconds − StartTime`；`Yaw = 360·t / RotationPeriod`；`Z = BreakVector(BaseLocation).Z + BobAmplitude·Sin(2π·t / BobPeriod)`；Roll、Pitch 为未连接的 0，符合。
- Instance Editable 标志：现有工具只有 setter，没有 getter，未验证。

## 反算数值

- 自转周期、浮动周期、振幅、峰峰值：均未取得（检查 A 未执行）。

## 需要实现者处理的项

- 为 BP 增加只读的已流逝时间变量（如 `ElapsedTime`），或提供等价探针，使世界时间可观测，从而能独立验证 4 s 周期。
- 把 `TestPlayground` 关卡的 WorldSettings 改回引擎默认类，移除对 `/Script/Carla` 的依赖。
- 确认 `Source/TestPlatform` 的当日改动是否属于本次工作，并在 git 可用后给出 `status` / `diff --stat HEAD` 快照。
- 等另一路自动化（PathLine）释放编辑器后，再重跑验收。

## 证据文件

- `acceptance/evidence-playground-cube/accept/mcp-call.ps1`：只读 MCP 调用脚本（逐行增量读 SSE，命中 id 即关闭）。
- `accept/gate-editor-state.txt`：闸门快照，含 PIE 启停日志与当前关卡。
- `accept/bp-variables-raw.json`、`accept/bp-cdo-defaults-raw.json`、`accept/bp-eventgraph-summary.txt`：蓝图证据。
- `accept/umap-bytescan.txt`：umap 字节扫描（粗略，不是完整解析）。
- `accept/testplayground-file-list.txt`：TestPlayground 文件清单。
- 未产出：采样 JSON、拟合输出、关卡 actor 全表、PIE 截图（闸门未过，未取得）。
