verdict: PASS

# T-016 独立验收报告：端口待验证两项（MCP 监听归属 + 起停顺序规则）

- 验收员：carla-acceptance（独立裁决，只读观测 + 起停编排）
- 任务书：`Unreal/CarlaUnreal/tasks/T-016.md`（只读第 1-122 行「验收标准 / 判读要点 / 验证配方 / 证据落盘位置 / 构建方式」段）
- 原始证据目录：`Unreal/CarlaUnreal/Saved/port-check/20261207T065833Z/`（gitignored，本地保存）
- 取证时段：2026-12-07T06:58Z ~ 2026-12-07T07:27Z（UTC）
- 裁决口径：两项各自三选一（成立 / 不成立 / 未复现）；`verdict: PASS` 指两项的**实质主张**均被本次独立实测证实，且实测与任务书「判读要点」一致；口径不符处在下文单列「与任务书口径的偏差」。

## 0. 结论摘要

| 待验证项 | 结论 | 一句话依据 |
|---|---|---|
| 项 a：「先起编辑器、再起后端」顺序规则下，TM 端口归属与 rebind 行为是否与直接调用 `ensure_tm_port()` 一致 | **成立** | 8000 空闲/被占两种情形下，完整 spawn 链路的 `tm_port_report` 与直接调用**逐字段一致**；TM RPC server 实测落在**后端进程**（8000/8001 的 OwningProcess = `python.exe run.py`），占用者全程未被挤走 |
| 项 b：目标端口被别的进程占住时，编辑器是否出现「MCP 起不来但没有明显报错」的状态 | **成立**（实质）／**「没有明显报错」半句不成立**（字面） | 占端口起编辑器：日志照打 `Starting MCP server on port 6256` 与 `All listeners started`，但**无** `Created new HttpListener`，出现 `LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256`，握手 20 s 无响应；释放后重启即恢复 |

## 1. 环境与基线（实测）

- 引擎：`G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe`
- 工程：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject`
- git 根 `C:\GameProject\CarlaUE5\carla`，分支 `dev`；收尾时 HEAD = `339cb0182 docs(tasks): 对账任务书与缺陷清单，入库 T-014/T-016 报告并立 T-019/T-020`（**他人提交，非本轮**）；`git status --short` 输出为空 → 本轮未改动仓库任何文件，也未 add/commit/push
- 后端解释器：`C:\SoftWare\MiniConda\envs\chat_carla\python.exe`（Python 3.10.21，`import carla` OK，`psutil 7.2.2`）
- MCP 端口来源：项目已入库 `Config/DefaultEditorPerProjectUserSettings.ini` 的 `ServerPortNumber=6256`；per-user `Saved/Config/WindowsEditor/EditorPerProjectUserSettings.ini` 无该键（无覆盖）
- 取证开始前端口状态：6256 / 8765 / 2000 / 8000 / 8001 全部 FREE；无 UnrealEditor / LiveCodingConsole 进程
- 信息隔离：本轮**未读**任务书第 123 行起的「过程记录 / 结案」段，**未读** `acceptance/` 下任何既有报告（含 `2026-12-07T0635Z-port-mcp-verification.md`）；结论全部由本轮实测得出

## 2. 项 a：「先起编辑器、再起后端」顺序规则 —— 结论：**成立**

### 2.1 完整链路怎么搭起来的（实测顺序）

1. **先起真编辑器**（无 `-game`）：pid **33036**，命令行
   `UnrealEditor.exe C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject -log -windowed -ResX=1280 -ResY=720 -nosound -nologtimes`（启动时刻 14:59:54 本地时间）
2. **CARLA 服务端**：编辑器内以 MCP `EditorToolset.EditorAppToolset/StartPIE` 起 PIE，CarlaServer 随之起来 ——
   `LogCarlaServer: Initialized CarlaServer: Ports(rpc=2000, streaming=2001, secondary=2002)`（`Saved/Logs/CarlaUnreal.log` 第 **2748** 行）
   `Get-NetTCPConnection`：2000 / 2001 / 2002 LISTEN，OwningProcess = **33036**（编辑器，本工程 .uproject）
3. **再起后端**：编辑器面板自动拉起后端（`Saved/TestPlatform/backend.json` 写于 15:08:06，晚于编辑器 14:59:54），pid **30284**，命令行 `"C:\SoftWare\MiniConda\envs\chat_carla\python.exe" run.py`，8765 LISTEN → 顺序实测为「先编辑器、后后端」；A2 轮改用后端唯一启动入口 `backend/launch.ps1` 另起（pid **13132**，参数与解析输出见 `backend-a2.stdout.txt`）
4. **走需要 TM 的流程**：`POST /sessions/preview_map {"map":"Town01","record":true,"max_duration_s":120}` → `state=preview`，`load_timing={"step":"done","elapsed_s":20.67}`（A2 轮 13.83 s），ego 出生、背景车 4 辆、路线 484 点 → 说明 TM 相关步骤（`preview()` 的 `load_step="tm_port"` → `spawn_ego`）确实跑到了

### 2.2 判据逐条对账

| 任务书步骤 | 实测 | 判定 |
|---|---|---|
| 1. 起真编辑器（不带 `-game`），记 pid | pid 33036，命令行不含 `-game` | PASS |
| 2. 记 MCP 监听端口与 `Starting MCP server` 行 | 日志 **2146** 行 `LogModelContextProtocol: Starting MCP server on port 6256 (override with -ModelContextProtocolPort=N).`；日志 **2149** 行 `LogHttpListener: Created new HttpListener on 127.0.0.1:6256`；`Get-NetTCPConnection -LocalPort 6256` → LISTEN，OwningProcess = 33036（命令行为本工程 .uproject） | PASS |
| 3. 起后端（run.py，8765）并走一次需要 TM 的流程 | 后端 pid 30284 / 13132；preview_map → state=preview，ego 出生成功 | PASS |
| 4. 记后端 report 的 TM 端口字段 | 见 2.3 两张表 | PASS |
| 5. 核对实际 TM 端口与 8000 归属，确认没挤走官方 UE 组或别的进程 | 8000 / 8001 的 OwningProcess 均为**后端 python 进程**；占位进程 27872 在整个 A2 轮始终持有 8000，未被挤走；官方 UE 组未启动、未触碰 | PASS |

### 2.3 直接调用 vs 完整链路（两组对照，逐字段）

**场景 1：8000 空闲**

```
直接调用 ensure_tm_port()（独立进程 pid 10444）：
  {"port": 8000, "configured_port": 8000, "rebound": null, "holder": "", "waited_s": 0.0, "owned_by_self": false}
