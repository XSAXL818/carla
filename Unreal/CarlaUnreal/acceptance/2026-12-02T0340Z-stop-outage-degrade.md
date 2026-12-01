verdict: PASS

# 独立验收：后端掉线判据（第三轮）— A 陈旧判词 / B chip 翻转 / C 三态 / D 挂起判据 / E 回归

- 验收方：`accept-stale-verdict-3`（只读；未改任何产品代码，未 commit）
- 时间：本地 2026-12-02 02:43 → 03:25（+08），UTC 20261201T184315Z 起
- 证据目录：`Source/TestPlatform/acceptance/20261201T184315Z-stale-verdict-3/`（本文件与目录同名）
- 被测构建：`Binaries/Win64/UnrealEditor-TestPlatform.dll`（mtime 2026-12-02 01:57:21，`Build.bat CarlaUnrealEditor` → `Target is up to date / Result: Succeeded`）
- 采集手段：`PrintWindow(hwnd, hdc, 3)` 整窗截图（客户端 1600×900），单帧 0.55–1.97 s（面板自报 0.4–2.2 fps），因此**所有时间以「帧区间」给出**，见各条；日志行是毫秒级真值。
- 上一轮（`20261201T174842Z-slow-verdict-2.md`）的两条阻断逐条复核：见 A / B。

## 总结论

**整体 PASS。** 上一轮两条阻断都已在**正确场景**下复现为已修复；五条要求（A/B/C/D/E）中没有阻断项。两处只能给到「源码 + 数值一致」而不是「可见文案」的（E1 / E2 的屏幕渲染），单独标 `unverified` 并说明原因（本机面板 HUD 在面板自举会话里不可绘制，见 E 节）。

| # | 要求 | 结论 |
|---|---|---|
| A1 | 门已红 + 杀整棵树 → 判词很快变成「后端进程已退出」，不滞留到门释放 | **PASS**（判词翻转在 kill+2.99…3.58 s，且门一直红着没释放） |
| A-反 | 门红但端口在听（/health 200、/maps 500）→ 判词是「已启动但没拉到清单」 | **PASS** |
| B | **后端正常运行时被杀** → chip 翻转 ≤5 s | **PASS**（kill+2.75…3.35 s；端口事实在 kill+0.51 s 就到） |
| C | 三态互斥（端口关闭 / 在听但超时 / 本地冻结） | **PASS**（三态各自独立取证，措辞互不串台） |
| D | `carla.SyncCueSilenceGrace`=120 s 真触发、世界恢复；不误伤 | **PASS**（+60 s 告警、+120 s 判「connected but silent」并回落异步；20 Hz 慢会话无告警） |
| E1 | 停止按钮文案 = 「停止」 | **PASS（源码/差异级）**，可见文案 `unverified` |
| E2 | chip 与独立 client 的 `fixed_delta_seconds` 一致 | **PASS（数值级）**，可见 chip `unverified` |
| E3 | `run_fallback` 三种情形文案互不相同 | **PASS** |
| E4 | `Tests/TestPlatform/run_backend_start_state_test.ps1` → `OK (0 failing checks)` | **PASS** |
| E5 | `python -m unittest discover -s tests` → OK（编辑器 + CARLA 在跑时） | **PASS**（Ran 69 tests, OK） |

时间口径：用户要求 ≤5 秒。本轮实测 2.75–3.35 s（B），与实现方自报 3.11–3.36 s 同量级；且端口事实（日志 `nothing is listening …`）出现在 kill+0.43…0.51 s，**远早于任何一次 /health 应答**（/health 间隔仍 5 s、silent 场景单请求 12 s 才超时），所以链路不是在等 /health。

---

## A. 陈旧判词（上一轮阻断 1）

场景：慢后端（每请求 20 s）→ 门红 → `taskkill /T /F` 杀整棵树。
证据：`a1-*.png`、`a1-kill-timeline.csv`、`a-editor.log`、`tile-a1-chip.png`、`tile-a1-verdict.png`。

- 门开：`[18.46.26:937] backend gate: opened 1.2 s after panel construction (health=down catalog=empty auto-start=on)`
- 门红：`[18.47.11:988] Warning: backend gate: no-answer after 45.1 s (health=down catalog=empty); staying red until /health answers *and* the catalog loads`
- kill：本地 `02:47:27.784`（`[18.47.27:784]`），`taskkill /T /F` SUCCESS（子进程 13856、13168 一并结束）
- 端口事实：`[18.47.28:215] backend liveness: nothing is listening on http://127.0.0.1:8765 any more -- the backend process is gone (62.5 s after panel construction)` = **kill + 0.43 s**
  （独立 `Get-NetTCPConnection` 轮询报 "port 8765 free after 1.80 s"，该轮询自身约 1.7 s 一次，是上界）

