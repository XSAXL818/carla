# 交接说明（给 MiniMax Bot 团队的 Chief）

- 交接时间: 2026-12-07 11:10 +0800（端口裁决后更新版）
- 交接人: 本机 MCode 会话（MiniMax Code / MiniMax-M3.1-Flash）
- 读者: MiniMax Bot 团队主 Bot **Chief**（bot_1e574e0a3ea0，总管）
- 背景: 用户准备把本项目的开发主力切到 MiniMax Bot。本会话上下文不会跟过去，以下自洽。

---

## 0. 端口已裁决：CARLA 组 UE MCP = **6256**（与群公告、仓库引用、现实三者一致）

用户今天先在编辑器 per-user 设置里把 MCP 端口改成 8000，**当天下午决定改回 6256**。现在状态：

| 位置 | 值 | 说明 |
|---|---|---|
| `Config/DefaultEditorPerProjectUserSettings.ini`（项目配置） | `ServerPortNumber=6256` | **实际生效的就是它** |
| `Saved/Config/WindowsEditor/EditorPerProjectUserSettings.ini`（per-user） | 无 `ServerPortNumber` | 用户那条 8000 覆盖消失了：10:44 还在，10:40→10:51:55 那个编辑器实例退出重写该 ini 后就没有了（Chief 当时尚未启动，可排除他人改动）；11:03→11:04 第二次退出重写同样没写回该键。**这是两次观察到的现象，不是文档承诺的行为** |
| CARLA 组群公告 | 「本项目 MCP 在 6256（8000 归 CARLA TM）；官方 UE 组在 8000」 | **现在与现实一致，保持原样即可** |
| `.mcp.json` / `Docs/ref_ports.md` / `Docs/agent_skills.md` | 6256 | 一致，无需改 |
| MCode profile `unreal-mcp` | `streamable-http` → `http://127.0.0.1:6256/mcp`，enabled，无凭据 | 已就位（Chief 已把 description 一并同步成 6256） |

**实测（本机真编辑器，2026-12-07 11:04）**：日志 `LogModelContextProtocol: Starting MCP server on port 6256`，监听 `127.0.0.1:6256`（持有者=编辑器进程），8000 空闲；握手 GET `/mcp` → 405、`initialize` → 200 + `Mcp-Session-Id`、`notifications/initialized` → 202、`tools/list` → `list_toolsets/describe_toolset/call_tool`、`tools/call` `SceneTools.get_current_level` → `/Game/TestPlatform/Maps/L_TestPlatformEntry`。

**给 Chief 的三条提醒**：

1. **别再把 CARLA 的 MCP 往 8000 挪**。8000 是 CARLA Traffic Manager 的（后端 `paths.py` 的 `CARLA_TM_PORT` 默认值），也是 SaaS 官方 UE 组 MCP 的位置。
2. **要改端口就改项目配置**（`Config/DefaultEditorPerProjectUserSettings.ini`）：per-user ini 里的端口值这次在编辑器退出重写时消失了（观察到一次），所以改项目配置更可控 —— 但别把「per-user 一定会丢」当成规则，只是没有理由依赖它。
3. 端口上**同时只能开一个编辑器**（公告原话），动 8000/6256 前先确认占用进程属于哪个工程：`Get-NetTCPConnection -LocalPort 6256` 拿 OwningProcess，再看该 pid 命令行里的 `.uproject`。

---

## 1. 项目与仓库

| 项 | 值 |
|---|---|
| 仓库根 | `G:\Epic\UEProject\CarlaUE5\carla` |
| UE 工程 | `Unreal/CarlaUnreal/CarlaUnreal.uproject` |
| 引擎 | `G:\Epic\EpicApps\UE_5.8_Carla`（UE 5.8 CARLA fork；**不是 git 仓库**，查不到引擎侧改动） |
| 分支 / HEAD | `dev` / `6b05e7678 feat(testplatform): 全息座舱新界面，并修复闸门竞态与窗口尺寸钉死`（61 files changed, +13543 / −308） |
| 同步 | 与 `origin/dev` 完全一致（0/0） |
| 另两组 | SaaS 组项目根 `G:\Epic\UEProject\SaaS`（branch main，官方 UE 5.8），代码互不影响，但共用 Chief 与「同时一个编辑器」约束 |