完整 spawn 链路 /sessions/current 的 tm_port_report：
  {"port": 8000, "configured_port": 8000, "rebound": null, "holder": "", "waited_s": 0.0, "owned_by_self": false}
```

**场景 2：8000 被自建进程占住（占位进程 pid 27872，`hold_port.py 8000`）**

```
直接调用 ensure_tm_port()（独立进程 pid 26316）：
  _port_is_free(8000) = False
  _port_holder(8000) = 'pid 27872 (python.exe)'
  [tm-port] TM 端口 8000 被占用（pid 27872 (python.exe)），已改绑到 8001（port_rebound: 8000 -> 8001）
  {"port": 8001, "configured_port": 8000, "rebound": "8000 -> 8001", "holder": "pid 27872 (python.exe)", "waited_s": 3.0, "owned_by_self": false}
完整 spawn 链路 /sessions/current 的 tm_port_report：
  {"port": 8001, "configured_port": 8000, "rebound": "8000 -> 8001", "holder": "pid 27872 (python.exe)", "waited_s": 3.0, "owned_by_self": false}
```

**归属证据（`Get-NetTCPConnection` 原始输出）**

```
A1（8000 空闲）：PORT 8000 LISTEN pid=30284 name=python.exe cmd="C:\SoftWare\MiniConda\envs\chat_carla\python.exe" run.py
                 PORT 8001 FREE   PORT 8002 FREE
A2（8000 被占）：PORT 8000 LISTEN pid=27872 name=python.exe cmd="...python.exe" C:\Temp\t016-accept\hold_port.py 8000   ← 占位者仍在，未被挤走
                 PORT 8001 LISTEN pid=13132 name=python.exe cmd="...python.exe" run.py                                  ← TM 落在后端进程
