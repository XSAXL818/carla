# 第二轮阻断修复与自验（20261202T015600Z-fix-stale-verdict）

场景与判据对应表放在最前，因为上一轮的 0.37 s 结论就是场景错配造成的。

| 编号 | 场景（这次实测的就是这个） | 结论 | 证据 |
| --- | --- | --- | --- |
| 1 | 编译 | PASS `Result: Succeeded` | `build-editor.log` |
| 2 | 慢后端（20 s/请求）→ 门已红 → `taskkill /T /F` | PASS 判词 + chip 都变「后端进程已退出」；chip `(1.34, 1.50] s`，判词 `(1.55, 1.71] s` | `a2-kill-*`、`a2-kill.out.txt` |
| 3 | 真实后端正常运行 + 会话预览中 → 杀整棵树 | PASS chip 变「后端已退出」：探测 2.62 s，绘制 3.11–3.36 s（当时面板 0.5 fps） | `b2-kill-*`、`b2-kill.out.txt`、`b2-editor.log` |
| 4 | 反向：慢后端在听但 /health 超时 | PASS chip「健康 · 后端在，未应答」，判词「后端在，但 45 秒内 … （端口仍在监听：进程没有退出，是请求超时）」 | `a1-pre-01-*`、`a2-pre-01-*` |
| 5 | 门红但与端口无关（端口在听、/health 200、catalog 500） | PASS 判词「后端进程已经启动，但 45 秒内没有拉到地图与车辆清单…」，没有出现「已退出」 | `a3-catalog-03-*`、`a3-catalog.out.txt` |
| 6 | 回归：本地冻结 12 s | PASS 12.9 s 判为本地冻结并保留「tick 中断」痕 | `b3-freeze.out.txt`、`b3c-trace-02-top.png` |
| 7 | 回归：SyncCueSilenceGrace | PASS 60.81 s 出现 SyncCueGrace 警告，120.83 s 触发 `Synchronous mode lost … SyncCueSilenceGrace (120 s)` | 见「回归 7」原始输出 |
| 8 | 回归：门状态机单测 | PASS `OK (0 failing checks)` | `f1-backend-start-state.log` |
| 9 | 回归：后端单测（编辑器 + CARLA 在跑） | PASS `Ran 69 tests` / `OK` | `f3-unittest-with-editor.log` |

## 改动（仅两个文件，未提交）

`Source/TestPlatform/Private/STestPlatformUI.cpp`

- `GateVerdict()` (:2988) 不再回放只取一次的快照。顺序改为：可达 → catalog 文案；**启动器明确拒绝**（`bBackendStartRefused`）且端口不在听 → 拒绝原因；端口已关 → 「后端进程已退出：%d 秒内 %s 没有应答，端口也没有监听了。」(:3013-3017)；端口在听 → 「后端在，但 …（端口仍在监听：进程没有退出，是请求超时）。」(:3019-3023)；端口状态未知 → 第三种措辞。快照 `BackendStartError` 只剩「上次：」历史 (:3212) 和启动器拒绝两种用途。
- health chip (:3424-3425)：`bUp = HasBackendAnswer() && IsBackendResponding() && !IsBackendPortClosed()` —— 端口关闭这个本地事实直接让 chip 进入 `!bUp` 分支，再由 `IsBackendPortListening()/IsBackendPortClosed()` 选措辞，不再等下一次 `/health` 往返。
- `RequestBackendStart` 拒绝分支置 `bBackendStartRefused = true` (:3125)，门抬起时清零 (:3893)，避免拒绝文案在门红期间压过实时端口事实。

`Source/TestPlatform/Public/STestPlatformUI.h`：新增 `bool bBackendStartRefused = false;` (:598)。

审计「还有谁在回放快照」：`BackendStartError` 的全部引用是 :3004/:3006（仅在启动器拒绝且端口不听时）、:3040（「上次：」可见性）、:3126/:3129（写入）、:3215（「上次：」文本）、:3894（门抬起时快照）。除启动器拒绝外没有任何地方再用它断言进程状态。

## 原始输出

### 1. 编译
```
& 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Build\BatchFiles\Build.bat' CarlaUnrealEditor Win64 Development \
  -project='C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject' \
  -buildscw -WaitMutex -MaxParallelActions=6
[2/5] Compile [x64] STestPlatformUI.cpp
[4/5] Link [x64] UnrealEditor-TestPlatform.dll
[5/5] WriteMetadata CarlaUnrealEditor.target
Result: Succeeded
Total execution time: 20.45 seconds
```
（exit 0；`build-editor.log`）

