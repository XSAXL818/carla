# 验收报告：停止按钮 / 后端掉线感知 / 同步模式 chip / run_fallback 文案

- 验收方：独立验收 agent（只读，未改任何产品代码，未 commit）
- 时间：2026-12-01 15:42 UTC（本地 23:42，全程 22:47–00:05 +08:00）
- 项目：`C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal`（CARLA 1.0 on UE 5.8 fork，Windows）
- 工作树：10 个已改文件 + 2 个未跟踪 acceptance 目录（验收期间未改动）
- 构建：`Build.bat CarlaUnrealEditor Win64 Development` → exit 0，`[1/8] Compile TestPlatformApi.cpp`、`[2/8] Compile STestPlatformUI.cpp`、`[5/8] Compile CarlaEngine.cpp`，61.52 s；产物 `UnrealEditor-TestPlatform.dll`(1021440 B, 22:54:46)、`Plugins\Carla\Binaries\Win64\UnrealEditor-Carla.dll`(13065216 B, 22:55:36)
- 运行方式：`UnrealEditor.exe … -game -windowed -ResX=1600 -ResY=900 -TestPlatformBackend=http://127.0.0.1:8765 -ABSLOG=<独立日志> -ExecCmds="<低画质 cvar>,t.MaxFPS 30,r.ScreenPercentage 70"`；后端 `C:\SoftWare\MiniConda\envs\chat_carla\python.exe run.py`
- 截图方式：`PrintWindow(hwnd, hdc, 3)`（`PW_CLIENTONLY|PW_RENDERFULLCONTENT`，client-only），必须用 `powershell` 5.1（PS7 下 `System.Drawing` 引用失败）

---

## 结论摘要

| 条目 | 结论 | 一句话 |
|---|---|---|
| A. 运行态右上角是「停止」、停止不做导出 | **PASS** | 文案「停止」/「确认停止？」/「停止中…」，代码只发 `POST /stop`，全仓无「停止并导出」UI 文案 |
| B-1. 后端进程没了 → 快速判「后端进程已退出」 | **PASS** | 三次独立复现：**2.81 s / 3.05 s / 3.26 s**，均 ≤5 s |
| B-2. 本地冻结（游戏线程卡住） | **PASS** | 冻结 12 s → 顶栏「健康 · tick 中断 12.2 s · 23:20」，全程无「已退出」 |
| B-3. 后端还在但响应慢 | **FAIL** | 门与顶栏都断言「进程不在了」：`健康 · 后端未运行` / `后端进程没有起来：45 秒内 … 没有应答`，而进程活着、端口在听（两次实测） |
| C. 同步 chip 不说谎 | **PASS** | 降频后 chip「同步模式 · 20 Hz」= 独立 carla client 读到的 `fixed_delta_seconds=0.05`，world settings 真的变了 |
| D. run_fallback 文案 | **PASS** | 30→20 Hz 真降、20 Hz 不降、10 Hz 不降，三种文案互不相同 |
| E. 回归 | **PASS** | `OK (0 failing checks)`；`Ran 69 tests … OK`（需无活 CARLA，见 E 节） |

**整体：FAIL**，阻断项 1 条（B-3，后端活着但慢时被报成「进程不在」）。

---

## A. 停止按钮 —— PASS

### A1 文案与代码

运行态右上角主按钮（截图 `a2-run-mode.png`，1600×900，`PrintWindow=True`）：

```
[运行中] … 服务器 127.0.0.1:2000 · 已连接 | 健康 · 正常 | 会话 · 运行中 | 同步模式 · 20 Hz | 22 fps · 45.3 ms | 载入预设 | [ 停止 ]
                                                                                                          ↑ teal 实心按钮 x 1526–1587 / y 57–87
```

代码：

- `Source/TestPlatform/Private/STestPlatformUI.cpp:645-658` `StopLabel()` —— 唯一拼这个词的地方：
  `bStopping → 「停止中…」`；`bStopArmed → 「确认停止？」`；否则 `「停止」`。
  注释原文：*“The button does exactly this and nothing else -- POST /sessions/<id>/stop -- so the word is 停止, not 停止并导出: there is no export step in the panel to name”*。