```

**rebind 的三处留痕全部对上**

- 后端 stdout 第 **1175** 行：`[tm-port] TM 端口 8000 被占用（pid 27872 (python.exe)），已改绑到 8001（port_rebound: 8000 -> 8001）`
- 后端 stdout 第 **1176** 行：`[session 20261207-151722-a0ee23] TM 端口已改绑：port_rebound: 8000 -> 8001（原端口被 pid 27872 (python.exe) 占用）`
- 会话 `events.json`（会话 `20261207-151722-a0ee23`）事件：`{"t": 0.0, "kind": "tm_port_rebound", "detail": "TM 端口已改绑：port_rebound: 8000 -> 8001（原端口被 pid 27872 (python.exe) 占用）"}`

### 2.4 项 a 小结

完整 spawn 链路里，TM 端口的**选择、rebind 目标、rebind 记录方式**与直接调用 `ensure_tm_port()` 完全一致；TM RPC server 由**后端进程**持有（不是模拟器、不是编辑器），被占的原端口其属主全程不变，没有把官方 UE 组或任何别的进程挤走。**项 a 成立。**

## 3. 项 b：反序 / 端口被占 —— 结论：**成立**（实质），「没有明显报错」半句**不成立**（字面）

### 3.1 场景 B1：6256 被自建进程占住时起真编辑器

- 占位：自建进程 pid **32328**（`python.exe C:\Temp\t016-accept\hold_port.py 6256`）持有 127.0.0.1:6256
- 起真编辑器（无 `-game`，带低画质 `-ExecCmds` cvar 列表）：pid **27280**
- 编辑器日志（`Saved/Logs/CarlaUnreal.log`，整轮检索结果，逐行）

```
2144: LogModelContextProtocol: Starting MCP server on port 6256 (override with -ModelContextProtocolPort=N).   ← 照打不误，不算证据
2147: LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256                                   ← 失败信号
2148: LogHttpServerModule: All listeners started                                                            ← 照打不误，不算证据
（全日志检索 'Created new HttpListener' = 0 命中）
```

- 端口属主：`PORT 6256 LISTEN pid=32328 name=python.exe cmd="...python.exe" C:\Temp\t016-accept\hold_port.py 6256` → **编辑器 pid 27280 根本没有监听 6256**
- 握手：`GET http://127.0.0.1:6256/mcp` → `curl: (28) Operation timed out after 20007 milliseconds with 0 bytes received`（端口在，但没有 MCP 监听器应答 → 握手不通）

### 3.2 场景 B2：释放占用后重启同一编辑器 → 恢复

- 释放占位进程后重启编辑器（参数与 B1 完全一致）：pid **32364**

```
2146: LogModelContextProtocol: Starting MCP server on port 6256 (override with -ModelContextProtocolPort=N).   ← 照打不误
2149: LogHttpListener: Created new HttpListener on 127.0.0.1:6256                                               ← 成功信号
2150: LogHttpServerModule: All listeners started
（全日志检索 'HttpListener unable to bind' = 0 命中）
```

- 端口属主：`PORT 6256 LISTEN pid=32364 name=UnrealEditor.exe`
- 握手四步全通：`GET /mcp` → **405**；`initialize` → **200** + `Mcp-Session-Id: dddf1cc3422fb1d40e8a1f877b26908e`；`notifications/initialized` → **202**；`tools/list` → **200**（三个 meta-tool）；真实工具调用有返回（见 §4）

### 3.3 项 b 小结

- **成立的部分**：目标端口被占时，编辑器 MCP **确实起不来**——监听器没有建立、握手不通；但编辑器**表面上看起来是起来了**（`Starting MCP server on port 6256` 与 `All listeners started` 两行照打不误）。这就是「静默失效」的实质：错误只落在监听器层，调用方从插件启动日志上看不出任何异常。
- **不成立的部分**：字面意义上的「没有明显报错」不成立——编辑器日志里有 **Error 级** 的 `LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256`。该行正是任务书「判读要点」已更正后指定的失败信号。换言之：失败**可观测**（在日志里），但**不显眼**（不是 Warning、不是弹窗、启动行仍报成功）。
- 补充：任务书点名的 `LogHttpServerModule: Warning: [GetHttpRouter] failed to start listening on port N` 在 B1 / B2 两轮日志中**均未出现**，与任务书的更正一致。

## 4. MCP 握手与工具枚举（现场枚举，未写死工具名）