### 2. 门已红 → 杀后端（慢后端 20 s/请求）
`snap_burst.ps1 -Tag a2-kill -Shots 30 -KillPid 23900`，`taskkill /T /F /PID 23900` 在 t≈0，端口 `8765` 在 t=0.26 s 已无监听：
```
shot 06 t_start=1.30 t_end=1.34  (port 8765 listening=False)
shot 07 t_start=1.50 t_end=1.55  (port 8765 listening=False)
shot 08 t_start=1.71 t_end=1.75  (port 8765 listening=False)
```
- `a2-kill-06-top.png`：`健康 · 后端在，未应答`；`a2-kill-06-gate.png`：`后端在，但 45 秒内 http://127.0.0.1:8765 没有应答（端口仍在监听：进程没有退出，是请求超时）。`
- `a2-kill-07-top.png`：`健康 · 后端已退出`（chip 已翻）；`a2-kill-07-gate.png`：判词仍是旧句（落后一帧绘制）。
- `a2-kill-08-gate.png` / `a2-kill-09-gate.png`：`后端进程已退出：45 秒内 http://127.0.0.1:8765 没有应答，端口也没有监听了。`

即：门红着的情况下杀后端，chip 在 `(1.34, 1.50] s` 翻转，判词在 `(1.55, 1.71] s` 翻转（落后一次绘制，当时面板 3.9–4.0 fps ≈ 250 ms/帧），不是上一轮那种「一直念到门释放」。上一轮 444.2 s 的滞留无法复现。

### 3. 真实后端正常运行 + 会话在跑 → 杀整棵树
`b2-editor.log`（这次带时间戳）：
```
[2026.12.02-02.17.22:205] backend gate: released after 1.2 s with 9 maps; config page shown
[2026.12.02-02.18.40:145] load done: session 20261202-021722-52183f state preview -> loaded; completing the waiting click (map Town10HD)
[2026.12.02-02.19.26:893] backend liveness: nothing is listening on http://127.0.0.1:8765 any more -- the backend process is gone (126.3 s after panel construction)
[2026.12.02-02.19.26:905] backend gate: opened 126.3 s after panel construction (health=down catalog=loaded auto-start=on)
```
杀之前的面板（`b2-pre-02-top.png`）：`服务器 127.0.0.1:2000 · 已连接 | 健康 · 正常 | 会话 · 预览中 | 同步模式 · 30 Hz | 0.5 fps · 2008.3 ms`。
`taskkill /T /F /PID 24108`（launcher 树）在 ≈02:19:24.27（由 `b2-kill-01-top.png` 的落盘时间 02:19:26.787 减该次调用内 t_end=2.52 反推），随后：

| 时刻 | 事实 |
| --- | --- |
| 02:19:24.27 | taskkill 整棵树（python 30636 + pwsh 24108） |
| 02:19:26.787 | `b2-kill-01-top.png` 仍 `健康 · 正常`（此时尚未探测到） |
| 02:19:26.893 | 探测到端口关闭（日志行），门同帧转红 |
| 02:19:27.143 | `b2-kill-02-top.png` 仍 `健康 · 正常`（还没绘制） |
| 02:19:27.380 | `b2-kill-03-top.png` 仍 `健康 · 正常` |
| 02:19:27.627 | `b2-kill-04-top.png` 已 `健康 · 后端已退出 · 未知` |

→ 探测 2.62 s，绘制落在 kill+3.11…3.36 s。这一帧面板自报 `0.5 fps · 1954.9 ms`，一帧就 2 s，所以本轮真实瓶颈是游戏线程帧率，不是 `/health`：`/health` 间隔仍是 5 s（未提速），chip 却在 `/health` 还没有任何回报时就已经翻转。

补充：门转红 5.2 s 后（02:19:32.135「something is listening again」，02:19:32.897 门又抬）由面板自动拉起的新后端让 chip 恢复「正常」——「已退出」不会滞留。

### 4. 反向（在听但没应答）
`a1-pre-01-top.png`：`健康 · 后端在，未应答`；`a1-pre-01-gate.png`：`后端在，但 45 秒内 http://127.0.0.1:8765 没有应答（端口仍在监听：进程没有退出，是请求超时）。`
同一台编辑器上把后端换成慢后端后（`a2-pre-01-*`）判词又实时变回这句（此前是「已退出」），说明判词是每次重算的，不是快照。