逐帧（kill 为 t=0）：

| 帧 | 帧区间 (s) | chip | 判词 |
|---|---|---|---|
| `a1-kill-01-t1.80s.png` | 1.804–2.413 | 健康 · 后端在，未应答 | 后端在，但 45 秒内 …（端口仍在监听：进程没有退出，是请求超时） |
| `a1-kill-02-t2.43s.png` | 2.435–2.991 | 健康 · 后端已退出 | 后端在，但 45 秒内 …（端口仍在监听…） |
| `a1-kill-03-t2.99s.png` | 2.994–3.576 | 健康 · 后端已退出 | **后端进程已退出：45 秒内 http://127.0.0.1:8765 没有应答，端口也没有监听了。** |
| `a1-kill-04…a1-kill-35-t19.82s.png` | 3.58–19.82 | 健康 · 后端已退出 | 同上（一直如此） |

- 判词翻转落在 **kill+2.99…3.58 s**；chip 在 2.44…2.99 s 那一帧先翻。判词比 chip 晚一帧（≤0.6 s），符合「同一帧或下一帧」。
- **没有滞留到门释放**：门在整段 19.8 s 里一直是红的（红色判词页始终在屏），判词却已经是「已退出」——上一轮那种「红门继续念端口仍在监听」不再出现。
- 反向（门红、端口在听、/health 200、/maps 500）：`a2-half-01/02.png`、`tile-a2-chip.png`、`tile-a2-verdict.png`、`a-fake-half.log` → 判词「后端进程已经启动，但 45 秒内没有拉到地图与车辆清单（读 http://127.0.0.1:8765 没有成功）。」，附「先看终端窗口里后端报的错，再点「重试」…」。**没有出现「已退出」**。

## B. chip 翻转（上一轮阻断 2）——后端正常运行时被杀

场景：真后端 `launch.ps1` 起来、面板已过门（配置页显示、`会话 · 未开始`）→ `taskkill /T /F`。
证据：`b-baseline-01/02.png`、`b-kill-*.png`、`b-kill-timeline.csv`、`b-editor.log`、`tile-b-chip.png`。

- 门释放：`[18.50.48:526] backend gate: released after 261.6 s with 9 maps (the red state had been showing); config page shown`（此后面板是**健康**状态，不是慢后端态）
- 监听进程 pid 26140（python），kill 本地 `02:50:55.744`
- 端口事实：`[18.50.56:251] backend liveness: nothing is listening on http://127.0.0.1:8765 any more … (270.5 s after panel construction)` = **kill + 0.51 s**，同帧开红门 `[18.50.56:263] backend gate: opened 270.5 s …`

| 帧 | 帧区间 (s) | chip |
|---|---|---|
| `b-kill-01` | 1.180–1.707 | 健康 · 正常 |
| `b-kill-02` | 1.714–2.235 | 健康 · 正常 |
| `b-kill-03` | 2.238–2.748 | 健康 · 正常 |
| `b-kill-04` | 2.750–3.352 | **健康 · 后端已退出** |
| `b-kill-05`, `b-kill-06` | 3.35–4.6 | 健康 · 后端已退出 |

- 翻转区间 **(2.750, 3.352] s**，即 **≤3.35 s**，满足 ≤5 s。
- 与实现方自报（探测 2.62 s、绘制 3.11–3.36 s，当时 0.5 fps）一致；上一轮「0.37 s / 5.41–6.92 s」那组数字的场景错配（慢后端 + 门已红）在本轮**没有**重犯：本轮 B 的起点是配置页 + 后端健康。
- 注：`backend gate: opened` 与 kill 同帧、约 5 s 后面板自动拉起新后端（`[18.51.00:958] something is listening again`），所以 `b-kill-39` 又回到「正常」——这是既有自动重启行为，不影响翻转时刻。
- 反向（端口在听、/health 超时）：见 C 第二态，chip 始终「健康 · 后端在，未应答」。

## C. 三态互斥（全量复核）