- `STestPlatformUI.cpp:2592-2619` `StopSessionNow()` —— 只有 `Api->StopSession(SessionId, …)`，回调里 `SetSessionRunning(false)` + 状态行「已停止，结果写在 runs/<session_id>/」。**没有任何导出调用**；注释 2611-2614：*“No export verb in the panel: the backend writes the run's files as the session ends (session_runner._export), and the result page downloads them”*。
- `grep -rn "停止并导出" Source/` → **仅 1 处命中，且是注释**（`STestPlatformUI.cpp:648`），不是 UI 文案。

### A2 点击行为（实测，非 unverified）

用 SendInput 真点击（`click_client2.ps1`：`AttachThreadInput`+`SetForegroundWindow`+`BringWindowToTop`+`SetCursorPos`+`mouse_event`；纯 `PostMessage(WM_LBUTTONDOWN)` 无效）：

| 动作 | 观察 |
|---|---|
| 第一次点 (1556,72) | 按钮变「确认停止？」（`a3-after-stop-click.png`） |
| 450 ms 后同点再点一次 | `GET /sessions/current` 0.25 s 内 `state=stopping` → `state=stopped`（`a5-after-confirm-stop.png`） |
| 会话 summary | `stop_reason="manual"`、`sync_lost=false`、`671 ticks`、`duration_s=33.42` |

⇒ 按钮做的就是「停止会话」，两步确认（防误触），无导出分支。**PASS**。

---

## B. 后端掉线感知

### B-1 后端进程没了 → 「后端进程已退出」（目标 ≤5 s）—— PASS

三次独立复现，杀整个进程树（`taskkill /T /F` 于 8765 的监听进程；只杀 pwsh 会让 python 继续占端口，已避开）：

| # | 场景 | 杀 → 门文字出现 | 关键日志 |
|---|---|---|---|
| 1 | 配置屏（preview 会话在跑） | **3.05 s** | `carla: sync cue absent 3.05s` / `panel: port closed 3.05s` / `panel: gate opened 3.05s` |
| 2 | 配置屏（新脚本，50 ms 采样） | **3.26 s** | `carla: sync cue absent 1.29 s` / `carla: sync mode lost 3.26 s` / `panel: gate opened 3.26 s` |
| 3 | 运行态（真同步会话） | **2.81 s** | `carla: sync mode lost 2.81 s` / `panel: port closed 2.81 s` |

截图实证：`b1b-kill\002-t3.10s.png` 门标题「**后端进程已退出**」+「后端进程已退出（http://127.0.0.1:8765 无监听），正在启动新的后端… 0.5 s」；`b1-kill-preview\002-t3.62s.png` 同类。

日志原文（运行态那次）：

```
LogCarla: Error: Synchronous mode lost: no tick cue for 2 s and no client is connected to RPC port 2000
         any more (carla.SyncCueAbsentGrace=2 s). Returning to asynchronous mode so the game thread keeps
         running: clients now read synchronous_mode=false and fixed_delta_seconds=None…
LogTestPlatformUI: backend liveness: nothing is listening on http://127.0.0.1:8765 any more -- the
         backend process is gone (1926.8 s after panel construction)
```

机制（`Plugins/Carla/Source/Carla/Game/CarlaEngine.cpp`）：presence 轮询 1161-1162（Absent 时 0.25 s）→ 缺席 ≥ `carla.SyncCueAbsentGrace`（默认 2.0 s，122-171）→ 1181-1196 放弃等待并回落异步；面板侧 `STestPlatformUI.cpp:3616` 每 tick 读 socket 表（`RefreshBackendPortState`，无网络 I/O），端口关闭即 `bGateProcessGone`（3810 ← `TestPlatformBackendStartState.h:170` `Out.bProcessGone = In.bPortClosed && !In.bReachable;`）。

> 说明：~3 s 的构成是「1 s 缺席确认 + 2 s AbsentGrace + 面板 0.25 s tick」。**面板自身在游戏线程被释放后的一个 tick 内就下结论**；若沿用原来的 `carla.SyncCueGrace=60 s`，则要 60 s。