工程结构：`Source/TestPlatform`（平台 C++ + 后端 python + 工具脚本）、`Plugins/Carla`、`Content/`、`Unreal/CarlaUnreal/{acceptance,tasks,Docs}`。
**先读这三份**：`Docs/UE-PLAYBOOK.md`（历代踩坑）→ `Docs/DELIVERY-GATE.md`（提交闸门）→ 最新验收报告 `acceptance/2026-12-07T0145Z-holo-cockpit-gate-race-and-window-lock.md`。

## 2. 刚做完并已验收 PASS 的三件事

1. **全息座舱新界面** `WBP_CarlaHoloCockpit` / `L_HoloConfigUi`（C++ 基座 `TestPlatformHoloHost` + UMG + 美术管线）。老的原生面板（`STestPlatformUI` / `L_TestPlatformEntry`）已划出范围。
2. **窗口尺寸钉死 1600×900**：`HoloWindowLock::Freeze`（只改窗口样式，摘掉 `WS_THICKFRAME` / `WS_MAXIMIZEBOX`，不碰窗口过程）。不做比例锁的理由：座舱美术已用 `SScaleBox` 等比缩放，比例锁零画面收益却要子类化引擎窗口过程。
3. **闸门竞态修复**：预览期望的归属从「点击前最后一次轮询到的会话 id」改成「`POST /sessions/preview_map` 回执里的新会话 id」（`STestPlatformUI::OnPreviewSessionAck` → 模块 `PreviewSessionId`），另加 300s 时效兜底。

测试工具已入库（`git ls-files` 确认）：`Source/TestPlatform/Platform/tools/holo/{holo-window.ps1, delay-proxy.ps1, race-cycle.ps1}` 等 12 个文件。

## 3. 硬约束（都是踩过坑换来的）

- **提交闸门**：`.githooks/pre-commit` → `Source/TestPlatform/Platform/tools/delivery_gate.py`。产品代码（`Source/TestPlatform/**`、`Plugins/Carla/**`）必须有**比它更新**且首行 `verdict: PASS` 的 `acceptance/*.md`，否则 `git commit` 被拒。豁免：`/Platform/tools/`、`/Platform/backend/tests/`。绕过只能 `--no-verify` 且在提交信息里写明原因。**验收模式可切换（2026-12-07 新增）**：`agent`（默认，必须有 PASS 报告）与 `human`（人工验收，放行并列出本次产品文件）；优先级 `--mode` > 环境变量 `ACCEPTANCE_MODE` > `<git目录>/acceptance-mode`（本机、不进版本库）> 默认 `agent`。查看/切换：`python Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/delivery_gate.py --show-mode` / `--set-mode human|agent`。**本机当前为 human**（用户边开发边给建议）；human 模式下 `.githooks/commit-msg` 会自动在 commit message 追加尾行 `Acceptance-Mode: human`（agent 模式不加；`--no-verify` 连 hook 都不跑所以也没有），历史里能区分「人工验收 / agent 验收 / 跳过闸门」。单测 `python -m pytest .../tools/tests/test_delivery_gate.py`（18 项）。闸门按 mtime 比（60s 余量）；报告里任何行首含「判定/结果/verdict + 失败/fail」的行都判 FAIL。
- **提交信息用中文**，保留 `type(scope):` 这段 ASCII 前缀。
- **禁止对 `Content/Carla/**` 做 `save_current_level`**；证据产物一律放 gitignored 的 `Saved/`。
- **删文件**：`Remove-Item` 被安全策略拦 → `& 'C:\Users\LoongTory\.minimax\bin\mavis-trash-8a807ea6268a.cmd' <绝对路径>`（已确认存在）；递归 `Copy-Item` 也被拦，单文件可以。
- **编译前**关掉本项目的 `UnrealEditor*` / `LiveCodingConsole`，别动别的项目的编辑器。命令：
  `& 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Build\BatchFiles\Build.bat' CarlaUnrealEditor Win64 Development '-Project=G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject' -WaitMutex`
- **PowerShell 编码**：Windows PowerShell 5.1 按 ANSI 读 `.ps1`，含中文注释的脚本必须用 `pwsh`；`winshot.ps1`（System.Drawing）必须用 `powershell`；`holo-click.ps1` 必须用 `pwsh`。
- **本机 Python 的 `http.client` 发出的请求行缺 CRLF**（服务端回 400）→ 代理/回环服务器脚本用 .NET 或 curl 写。
- **后端 `CARLA_PORT` 必须等于座舱进程的 `-carla-rpc-port`**（默认 2020），否则 `load_world` 报「CARLA 未运行：127.0.0.1:<port> 上没有监听」。
- UE 5.8 的 `SScaleBox` 用 `+ SScrollBox::Slot()`（`[]` 不可用）；`gen_common.Q()` 吃 8 位 `#AARRGGBB`。
- **`git status` 里那 10 条未跟踪的临时/探针文件不是脏改动**（加上本交接文档共 11 条）：`MI_R6H_00..05.uasset`、`L_PmcProbe.umap`、`Scratch/WBP_Probe.uasset`、`backend/_r15_model.py`、`Source/TestPlatform/_r15_cal.py`。别提交，也别急着删。