| 状态 | 证据 | chip | 判词 |
|---|---|---|---|
| 端口关闭 | `a1-kill-03-t2.99s.png` + `tile-a1-chip.png` / `tile-a1-verdict.png` | 健康 · 后端已退出 | 后端进程已退出：… 端口也没有监听了。 |
| 端口在听但 /health 超时 | `c2b-silent-01/04/07-*.png` + `tile-c2-chip.png` / `tile-c2-verdict.png` | 健康 · 后端在，未应答（三帧一致） | 后端在，但 45 秒内 …（端口仍在监听：进程没有退出，是请求超时）。 |
| 本地冻结（后端正常） | `c3-pre-02.png`、`c3-trace-03.png` + `tile-c3b-chip.png` | 健康 · 正常 → 健康 · tick 中断 13.3 s · 02:57 | 门早已释放，判词页不在屏；日志 `[18.57.08:067] … this was a local freeze -- keeping a 'tick 中断' trace in the top bar` |

互斥检查：三种措辞（已退出 / 在，未应答 / tick 中断）没有在任何一态的截图里串到另一种；「已退出」只出现在端口真的关闭时。

C2 场景细节：`fake_backend.py silent`（accept 后一个字节都不回）→ `[19.21.18…19.21.37] LogHttp: Warning: HTTP request timed out after 12.00 seconds URL=http://127.0.0.1:8765/health`（连续 8 次）；`[19.21.25:519] Warning: backend gate: no-answer after 45.6 s (health=down catalog=empty); staying red until /health answers *and* the catalog loads`。此时端口 8765 在听（`Get-NetTCPConnection` = True），面板 55 s 后抓的 3 帧 chip/判词如上。

C3 场景细节（本轮重跑，因为在上一节课的窗口里被豁免了）：suspend 13 s（本地 02:56:44 → 02:56:57），
`[18.56.59:990] tick liveness: 13.3 s game-thread gap ended (state none, no session was running); asking the backend whether it was up across the gap before keeping a trace` →
`[18.57.08:067] Warning: tick liveness: game thread did not run for 13.3 s …; the backend answered right after the gap, so this was a local freeze -- keeping a 'tick 中断' trace in the top bar` →
`[18.57.08:186] top bar now shows a retained interruption of 13.3 s, observed 2026-12-02 02:57:08`。

## D. 挂起判据 `carla.SyncCueSilenceGrace`（默认 120 s）

场景：独立 client 连 2000、`synchronous_mode=True, fixed_delta_seconds=0.05`、tick 3 帧后**保持连接但 132 s 不发 tick cue**（`d_grace_client.py`，日志 `d-grace-client.log`）。
- client：`[03:16:56] ticked to frame 1038; now staying SILENT for 132 s` → `[03:19:08] silence ended after 132.0 s` → `[03:19:10] frame now 1062 (delta 24 …)` → `[03:19:12] settings after the silence: sync=False delta=None`。
- 引擎：`[19.17.57:436] Warning: No tick cue for 60 s … carla.SyncCueGrace=60 s … carla.SyncCueSilenceGrace=120 s (0 = only the ceiling applies) ends the wait once a connected client has been silent that long`
  → `[19.18.57:445] Error: Synchronous mode lost: a client is still connected to RPC port 2000, but no tick cue has arrived for 120 s, which reached carla.SyncCueSilenceGrace (120 s) -- criterion: connected but silent, i.e. the process is there and hung rather than gone or slow … Returning to asynchronous mode so the game thread keeps running: clients now read synchronous_mode=false and fixed_delta_seconds=None`
- 即：**阈值为 120 s、在 +120 s 真正触发**，并在**同一秒**把世界退回异步（我再读一次 settings 已是 `sync=False, delta=None`），仿真的帧号在沉默期间与之后都在前进（1038 → 1062 → 1066），面板/世界恢复可画。
- 不误伤：本轮 03:00–03:05 跑过一段 20 Hz（RUN_FALLBACK 从 30 Hz 降下来）的真实会话，`b2-editor.log` 中 `tick cue|SyncCueSilenceGrace|Synchronous mode lost` **没有任何一条**；地图载入期间的长间隔另有豁免路径（本轮首轮冻结就被判为 `lies inside a panel map-load window; not recorded`，见上一节的对照）。

## E. 回归