- `tools/list` → 三个 meta-tool：`list_toolsets`、`describe_toolset`、`call_tool`
- `tools/call list_toolsets` → 现场枚举出 59 个 toolset（含 `editor_toolset.toolsets.scene.SceneTools`、`EditorToolset.EditorAppToolset`、`animation_toolset.toolsets.*`、`state_tree_toolset.toolsets.state_tree.StateTreeTools`、`EditorToolset.LogsToolset` 等）
- `tools/call describe_toolset` → `editor_toolset.toolsets.scene.SceneTools`（确认能取关卡/场景信息）
- **实际调用**（`call_tool`，参数 `toolset_name` + `tool_name` + `arguments`）：
  - `toolset_name=editor_toolset.toolsets.scene.SceneTools`, `tool_name=get_current_level` → `{"returnValue":"/Game/TestPlatform/Maps/L_TestPlatformEntry"}`
  - `toolset_name=EditorToolset.EditorAppToolset`, `tool_name=IsPIERunning` → `{"returnValue":false}`；`tool_name=StartPIE` → `{"returnValue":null}`（PIE 由此启动，CarlaServer 随之在 2000 起监听）
- 释放占用端口后的同一组调用同样有返回（`mcp-tools-call-after-release.txt`）

## 5. 与任务书口径的偏差（实测依据，不改任务书）

1. **「后端 spawn CARLA」与实现不符。** 后端不 spawn 模拟器进程，只连 `CARLA_HOST:CARLA_PORT`（默认 127.0.0.1:2000）；`session_runner.py` 的 `_acquire_client()` 在端口无监听时直接报「CARLA 未运行：…（先启动 CarlaUnreal）」。本轮 CARLA 服务端由真编辑器 PIE 承载（`LogCarlaServer: Initialized CarlaServer: Ports(rpc=2000, streaming=2001, secondary=2002)`，日志 2748 行），后端在其上 spawn ego / traffic。
2. **「编辑器一律用 run-editor-lowquality.ps1」与「真编辑器不带 `-game`」互斥。** 该脚本 `:537-540` 硬编码 `-game`，`-EngineArg` 只能追加不能去掉；`-game` 不加载 `ModelContextProtocolEditor` 模块 ⇒ 不起 MCP server。故 MCP 取证走**路径 A**（直接调引擎 exe，无 `-game`），并在项 b 两轮重启中按 PM 追加口径带上完整低画质 `-ExecCmds` cvar 列表（未加 `-HighQuality`）。
3. **「`tools/call` 工具名需带全前缀」与实测相反。** 带全前缀会被拒：`Unknown tool editor_toolset.toolsets.scene.SceneTools.get_current_level`；必须用**短名 + `toolset_name`**。
4. **任务书提示的 scene toolset 名未出现。** 现场枚举到的是 `editor_toolset.toolsets.scene.SceneTools`，没有 `toolset_registry.toolsets.core.scene`（任务书已注明「以你现场枚举到的为准」，此处仅作留痕）。
5. **首次启动真编辑器未带低画质 `-ExecCmds`。** 项 a 的基线编辑器（pid 33036）启动时只带 `-log -windowed -ResX/-ResY -nosound -nologtimes`；项 b 的两轮（B1 pid 27280、B2 pid 32364）均已按口径带全 cvar 列表。该差异不影响项 a 的判据（TM 端口与 spawn 链路）。
6. **握手取证工具需注意。** UE 的 HttpListener 返回行**缺 HTTP reason phrase**（`HTTP/1.1 405`，而非 `HTTP/1.1 405 Method Not Allowed`），Python 的 urllib / http.client 因此抛 `BadStatusLine('Unknown 505\r\n')`。本轮改用 `curl.exe` 原始取证，四步握手响应行原样留证。
7. **任务书「前置」未提及后端会被编辑器自动拉起。** 实测编辑器面板在 15:08:04 自动起了后端（`Saved/TestPlatform/backend.json` 写入时间），这使「先起编辑器→再起后端」的顺序天然成立；同时也意味着收尾必须连后端一起停（本轮已停）。
8. **判读信号复核。** `LogHttpServerModule: Warning: [GetHttpRouter] failed to start listening on port N`（`HttpServerModule.cpp:162`）在两轮日志中均未出现；`Starting MCP server on port N` 与 `All listeners started` 在**成功轮与失败轮都照打**，证实任务书「不可只看这两行」的提醒成立。

