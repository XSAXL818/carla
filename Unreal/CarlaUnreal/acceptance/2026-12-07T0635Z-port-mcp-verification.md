verdict: 项 a 成立；项 b 成立（MCP 起不来且不重试，静默失效的实质成立），但任务书「没有明显报错」半句不成立、且任务书点名的判读信号行在本次实测中并未出现 —— 详见下文「与任务书口径的三处偏差」

# T-016 端口待验证两项 · 取证报告

- 执行：carla-dev（取证）　时间：2026-12-07T06:20Z ~ 2026-12-07T06:31Z（UTC）
- 性质：**取证报告，不是验收裁决**。最终 PASS/FAIL 由 carla-acceptance 独立裁决（Chief 派单）。
- 证据目录（gitignored，不入库）：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\port-check\20261207T060005Z\`
- 原始日志：`editor-a.log`（成功场景）、`editor-b.log`（端口被占场景）、`editor-c.log`（释放后重启恢复场景）、`simulator-a.log`、`backend-a/b.stdout.txt`
- **补充单（编码坑）追加的证据**：`14-launcher-pwsh-resolveonly.txt`（pwsh/5.1 解析对照 + `-ResolveOnly` 干跑 exit 0）、`15-launcher-pwsh-real-launch.txt` / `15-launcher-pwsh.stdout.txt` / `15-launcher-pwsh.stderr.txt`（pwsh 下真实拉起成功、stderr 空）、`16-launcher-game-mode-no-mcp.txt`（启动器 `-game` 实例不起 MCP 的实测）、`17-supplement-teardown.txt`（补充单收尾）
- 结论一律按「实际观测到什么」写，未先写结论再补数据；每条结论都能对到 `Get-NetTCPConnection` 输出与编辑器日志行号。

## 一、任务书两项待验证项原文与结论

### 项 a：「先起编辑器、再起后端」的顺序规则

原文（逐字）：

> **推断来源**：后端 `ensure_tm_port()` 直接调用已验证过（8000 被占 → rebind 8001，report 里记 `port_rebound`），但**完整 spawn 链路未重跑**。
> **要验证的问题**：把「先起编辑器 → 再起后端 → 后端 spawn CARLA」这条完整链路跑一遍，TM 端口归属与 rebind 行为在完整链路里是否仍与直接调用一致。

**结论：成立。** 完整链路（编辑器 6256 → 模拟器 2000 → 后端 8765 → 后端连上并跑 preview 会话）下，TM 端口归属与 rebind 行为与直接调用 `ensure_tm_port()` 完全一致：8000 被外来进程占住时，report 记 `rebound: "8000 -> 8001"`、`port: 8001`、`holder: "pid 27468 (python.exe)"`、`owned_by_self: false`，会话事件里同时落一条 `tm_port_rebound`；占用者全程仍持有 8000，**没有被挤走**。

观测证据：

| 项 | 值 | 出处 |
|---|---|---|
| 基线（8000 空闲） | `{"port": 8000, "configured_port": 8000, "rebound": null, "holder": "", "waited_s": 0.0, "owned_by_self": false}` | `06-item-a-tm-8000-baseline.txt` |
| 8000 被占后重跑完整链路 | `{"port": 8001, "configured_port": 8000, "rebound": "8000 -> 8001", "holder": "pid 27468 (python.exe)", "waited_s": 3.0, "owned_by_self": false}` | `07-item-a-8000-occupied-chain.txt` |
| 会话事件 | `{"t":0.0,"kind":"tm_port_rebound","detail":"TM 端口已改绑：port_rebound: 8000 -> 8001（原端口被 pid 27468 (python.exe) 占用）"}` | `GET /sessions/20261207-142418-995d5d/events.json`，原文已并入 `07-...txt` |
| 会话 id / 状态 | `20261207-142418-995d5d`，最终 `state=preview`，`load_timing.elapsed_s=14.72` | 同上 |
| 8001 最终归属 | `PORT 8001 LISTEN pid=29496 name=python cmd="...python.exe" run.py`（后端自己） | `07-item-a-8000-occupied-chain.txt` 端口快照 |
| 8000 占用者是否被挤走 | **否**，`PORT 8000 LISTEN pid=27468 name=python cmd="...hold8000.py"` 始终在 | 同上 |

链路要点（与直接调用的差异点）：占用 8000 的是自建进程 `hold8000.py`（pid 27468，`SO_REUSEADDR=0`、bind+listen+accept 丢弃），**不是**后端自身进程，因此走的是外来占用分支（`owned_by_self=false`）；`waited_s=3.0` 对应 `TM_PORT_RECHECK_S` 的一次重检等待。rebind 只用了 8001 一个候选端口（`TM_PORT_REBIND_SPAN=32` 未继续往下找）。

### 项 b：「反序时编辑器 MCP 静默失效」

原文（逐字）：

> **推断来源**：引擎插件调 `GetHttpRouter(Port)` 没传 `bFailOnBindFailure`（默认 false，见 `HttpServerModule.cpp:118`），端口被占时**路由注册成功但没有监听器**（`HttpServerModule.cpp:162`）。
> **要验证的问题**：让编辑器 MCP 的目标端口被别的进程占住时，编辑器是否出现「MCP 起不来但没有明显报错」的状态。

**结论：成立（MCP 起不来 + 编辑器不重试，静默失效的实质成立）；但「没有明显报错」这半句不成立，且任务书点名的判读信号行本次实测并未出现。**

实测到的确切状态：

1. 6256 被自建进程 `hold6256.py`（pid 27632）占住后起真编辑器（pid 30184）。编辑器日志 `editor-b.log`：
   - 第 **2144** 行 `LogModelContextProtocol: Starting MCP server on port 6256 (override with -ModelContextProtocolPort=N).` —— **照打不误**，与任务书判读要点描述一致；
   - 第 **2146** 行 `LogHttpServerModule: Starting all listeners...`；
   - 第 **2147** 行 `LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256` —— **这一行是存在的报错**（Error 级，不是 MCP 插件日志段，容易被当成背景噪音略过）；
   - 第 **2148** 行 `LogHttpServerModule: All listeners started` —— **紧跟在 bind 失败之后照打「全部监听已启动」**，没有任何降级/重试提示；
   - 全日志**没有** `failed to start listening` 行（任务书 `HttpServerModule.cpp:162` 那条）。
2. `Get-NetTCPConnection -LocalPort 6256`：监听者仍是 **pid 27632（占位用的 python）**，不是本工程编辑器进程 30184 —— 编辑器**没有**取得 6256 的监听。
3. 握手实测（`09-item-b-mcp-handshake-occupied.txt`）：`GET /mcp` → 连接被重置（`ConnectionResetError` WinError 10054）；`initialize` → 连接中止（`ConnectionAbortedError` WinError 10053）；裸 TCP connect **能连通**（是占位进程 accept 后立刻 close）。即：**握手不通，且失败形态是「连上了但被断开」，不是 405/200。**
4. 释放占用后（`10-item-b-after-release.txt`）：6256 变成 **FREE（一个监听者都没有）** —— 编辑器**不重试绑定**，同一个编辑器实例的 MCP 永远起不来；再探针为 `ConnectionRefusedError` WinError 10061。
5. 恢复（`11-item-b-recovery.txt` + `editor-c.log`）：**必须重启编辑器**。重启后 `editor-c.log` 第 **2149** 行 `LogHttpListener: Created new HttpListener on 127.0.0.1:6256`，第 2150 行 `All listeners started`；`Get-NetTCPConnection` 显示 `PORT 6256 LISTEN pid=24844 name=UnrealEditor`；完整握手全通（`12-item-b-recovery-handshake.txt`）：`GET /mcp` → **405**、`initialize` → **200** + `mcp-session-id: d4ad72aa44b4003674acc690a6ff793a`、`notifications/initialized` → **202**、`tools/list` → 三个 meta-tool（`list_toolsets` / `describe_toolset` / `call_tool`）、`tools/call` `EditorToolset.EditorAppToolset.GetCameraTransform` → **200** 且返回真实相机数据。

成功场景对照（同一套启动参数、6256 空闲时，`editor-a.log`）：

| 场景 | 日志行 |
|---|---|
| 成功（editor-a.log） | 2161 `Starting MCP server on port 6256` / 2163 `Starting all listeners...` / **2164 `LogHttpListener: Created new HttpListener on 127.0.0.1:6256`** / 2165 `All listeners started` |
| 被占（editor-b.log） | 2144 `Starting MCP server on port 6256` / 2146 `Starting all listeners...` / **2147 `LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256`** / 2148 `All listeners started` |
| 恢复（editor-c.log） | 2146 `Starting MCP server on port 6256` / 2148 `Starting all listeners...` / **2149 `Created new HttpListener on 127.0.0.1:6256`** / 2150 `All listeners started` |

→ 可用的判别信号是 **有无 `Created new HttpListener on <addr>`** 与 **有无 `LogHttpListener: Error: HttpListener unable to bind to`**，而不是任务书写的那条。

## 二、与任务书口径的三处偏差（均为事实偏差，需拍板）

**偏差 1：判读要点 ① 所指的信号行不会出现（影响验收判据，必须改）。**
任务书写「编辑器日志里**没有** `failed to start listening` 行」才算监听成立。本机引擎 UE 5.8 实测：端口被占时该行**根本没有出现**（成功时同样不出现），因此该判据在失败场景下会**误判为「监听成立」**。原因在引擎源码路径：`ModelContextProtocolServer.cpp:432` 的 `GetHttpRouter(ActiveServerPort)` 调用发生在 `StartAllListeners()` 之前，此刻 `HttpServerModule.cpp:15` 的 `bHttpListenersEnabled` 仍为 false，于是 `HttpServerModule.cpp:158` 的「立即 StartListening」分支被跳过、`HttpServerModule.cpp:162` 的 Warning 分支也不会走到；真正的 bind 发生在随后的 `StartAllListeners()`（`HttpServerModule.cpp:52-68`），该循环调用 `Listener.Value->StartListening()` 并**忽略返回值**，失败只由 `HttpListener.cpp:102` 打出 `LogHttpListener: Error`，外加 `HttpServerModule.cpp:67` 照打 `All listeners started`。

**偏差 2：任务书点名的 `SceneTools.get_current_level` 在本引擎不存在。**
`list_toolsets` 返回 26 个 toolset（`ToolsetRegistry.AgentSkillToolset`、`AIAssistant.AIAssistantToolset`、`AutomationTestToolset.*`、`DataflowAgent.*`、`EditorToolset.EditorAppToolset`、`EditorToolset.LogsToolset`、`ConfigSettingsToolset.*`、`GameFeaturesToolset.*`、`GASToolsets.*`、`GameplayTagsToolset.*`、`NiagaraToolsets.*`、`PhysicsToolsets.*`、`SemanticSearchToolset.*`、`PCGToolset.*`、`SlateInspectorToolset.*`、`WorldConditionsToolset.*`、`DataRegistryToolset.*`、`PluginToolset.*`、`UMGToolSet.*`），**没有 `SceneTools`**。为完成「tools/call 有返回」这一判据，改用真实存在的 `EditorToolset.EditorAppToolset.GetCameraTransform`，返回 `{"returnValue":{"location":{...},"rotation":{...}}}`。另注：`call_tool` 的参数名是 `toolset_name` + `tool_name`，工具名需带全前缀。

**偏差 3：`run-editor-lowquality.ps1` 在 Windows PowerShell 5.1 下解析失败（根因已定位并复核），且该脚本硬编码 `-game`、无法用于起「真编辑器」。**

根因（PM 已在本机复核，结论一致）：脚本是 **UTF-8 无 BOM**（首字节 `23 20 4c 61` = `# La`）且含中文注释；Windows PowerShell 5.1 按 ANSI 读 .ps1，本机 ANSI 码页为 gb2312(936)，中文注释被读坏后破坏了 `Add-Type` 的 C# here-string，报在第 397 / 601 行 `Unexpected token '}'`。本机 `ParseFile` 实测对照：**pwsh 7.7.0 → errors=0**；**powershell 5.1 → errors=2**（line 397、line 601）。首次起编辑器就是走的 `powershell.exe -File`，因此在起跑第一步就 ParserError 中断（原始输出保留在 `01-editor-launch.stderr.txt`，见下文证据节）。