**关于 `carla.SyncCueAbsentGrace` 的回退风险（独立判断）**：

- 断点调试 / 慢客户端：客户端仍持有 RPC 连接 ⇒ presence=Present ⇒ **2 s 路径不触发**，仍按 Grace 60 s / Ceiling 300 s 走。已实测：连接后 10 s 不发 tick cue（5×AbsentGrace），`probe_connected_silent.py` 读回 `synchronous_mode=True fixed_delta=0.05`，日志无任何 `Synchronous mode` 行 ⇒ **连接中的客户端不会被 2 s 踢掉**。
- 短暂网络抖动：客户端进程在、TCP 连接在 ⇒ 同上，不受影响；只有「OS 层面完全无连接」才 3 s 回落。
- 客户端重启/崩溃后 >3 s 才回来：世界已变异步（`fixed_delta_seconds=None`），客户端需重设 sync；后端有 `sync_reasserts` 会重设，且 `git diff --stat` 显示本改动只有 92 插入 / 4 删除，新增仅 AbsentGrace/AbsentSince/presence 查询，Grace 与 Ceiling 是既有行为。
- 一个限制：若另有工具（监控脚本、notebook）仍连着 RPC 端口，presence 读到 Present ⇒ 掉线仍退化为 60 s。
- 结论：**不构成对正常使用的回退**；这是把「socket 都没了」从 60 s 提前到 3 s，语义正确。

### B-2 本地冻结（游戏线程卡住）—— PASS

冻结编辑器进程 12 s（`NtSuspendProcess`）：

```
t=12.17s [panel: tick liveness] tick liveness: 12.2 s game-thread gap ended (state preview, no session
         was running); asking the backend whether it was up across the gap before keeping a trace
t=20.19s [panel: freeze trace] Warning: tick liveness: game thread did not run for 12.2 s …; the backend
         answered right after the gap, so this was a local freeze -- keeping a 'tick 中断' trace in the top bar
```

截图 `b2r1-freeze\after-resume.png`：顶栏「服务器 … · 已连接｜**健康 · tick 中断 12.2 s · 23:20**｜会话 · 预览中｜同步模式 · 30 Hz」，配置页完整，**全屏无「后端进程已退出」**。全程日志无 `nothing is listening`、无 `Synchronous mode lost`。⇒ 判为本地冻结，保留原有关窗，**未误判为掉线**。

### B-3 后端还在但响应慢 —— **FAIL**

**实测一（干净复现）**：先起一个「每请求 20 s 才应答」的假后端（`slow_backend.py`，进程 20348，端口 8765 一直在 listen），再起编辑器。全程每个采样点都确认 `fake alive=True listening=True`。t≈36 s 时面板（截图 `b3-slow\05-t36s.png`）：

```
顶栏：服务器 — · 未知 | 健康 · 后端未运行 | 会话 · 未知 | 同步模式 · — | 56 fps
门  ：后端没有就绪
      后端地址 http://127.0.0.1:8765
      后端进程没有起来：45 秒内 http://127.0.0.1:8765 没有应答。
```

**实测二（先杀真后端、再起 30 s 假后端）**：t=20 s 时门正确显示「正在启动后端 … 5.3 s」，但顶栏同时是「**健康 · 后端未运行**」（`b2r2-slow\03-t20s-slow.png`），而假后端进程活着、端口在听。

代码依据（这不是采样巧合，是固定分支）：

- `STestPlatformUI.cpp:3377-3400`：`bUp = bAnswered && Api->IsBackendResponding()`；`else if (!bUp) → 「健康 · 后端未运行」`，tooltip 原文「后端 /health 没有应答：**这是后端进程不在**，不是 tick 中断。」——**该分支完全不看端口状态**。
- `TestPlatformApi.cpp:798-799`：任何一次 /health 请求完成（含 12 s 超时，`TestPlatformApi.cpp:380 SetTimeout(12.f)`）都置 `bBackendResponding = bOk`。
- `STestPlatformUI.cpp:2977-2995` `GateVerdict()`：`!IsBackendReachable()` 且启动窗口（45 s）到期 → `「后端进程没有起来：%d 秒内 %s 没有应答。」`；而 `IsBackendReachable()`（2851-2854）在端口仍 Listening 时同样返回 false。
- 面板**明明有**区分能力：`TestPlatformApi.h:341-362` 的 `EBackendPortState{Unknown,Listening,Closed}` 注释写着 *“something is bound to the port: the process is there, it may just be slow”*，门的标题分支（2883-2886）也确实用它避免了「已退出」。但顶栏 chip 与 `GateVerdict()` 的「没有起来」分支没有用它。