### 5. 门红但与端口无关
`bad_catalog.py`（`/health` 立刻 200、其他全部 500）接管 8765，端口在听：
```
/health -> 200
/maps status: 500
LogTestPlatformUI: backend liveness: something is listening on http://127.0.0.1:8765 again
```
`a3-catalog-03-gate.png`：`后端进程已经启动，但 45 秒内没有拉到地图与车辆清单（读 http://127.0.0.1:8765 没有成功）。`
`a3-catalog-03-top.png`：`服务器 · 已连接 | 健康 · 正常 | 会话 · 未开始`。没有误报「已退出」。

### 6. 回归：本地冻结 12 s
```
t=0.000 s NtSuspendProcess(pid 8616) -> 0
t=12.017 s NtResumeProcess -> 0 (frozen 12.0 s)
[18.24.21:234] tick liveness: 12.9 s game-thread gap ended (state none, no session was running); asking the backend whether it was up across the gap before keeping a trace
[18.24.30:582] Warning: tick liveness: game thread did not run for 12.9 s ...; the backend answered right after the gap, so this was a local freeze -- keeping a 'tick 中断' trace in the top bar
[18.24.30:593] Warning: tick liveness: top bar now shows a retained interruption of 12.9 s, observed 2026-12-02 02:24:30
```
`b3c-trace-02-top.png`：`健康 · tick 中断 12.9 s · 02:24`。（`b3b-freeze.out.txt` 是 1.2/3.1/5.0/6.9 s 的密集抓图，那时痕还没画出来——面板要先拿到一次 /health 应答才敢判本地冻结，9.3 s 后才落痕，这是既有逻辑，不在本次改动范围内。）

### 7. 回归：SyncCueSilenceGrace
用 REST 起会话（`POST /sessions {"map":"Town10HD"}` → `preview` → `start`，`sync_mode: true, tick_hz: 20`），然后 `NtSuspendProcess` 后端：
```
t=  60.81  LogCarla: Warning: No tick cue for 60 s in synchronous mode, but a client is still connected to RPC port 2000 ... carla.SyncCueGrace=60 s. carla.SyncCueSilenceGrace=120 s ...
t= 120.83  LogCarla: Error: Synchronous mode lost: a client is still connected to RPC port 2000, but no tick cue has arrived for 120 s, which reached carla.SyncCueSilenceGrace (120 s) ...
resume at t=126.0 s
```
（引擎判据，与本次面板改动无关，确认没被带坏。）

### 8–9. 回归：单测
```
Tests\TestPlatform\run_backend_start_state_test.ps1
-> OK (0 failing checks)            # f1-backend-start-state.log
cd Source/TestPlatform/Platform/backend && python -m unittest discover -s tests
-> Ran 69 tests in 25.657s / OK     # f3-unittest-with-editor.log（编辑器与 CARLA 都在跑）
```

## 没做到的 / 需要注意

- **时间分辨率**：客户端 PrintWindow 一次 0.06–0.12 s，但整窗截图本身不是问题；瓶颈是编辑器帧率。慢后端场景 3.9–4.0 fps（≈250 ms/帧），会话预览场景 0.5 fps（1955 ms/帧）。所以第 3 项只能在「帧」这个粒度上给结论：探测 2.62 s、绘制 3.11–3.36 s；`≤2 s` 这个「最好」目标在该场景（0.5 fps）里被帧率挡住了，慢后端场景（4 fps）实测 1.34–1.50 s。
- 第 2 项里判词比 chip 晚一次绘制（chip 在 1.50 s 那帧已翻，判词在 1.71 s 那帧翻）。两者都是 `Text_Lambda` 现算，没有状态回放；这一帧差是绘制顺序/失效顺序，不是新的滞留，但如果验收要求「同一帧」而不接受「下一帧」，这一点需要再谈。
- 第 3 项没有起独立的 CARLA 服务器，用的是「面板 + 真后端 + 后端拉起的 Town10HD 预览会话」——本机就是同一个 editor 进程既当 CARLA 服务器又当面板宿主。会话/同步状态在跑（`会话 · 预览中`、`同步模式 · 30 Hz`），但这不是 acceptance 里 S2 那种从 config 页手动点出来的 run。
- 未改 `/health` 频率（仍是 5 s；不可达时 2 s 的既有分支没动），未改端口探针的 0.5 s 节流。
- 未 `git commit`；工作树里除本次两个文件外还有上一轮的改动（`TestPlatformApi.*`、`TestPlatformBackendStartState.h`、backend `session_runner.py` 与两个 tests），保持原样。