**正确调用方式（已实测跑通，无需改脚本编码、也没删任何中文注释）**：`pwsh -NoProfile -ExecutionPolicy Bypass -File <脚本路径> <参数...>`。实测记录：`-ResolveOnly` 干跑 exit 0；真实拉起也成功 —— stdout 打印 `launching CARLA (editor/game path) 1280x720 screen=70 monitor=DISPLAY2`、`window placement attempt 1: ... inside DISPLAY2? True`、最终 `UI is up (pid 33524); session state: preview_loading map: Town10HD`，**stderr 为空、无 ParserError**。同一条规则适用于 `run-holo-cockpit.ps1`、`ensure-rider.ps1` 等含中文注释的脚本。

**但用启动器仍起不到本件要的真编辑器**：脚本第 537-539 行硬编码 `$arguments = @($project, '-game', ...)`，且没有任何开关能去掉 `-game`（`-EngineArg` 只能追加参数）。实测确认：启动器拉起的 `-game` 实例（pid 33524）日志里**只有** `LogModelContextProtocol: Registered FEngineAnalytics proxy as the default MCP analytics provider.`，**没有** `Starting MCP server on port`、**没有** `HttpListener`/`HttpServerModule` 任何行，`Get-NetTCPConnection -LocalPort 6256` 为 **FREE**，裸 TCP 探针返回 `ConnectionRefusedError (WinError 10061)` —— 与历史日志比对结论一致：**`-game` 模式根本不起 MCP server**。