- **E1 停止按钮**：`STestPlatformUI.cpp:655-657` = `LOCTEXT("StopVerb", "停止")`；`git diff` 显示本轮**把**「停止并导出」**改成**「停止」，并把提示语里的「停止并导出」同步改成「停止」（例如 `运行中 · 配置已锁定（… 停止请用「停止」）`）。源码层文案 = 要求文案。**可见截图 unverified**：本机面板在「API 或面板自举会话」下 HUD 不可绘制（见下），我没有截到运行态按钮。
- **E2 chip 与独立 client 一致**：`STestPlatformUI.cpp:3357` `Hz = RoundToInt(1.f / Session.FixedDelta)`，`Session.FixedDelta` 由后端报告（`:3360` tooltip「固定步长 %.4f s（由后端报告）」）。实测：会话降频后后端 `delta=0.05`、`tick_hz=20.0`，独立 client（`ask_server.py`）读 `fixed_delta_seconds=0.05, implied_hz=20.0, synchronous_mode=true` → 两者一致（20 Hz）。**可见 chip unverified**（同上）。
  - 为什么 HUD 截不到（如实说明）：本轮为拿「运行态 chip/按钮」，一是用 API 起会话（`POST /sessions` → `/preview` → `/start`），面板判定 `[19.00.36:427] panel gate: left the entry flow: world changed … without a panel-requested preview; the panel stays off for the rest of this run` 并 `test platform UI removed`，之后 `[19.02.24:900] panel layout: minimal run state` 只写了日志、屏幕不画（`e-now-01.png` / `e-hover-01.png` 只有 3D 视图）；二是走面板自己的路径（点地图即自动 `加载地图中…`，`[19.07.57:741] load ack … preview_loading (map Town01)`），两次都在 300 s 后失败：`time-out of 300000ms while waiting for the simulator, make sure the simulator is ready and connected to 127.0.0.1:2000`（本机 Town01 在面板自举流程里载入 >300 s；同一台机器上 API 直接 preview 只要 78 s）。这两条属于**取证手段受限**，不是产品缺陷证据。
- **E3 `run_fallback` 三种情形互不相同**：`e3_texts.py` 打在真实现（`app.session_runner` + `tests._SlowWorld`/`_BrokenWorld`）上，输出 `distinct_details: true`：
  1. `运行 tick 连续 6 次超出预算，降频到 20.0 Hz（原 30.0 Hz）`
  2. `运行 tick 连续 6 次超出预算，已是 10.0 Hz，不再降频`
  3. `run_fallback：把固定步长改为 20.0 Hz 失败：world settings refused (fake)`
  另有真实会话里的生产输出佐证：`{"t":0.5333,"kind":"run_fallback","detail":"运行 tick 连续 5 次超出预算，降频到 20.0 Hz（原 30.0 Hz）"}`（`e-events.json`）。
- **E4** `pwsh -File Tests\TestPlatform\run_backend_start_state_test.ps1` → `OK (0 failing checks)`（含 case 13「端口在 kill 后 0.4 s 关闭」）。
- **E5** `cd Source/TestPlatform/Platform/backend && C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest discover -s tests` → `Ran 69 tests in 24.065s` / `OK`，**在编辑器 + CARLA 都在跑的时候**执行。

## 复现步骤（最小）

A（陈旧判词）：
1. `python fake_backend.py slow 20`（8765）；起编辑器 `launch_editor.ps1`。
2. 等 `backend gate: no-answer after 45.1 s`（门红）。
3. `taskkill /T /F` 杀后端整棵树，同时开始 `burst.ps1` 连拍；看 kill+3 s 前后判词是否变成「后端进程已退出」。
B（chip 翻转）：真后端起来、面板过门（配置页）后 `taskkill /T /F`，连拍；chip 在 kill+2.75…3.35 s 翻成「后端已退出」。
C（三态）：端口关闭 = A 的 kill 帧；在听但超时 = `fake_backend.py silent` + 等 45 s；本地冻结 = `NtSuspendProcess` 编辑器 13 s 后恢复（需面板 map-load 窗口已关闭）。
D（挂起判据）：`python d_grace_client.py 132`；看引擎 +60 s 告警、+120 s `Synchronous mode lost` 且 settings 回落异步。

## 结论

A / A-反 / B / C / D / E3 / E4 / E5 = PASS，E1 / E2 = PASS（源码 + 数值一致，屏幕渲染 unverified，原因是取证手段受限且已给出两种尝试的原始日志）。**整体 PASS**，无阻断项。