## 4. UE 编辑器 MCP 通道（已实测可用）

- 服务端是引擎插件 **`ModelContextProtocol`**（工程同时启用 `EditorToolset` / `AllToolsets`），跑在**编辑器进程内**：HTTP，路径 `/mcp`，streamable HTTP（响应可能是 `text/event-stream`），后续调用要带 `Mcp-Session-Id`。
- **只在编辑器目标里加载**：`-game` 与打包版不起服务器 —— 要 MCP 必须开**真编辑器**。
- 手写 JSON-RPC 流程（工具目录里没有原生 unreal 工具时的兜底）：
  `initialize` → 取响应头 `Mcp-Session-Id` → `notifications/initialized` → `tools/list` → `tools/call`。
  服务器只暴露 3 个 meta-tool（`list_toolsets` / `describe_toolset` / `call_tool`），真动作在 toolset 里（例：`editor_toolset.toolsets.scene.SceneTools` + `get_current_level`）。
- **MCode 本机 profile**：`unreal-mcp`（streamable-http，`http://127.0.0.1:6256/mcp`，enabled，无凭据）。原生 `mcp__unreal-mcp__*` 工具要**重连会话**后才进工具目录。**MiniMax Bot 侧 bot 的 UE MCP 配置需按 6256 核对**（此前若配的是 8000 就是错的）。
- **端口冲突（仍然存在，只是换了受害者）**：CARLA TM 默认 8000。
  - 后端侧 preflight（`session_runner.ensure_tm_port()`）会在第一次 TM 调用前把端口腾干净，实测输出 `[tm-port] TM 端口 8000 被占用（pid … (UnrealEditor.exe)），已改绑到 8001（port_rebound: 8000 -> 8001）`。说明：本轮是直接调用该函数验证的，没重跑完整 spawn 链路。
  - 反序（后端先占住 8000）时编辑器 MCP 会没有监听器：插件调 `GetHttpRouter(Port)` 没传 `bFailOnBindFailure`（默认 false，`HttpServerModule.cpp:118`），路由照样注册但监听失败。**认日志**：`LogHttpServerModule: Warning: [GetHttpRouter] failed to start listening on port 8000!`（`HttpServerModule.cpp:162`）——插件自己那行 `Starting MCP server on port 6256` 照打不误，别只看它。解法：控制台 `ModelContextProtocol.StopServer` → `ModelContextProtocol.StartServer <空闲端口>`。
  - 端口已定为 6256 后，这条风险只影响「后端先起、TM 占住 8000、编辑器随后想用 8000」的场景 —— 但编辑器现在用 6256，所以实际上 8000 冲突已不成立。

## 5. 交接时刻的机器状态

编辑器**已关**（进程数 0），端口 6256 / 8000 / 8765 / 2020 全部空闲，后端没起 —— 工作台是干净的。
座舱启动：`Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1`（`-Backend http://127.0.0.1:8766` 走代理、`-ResolveOnly` 只解析路径、`-CarlaPort` 默认 2020）；后端 `Source/TestPlatform/Platform/backend/run.py`，env `CARLA_PORT=2020` / `TESTPLATFORM_PORT=8765` / `TESTPLATFORM_HOST=127.0.0.1`，python 用 `C:\SoftWare\MiniConda\envs\chat_carla\python.exe`；证据在 `Saved/holo/`（`race_final.png`、`holo_run.log`、各 backup 日志）。

## 6. 给 Chief 的建议动作（按优先级）

1. **按 6256 配置 UE MCP**（含 bot 侧自己的 MCP 配置核对），别再用 8000。
2. **读 `Docs/UE-PLAYBOOK.md` 和 `Docs/DELIVERY-GATE.md`**：前者是历代踩坑，后者是提交被拒的真正原因，比读代码更快建立直觉。
3. **动编辑器前确认端口与进程归属**（6256 / 8000 / 2020 / 8765），**只结束自己起的进程**；编译前关掉本项目的编辑器。
4. **提交前先写 `acceptance/*.md`**（首行 `verdict: PASS`，mtime 比产品代码新），否则 `git commit` 会被闸门挡回。