因此本件取证（项 a、项 b 都要 MCP 起在 6256）**仍不能走启动器路径**，实际做法是：用引擎 exe `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe` + 脚本同款低画质 cvars（`sg.*Quality 0`、`r.Shadow.Virtual.Enable 0`、`r.AntiAliasingMethod 0`、`r.SSR.Quality 0`、`r.AmbientOcclusionLevels 0`、`r.BloomQuality 0`、`r.MotionBlurQuality 0`、`r.DepthOfFieldQuality 0`、`t.MaxFPS 30`、`r.ScreenPercentage 70`，分辨率 1280×720、`-nosound -nologtimes`）**不带 `-game`** 起真编辑器。**仓库文件一个没改**；带 BOM 的脚本副本只放在 `Saved\port-check\20261207T060005Z\tools-bom\` 下且未使用。

> 附带发现：启动器会**自启后端**（第 493-503 行，`Start-Process ... run.py -WorkingDirectory $backendDir`），本次实测它自动拉起了后端 pid 7596（8765）。这意味着「起编辑器」这条命令会连带把后端进程带起来 —— 起停编排时要把后端一起纳入收尾清理。

## 三、链路口径更正：后端不 spawn CARLA

任务书写的「后端 spawn CARLA」与本机实际不符：后端**不 spawn 模拟器**，只连接 `CARLA_HOST:CARLA_PORT`（默认 127.0.0.1:2000）；模拟器是独立的 `UnrealEditor.exe <project> /Game/Carla/Maps/Town10HD_Opt -game -carla-rpc-port=2000` 进程。本次实测的实际链路顺序为：

1. **真编辑器**（不带 `-game`，pid 10620）→ MCP 起在 **6256**（`editor-a.log` 2161 行 `Starting MCP server on port 6256`；`Get-NetTCPConnection` 6256 LISTEN → OwningProcess 10620 = UnrealEditor.exe，命令行含 `CarlaUnreal.uproject`）；
2. **模拟器**（`-game -carla-rpc-port=2000`，pid 29476）→ **2000** LISTEN（OwningProcess 29476 = UnrealEditor.exe，`simulator-a.log` 打印 `Blueprint parameters loaded successfully`、`Loaded OpenDrive file ...Town10HD_Opt.xodr`、`There are 155 SpawnPoints in the map`）；
3. **后端**（`python.exe run.py`，pid 32700；`TESTPLATFORM_PORT=8765`、`CARLA_PORT=2000`、`CARLA_TM_PORT` 未设 → 默认 8000）→ `GET /health` 200，carla 段 `connected: true` / `port_open: true` / `server_version: 1.0-1fd066f84-dirty` / `client_version: 1.0` / `version_compatible: true` / `rpc_handshake: ok` / `world_query: ok`；
4. 后端跑一次需要 TM 的流程（`POST /sessions/preview_map {"map":"Town10HD"}`）→ 基线 `tm_port=8000`，8000 被占后重跑 → `tm_port=8001` + `rebound`。

即「先起编辑器 → 再起后端」的顺序规则在完整链路里成立；差异只是 CARLA 侧由独立模拟器进程提供，不是后端拉起的。

## 四、端口归属逐项对账

| 时刻 | 端口 | OwningProcess | 进程 | 归属判断 |
|---|---|---|---|---|
| 前置 | 6256 / 8765 / 2000 / 8000 / 8001 | — | — | 全 FREE，无 UE 进程（`00-preflight-ports.txt`） |
| 编辑器起来 | 6256 | 10620 | UnrealEditor.exe（`CarlaUnreal.uproject`） | 本工程编辑器 ✅ |
| 模拟器起来 | 2000 | 29476 | UnrealEditor.exe（`CarlaUnreal.uproject`） | 本工程模拟器 ✅ |
| 后端起来 | 8765 | 32700 | python `run.py` | 本工程后端 ✅ |
| 基线 preview 后 | 8000 | 32700 | python `run.py` | 后端自己的 TM server |
| 占用者起 | 8000 | 27468 | python `hold8000.py` | 自建占用者（**非**官方 UE 组、非真实 TM 语义） |
| 被占链路跑完 | 8001 | 29496 | python `run.py` | 后端改绑后的 TM server ✅ |
| 被占链路跑完 | 8000 | 27468 | python `hold8000.py` | 占用者仍在，**没被挤走** ✅ |
| 项 b 被占 | 6256 | 27632 | python `hold6256.py` | 自建占用者；编辑器 30184 **未取得监听** |
| 项 b 释放后 | 6256 | — | — | FREE（编辑器不重试绑定） |
| 恢复（重启编辑器后） | 6256 | 24844 | UnrealEditor.exe | 本工程编辑器 ✅ |
| 收尾 | 6256 / 8765 / 2000 / 8000 / 8001 | — | — | 全 FREE；`UnrealEditor` / `LiveCodingConsole` / 后端 python 全 0 进程（`13-teardown-final-ports.txt`） |

## 四之二、证据节补充：被编码问题打断的那次尝试（按补充单要求保留）

首次起编辑器走的是 `powershell.exe -File run-editor-lowquality.ps1`，**在起跑第一步就被 ParserError 中断**，该次尝试的原始输出**未删除**，仍原样留在证据目录：

| 文件 | 大小 | 内容 |
|---|---|---|
| `01-editor-launch.stderr.txt` | 499 bytes | `ParserError`：`397 字符: 1` 与 `601 字符: 1`，`Unexpected token '}' in expression or statement`，`FullyQualifiedErrorId: UnexpectedToken`（该文件本身即 ANSI 码页下中文提示乱码的直观证据） |
| `01-editor-launch.stdout.txt` | 0 bytes | 空 —— 脚本连第一行都没执行到 |
| `01-editor-launch.txt` | 176 bytes | 该次尝试的启动器调用记录 |

这一次的**根因不是启动器逻辑有问题**，而是调用方式选错了解释器：5.1 按 ANSI 解码 UTF-8 无 BOM 的中文注释，破坏 `Add-Type` 的 C# here-string。换成 `pwsh` 后同一脚本正常（见偏差 3 与 `14`/`15` 号证据文件）。

## 五、复现方式（辅助脚本，非仓库文件）

全部在 `C:\Temp\carla-evidence\`：

- `t016-itemA-clean.ps1` —— 清理旧的占用者与后端，起新的 8000 占用者与后端，制造纯净的「外来进程独占 8000」场景；
- `t016-itemA-preview.py` —— 打 `POST /sessions/preview_map`、轮询 `GET /sessions/current`、落 `tm_port_report` 原文；
- `t016-itemB.ps1` —— 停掉全部进程 → 起 6256 占用者 → 起真编辑器 → 抓 MCP 启动行与端口归属；
- `t016-mcp-probe.py` —— 裸 TCP + HTTP 探针（区分「连不上」/「连上被断」）；
- `t016-itemB-release.ps1` / `t016-itemB-recover.ps1` —— 释放占用（观察不重试）与重启恢复；
- `t016-handshake-full.py` —— 完整握手五步（GET/initialize/initialized/tools.list/tools.call）；
- `t016-teardown.ps1` —— 收尾与最终端口快照；
- `t016-ps-parse-check.ps1` —— 用 `Parser::ParseFile` 对照 pwsh / powershell 5.1 的解析错误数；
- `t016-launcher-pwsh.ps1` —— 用 `pwsh -NoProfile -ExecutionPolicy Bypass -File` 真实拉起启动器并抓 stdout/stderr；
- `t016-sup-teardown.ps1` —— 补充单收尾（含残留报错文件是否仍在的核查）。

## 六、遗留与建议（不自行决定，需拍板）

1. **任务书判读要点 ① 需改**：把「没有 `failed to start listening` 行」换成「有 `LogHttpListener: Created new HttpListener on <addr>` 行」，否则失败场景会被误判为成立。
2. **建议在项目侧加一条「MCP 端口被占」的可见性**：本机实测的静默面在于 —— 插件行照打、`All listeners started` 照打、编辑器不重试，只有 `LogHttpListener: Error` 一行，且必须重启编辑器才能恢复。是否要在 `run-editor-lowquality.ps1` 启动后加一次 6256 归属自检（读 `Get-NetTCPConnection`，属主不是本编辑器就报错退出），由 PM/用户拍板。
3. **`run-editor-lowquality.ps1` 的 5.1 解析失败**已定位根因（UTF-8 无 BOM + gb2312 码页），**绕法已实测跑通**：一律用 `pwsh -NoProfile -ExecutionPolicy Bypass -File` 调用即可，**不需要改脚本编码、也不需要删中文注释**，故未改仓库文件。但脚本硬编码 `-game`，**无法用于起本件要的真编辑器**（见偏差 3），这一条建议单独开单。
4. `SceneTools.get_current_level` 在本引擎不存在，验收判据需换成实际存在的工具名。

## 七、本次未做的事

- 未改任何仓库文件（`git status` 与派单前一致：无新增产品代码改动）；未 commit、未 push；
- 未编译（只读取证不需要构建；本机 Rider MCP 端点 `http://127.0.0.1:64705/stream` 与 `CarlaUnreal` 运行配置此前已验证可用，本次未触发构建）；
- 未碰官方 UE 组进程与端口，未碰 CARLA TrafficManager 的真实 8000 语义（占用者一律为自建 python 进程）；
- 未手改 per-user 的 `Saved\Config\WindowsEditor\EditorPerProjectUserSettings.ini`，未使用 `-ModelContextProtocolPort=N`（项 b 用的是「占住配置端口 6256」这一路径）；
- 未改任何脚本的编码、未删任何中文注释（补充单要求），起编辑器一律走 `pwsh`；
- 被编码问题打断的那次尝试的残留文件（`01-editor-launch.*.txt`）**未删除**，已在证据节写明它是被编码问题打断的一次尝试；
- 未宣布通过、未给 PASS/FAIL —— 裁决归 carla-acceptance。