## 6. 原始证据清单（绝对路径，全部在 gitignored 目录）

根目录 `C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\port-check\20261207T065833Z\`

| 文件 | 内容 |
|---|---|
| `a0-direct-8000-free.txt` | 直接调用 `ensure_tm_port()`（8000 空闲）原始输出 |
| `a0-direct-8000-occupied.txt` | 直接调用 `ensure_tm_port()`（8000 被占）原始输出，含 `[tm-port]` 行 |
| `flow-a1-free-8000.txt` | 完整链路 A1 全程日志（preview_map 请求、逐次状态轮询、端口属主、events.json） |
| `flow-a2-occupied-8000.txt` | 完整链路 A2 全程日志（rebind report、端口属主、events.json） |
| `backend-a2.stdout.txt` | 后端 stdout 全文（`:1175` / `:1176` 两行 tm-port 留痕在此） |
| `backend-a2.stderr.txt` | 后端 stderr（uvicorn 启动） |
| `backend-a2-tmport-lines.txt` | 后端 stdout 中 tm-port / port_rebound 行的提取结果 |
| `editor-log-mcp-signals-run1.txt` | 基线编辑器 MCP 三信号（2146 / 2149 / 2150 行） |
| `CarlaUnreal-b1-occupied.log` | B1（6256 被占）整份编辑器日志副本 |
| `editor-log-mcp-signals-b1-occupied.txt` | B1 三信号检索结果（2144 / 2147 / 2148 行） |
| `CarlaUnreal-b2-released.log` | B2（释放后重启）整份编辑器日志副本 |
| `editor-log-mcp-signals-b2-released.txt` | B2 三信号检索结果（2146 / 2149 / 2150 行） |
| `editor-b1-occupied-6256.txt` / `.pid` | B1 启动参数、pid 27280 |
| `editor-b2-released-6256.txt` / `.pid` | B2 启动参数、pid 32364 |
| `editor_pid.txt` | 项 a 基线编辑器 pid 33036 与启动时刻 |
| `mcp-baseline-6256.txt` | 健康编辑器上的四步握手全文（405 / 200+session / 202 / tools-list） |
| `mcp-describe-toolsets.txt` | `list_toolsets` 现场枚举 + 两个 toolset 的 `describe_toolset` 全文 |
| `mcp-tools-call-shortname.txt` | 真实工具调用返回（短名版）与带全前缀被拒的对照 |
| `mcp-startpie.txt` | `StartPIE` 调用返回 |
| `mcp-after-release-6256.txt` | 释放占用端口后的四步握手全文 |
| `mcp-tools-call-after-release.txt` | 释放占用端口后的真实工具调用返回 |
| `final-state.txt` | 收尾进程数与端口状态原始输出 |
| `git-status-final.txt` / `git-head-final.txt` | 收尾 git 状态（工作区空、HEAD 值） |

## 7. 收尾状态（原始输出）

```
=== FINAL PROCESS COUNT ===
UnrealEditor=0
LiveCodingConsole=0
CarlaUnreal=0
python=0
=== FINAL PORTS ===
PORT 6256 FREE
PORT 8765 FREE
PORT 2000 FREE
PORT 2001 FREE
PORT 2002 FREE
PORT 8000 FREE
PORT 8001 FREE
```

本轮自建的占位进程（8000: pid 27872、6256: pid 32328）、本轮启动的后端（pid 30284 / 13132）与两轮编辑器（pid 33036 / 27280 / 32364）均已结束。

## 8. 未改动声明

- 未修改任何 `.cpp` / `.h` / `.ps1` / `.ini` / `.umap` / `.uasset`；未手改 per-user `Saved/Config/WindowsEditor/EditorPerProjectUserSettings.ini`；未使用任何临时端口改写（`-ModelContextProtocolPort` 未使用，配置项未改）
- 未执行 `git add` / `commit` / `push`；收尾 `git status --short` 为空（HEAD 的推进来自他人提交，非本轮）
- 未读取任务书「过程记录 / 结案」段，未读取 `acceptance/` 下任何既有报告作为判据
- 全部外部交互仅限于本机自建的端口占位进程与只读 HTTP 请求；未触碰官方 UE 组、未触碰其 8000 归属