⇒ 用户要求「三类必须分开判断，不能混」中，第三类被混进了第一类：**「后端进程已退出」这句话确实没出现（这是对的），但同一情形下另外两处仍断言进程不在**（`后端未运行` / `后端进程没有起来`）。运行态门是折叠的（`GateVisibility()` 563-584），用户实际能看到的只有顶栏 chip —— 也就是最会误报的那一处。

**最小复现**：起 `slow_backend.py 20 8765` → 起编辑器（`-TestPlatformBackend=http://127.0.0.1:8765`）→ 等 60 s。预期「正在启动后端…/后端响应慢」，实际「健康 · 后端未运行」+「后端进程没有起来：45 秒内 … 没有应答」，而 `Get-NetTCPConnection -LocalPort 8765` 显示监听进程一直在。

---

## C. 同步模式 chip 不说谎 —— PASS

30 Hz 会话（`run.fixed_delta_seconds=0.03333`，traffic dense）启动约 6 s 后自然降频：

```
GET /sessions/current → state=running tick=36 hz=20 delta=0.05 sync=True run_degraded=True
```

- 顶栏 chip（`a2-run-mode.png`）：**「同步模式 · 20 Hz」**（不是 30 Hz）。
- 独立 carla client 直连服务器（`probe_world.py`，不经过面板）：

```
world.map=Carla/Maps/Town10HD_Opt
settings.synchronous_mode=True  settings.fixed_delta_seconds=0.05
snapshot.timestamp.delta_seconds=0.0500000007
max_substep_delta=0.0105 max_substeps=5
```

⇒ chip 显示值与服务器真实 `fixed_delta_seconds` 一致，且 world settings 真的变了（不是只改显示）。**PASS**。

（附带观察：配置屏的 chip 在 preview 期间显示「同步模式 · 30 Hz」，而此时世界其实是后端开着的同步世界 —— 与 `/sessions/current` 的 `delta=0.03333` 一致，未发现撒谎。）

---

## D. run_fallback 文案 —— PASS

三例各跑一次（事件来自 `GET /sessions/<id>/events.json`，`kind=run_fallback`）：

| 情形 | detail 原文 | 结果 |
|---|---|---|
| 30 Hz 会话真降频 | `运行 tick 连续 5 次超出预算，降频到 20.0 Hz（原 30.0 Hz）` | tick_hz=20, fixed_delta=0.05, run_degraded=true |
| 本来就在 20 Hz 兜底 | `运行 tick 连续 5 次超出预算，已是 20.0 Hz，不再降频` | tick_hz=20, fixed_delta=0.05, run_degraded=true |
| 低于兜底的 10 Hz 会话 | `运行 tick 连续 5 次超出预算，已是 10.0 Hz，不再降频` | tick_hz=10, fixed_delta=0.1, run_degraded=true |

三种文案互不相同、能区分「真降」「已兜底」「低于兜底」，且**没有**把 10 Hz 会话谎称「降频到 20 Hz」。代码：`session_runner.py:2732-2763`（`changed = applied_hz < current_hz`）。**PASS**。

---

## E. 回归 —— PASS（有一条环境依赖）

| 命令 | 结果 |
|---|---|
| `pwsh -NoProfile -File Tests\TestPlatform\run_backend_start_state_test.ps1` | **`OK (0 failing checks)`**，exit 0（`e1-backend-start-state.log`） |
| `cd Source\TestPlatform\Platform\backend; C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest discover -s tests` | **`Ran 69 tests in 11.1s … OK`**（干净环境连跑 2 次） |

**环境陷阱（必须知道）**：编辑器/CARLA 在跑时跑后端套件会假失败 ——

```
FAIL: test_tick_with_a_closed_port_never_probes (test_backend_start_recovery.WatchdogTest)
  File "…\backend\tests\test_backend_start_recovery.py", line 134
    self.assertEqual(carla_bridge.status()["connected"], False)
AssertionError: True != False
```

连跑 3 次稳定复现（每次 ~23 s）；关掉编辑器（pid 14020）与后端、确认 2000/2001/2002/8765 全空后连跑 2 次全绿（~11.1 s）。该测试依赖「没有活着的 CARLA 可连」，与本次四个改动无关（`test_backend_start_recovery.py` 不在改动清单里）。⇒ 记为**环境依赖**，不是产品回归；但套件在开发机常态（编辑器开着）下会红，建议后续让该用例自己隔离。

---

## 未验证 / 限制

- **unverified**：`carla.SyncCueAbsentGrace` 在真实「断点调试 >3 s 后继续」场景下的表现（我用 `probe_connected_silent.py` 验证了「连接中不被踢」，但没有真的挂调试器）。
- **unverified**：跨平台（Linux/macOS）的 socket 表探测；本次只在 Windows 上验。
- 观察（非本四条要求）：后端进程被挂起（连接仍在、不再 cue）时，同步世界的游戏线程按既有 `carla.SyncCueCeiling=300 s` 冻结 300 s，期间面板**完全画不出**（`PrintWindow` 阻塞 5 分钟）。日志：`Warning: No tick cue for 60 s … but a client is still connected … carla.SyncCueGrace=60 s; … bounded by carla.SyncCueCeiling=300 s` → `Error: Synchronous mode lost: no tick cue for 300 s, which reached carla.SyncCueCeiling (300 s)`。这与用户原始抱怨的「等游戏线程卡顿超时」同源，本次改动没有覆盖（用户对第三类只要求「不误判成没了」，故未计入阻断，但值得单独排期）。
- 观察：运行态顶栏的可见翻转比端口探针结论晚 —— 杀后端 2.81 s 就有结论，但 chip 到 **6.0–7.05 s** 才变（`b2run-kill\chips-strip.png` 逐帧读数），因为 `STestPlatformUI.cpp:3882` `HealthInterval = (bReady && bReachable) ? 5.0 : 2.0` 把 /health 节流到 5 s。仍远快于原来的 60 s，但与「≤5 s」的目标贴边。

---

## 阻断项与最小复现

**阻断 1（B-3）：后端活着但响应慢时，面板断言进程不在。**

- 位置：`Source/TestPlatform/Private/STestPlatformUI.cpp:3395-3400`（顶栏「健康 · 后端未运行」分支不看 `BackendPortState`）、`STestPlatformUI.cpp:2977-2995`（`GateVerdict()` 的「后端进程没有起来」分支同样不看端口）。
- 复现：`python slow_backend.py 20 8765` → 起编辑器 → 等 60 s。
- 期望（用户原话）：三类分开判断，慢 ≠ 没了；应显示「正在启动后端…/后端响应慢」，不应出现任何「进程不在」的断言。
- 实际：`健康 · 后端未运行` + `后端进程没有起来：45 秒内 … 没有应答`，而 `Get-NetTCPConnection -LocalPort 8765` 显示进程一直在听。
- 建议：这两处与门标题（2883-2886）用同一个判据 —— `EBackendPortState::Listening` 时禁止「未运行/没有起来」类断言，改「后端在，但 N 秒没有应答」。

---

## 最终结论

**整体 FAIL。** A（停止按钮）、B-1（进程没了 ≤5 s，实测 2.81/3.05/3.26 s）、B-2（本地冻结不误判）、C（同步 chip 与服务器一致）、D（run_fallback 三种文案）、E（两条回归）均通过；唯一阻断项是 **B-3：后端还活着但慢的时候，顶栏与门的判定文案仍把它说成「后端未运行 / 后端进程没有起来」**，与用户「三类必须分开判断」的明确要求冲突，按上文最小复现即可复现。
