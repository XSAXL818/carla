# Acceptance — backend start recovery + independent run-phase tick-rate degradation

- **Verdict: PASS** (both statements)
- Reviewer: `accept-start-degrade` (independent acceptance agent; no implementation report was supplied, and none was read)
- Date: 2026-12-01 19:39 local (UTC+8) = `2026-12-01T113917Z`; session span 18:39 → 19:39 local
- Project: `C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal` (repo root `C:\GameProject\CarlaUE5\carla`), CARLA 1.0 on UE 5.8 fork, Windows
- Python: `C:\SoftWare\MiniConda\envs\chat_carla\python.exe` (3.10.21) · Editor: `G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe`
- Evidence: `acceptance/evidence-backend-start-degrade/` (40 files) · scratch probes: `C:\Temp\accept-start-degrade\`
- Working tree was already dirty on entry; **I changed no product code, added no commits.**

---

## 1. 陈述 1 — 运行阶段独立判断、独立降频到 20 Hz，且不提速

### 1.1 Code path read (not trusted as proof — used to design the repro)

`Source/TestPlatform/Platform/backend/app/session_runner.py`

| What | Where |
| --- | --- |
| constants `PREVIEW_HZ=30.0 · PREVIEW_FALLBACK_HZ=0.5 · RUN_FALLBACK_HZ=20.0 · DEGRADE_AFTER_OVERRUNS=5 · OVERRUN_BUDGET_FACTOR=2.5` | L28-44 |
| two **independent** counters + two flags (`_preview_overruns` / `_run_overruns`, `preview_degraded` / `run_degraded`) | L661-671 |
| `preview()` resets only the preview side (`_target_hz=PREVIEW_HZ`, `preview_degraded=False`, `_preview_overruns=0`) | L1909-1914 |
| `start()` resets only the run side (`_target_hz = max(1.0, min(hz, 100.0))` from `fixed_delta_seconds`, `run_degraded=False`, `_run_overruns=0`) | L2110-2149 |
| `_loop()` measures every iteration and calls `_note_tick_overrun(elapsed, budget)` | L2543-2653 |
| running branch: `if self._run_overruns >= DEGRADE_AFTER_OVERRUNS and not self.run_degraded: self._target_hz = min(float(self._target_hz), RUN_FALLBACK_HZ)` | L2666-2703 |

The single shared flag the statement describes is gone: preview and run keep separate streaks and separate once-only flags, `preview()` cannot leave a run-side latch set, and the run path uses `min()` rather than assignment.

### 1.2 My own repro that separates old from new behaviour

`C:\Temp\accept-start-degrade\probe_degrade.py` (copy in evidence) drives the **real** `Session.preview()`, `start()` and `_loop()` on a real `Session.__new__(Session)`; only the CARLA boundary is stubbed (a `SlowWorld` whose `tick()` sleeps, a fake client, and `_connect/_run_async/_spawn_*/_build_agent/_apply_weather/...`). It re-runs every case twice: once with the shipped `_note_tick_overrun`, once with a **reconstructed old watchdog** (one shared flag, direct `= 20.0`), so a passing result cannot come from the harness.

Raw output (`probe_degrade.console.txt`, verbatim):

```
===== case=product-preview-then-slow-run posted_run_hz=50.0 watchdog=product preview_slow=True =====
  preview():   state=preview _target_hz=30.0
  after slow preview ticks: preview_degraded=True _target_hz=0.5 ticks=5 (degraded)
  start():     state=running _target_hz=50.0 (posted 50.0 Hz; slow tick = >0.050s; probe tick = 0.20s) preview_degraded=True run_degraded=False
  after slow RUN ticks: run_degraded=True _target_hz=20.0 control_run_hits=None ticks=12 (run watchdog acted: 50.0 -> 20.0 Hz)
  events=['preview_fallback:预览 tick 连续 5 次超出预算，降频到 0.5 Hz', 'run_fallback:运行 tick 连续 5 次超出预算，降频到 20 Hz']
  after fast ticks: _target_hz=20.0 run_degraded=True

===== case=product-fast-preview-slow-run ... =====
  after slow RUN ticks: run_degraded=True _target_hz=20.0 (run watchdog acted: 50.0 -> 20.0 Hz)

===== case=product-slow-run-posted-10hz posted_run_hz=10.0 ... probe tick = 0.40s) =====
  after slow RUN ticks: run_degraded=True _target_hz=10.0 (run watchdog acted: 10.0 -> 10.0 Hz)

===== case=product-new-session-reset =====
  new preview(): _target_hz=30.0 preview_degraded=False _preview_overruns=0
  second slow preview: preview_degraded=True _target_hz=0.5 (degraded again)

===== case=control-preview-then-slow-run ... watchdog=CONTROL(old: shared flag + direct 20) =====
  after slow RUN ticks: run_degraded=False _target_hz=50.0 control_run_hits=1 ticks=12 (run watchdog acted: 50.0 -> 50.0 Hz)
```

| Requirement | Product | Reconstructed old behaviour |
| --- | --- | --- |
| run degrades after a degraded preview (posted 50 Hz) | 50.0 → **20.0 Hz**, `run_degraded=True` | stays **50.0 Hz** (never judges) |
| run degrades with a healthy preview | 50.0 → **20.0 Hz** | — |
| run posted at 10 Hz must not be raised | 10.0 → **10.0 Hz** (`min()`) | 10.0 → **20.0 Hz** (raised) |
| new session resets the preview latch | degrades again (0.5 Hz) | — |

So the harness discriminates: the same SlowWorld that makes the old watchdog stay silent (`_target_hz=50.0`) and loudly speeds a slow run up (`10.0 -> 20.0 Hz`) produces the required behaviour on the shipped code.

### 1.3 Live editor evidence (real panel, real CARLA)

Panel session `20261201-185349-fcc8fb` (editor in `-game`, `-TestPlatformForceUI`, launched per `Docs/LOW-QUALITY-LAUNCH.md`): the preview degraded first (`preview_degraded=true` in `GET /sessions/current`), then a real click on 进入 CARLA 世界 started the run, and `GET /sessions/{id}/events.json` returned both events for the *same* session:

```
{"t":0.233,"kind":"preview_fallback","detail":"预览 tick 连续 5 次超出预算，降频到 0.5 Hz"}
{"t":4.683,"kind":"run_fallback","detail":"运行 tick 连续 5 次超出预算，降频到 20 Hz"}
```

`panel-02-running-degraded.png`: 会话·运行中 | 同步模式·20 Hz, 运行中 25.9 km/h, 10 事件. Two further recipes on the same editor produced the raw script log `case-run-30hz-load.txt` (30 Hz posted, dense traffic, 71 extra vehicles: `run_fallback` at t=0.83, `run_degraded=True`) and the persisted raw body `events.json` of session `20261201-192900-df8df3`, whose only fallback event is `{"t":0.2999733333333333,"kind":"run_fallback","detail":"运行 tick 连续 5 次超出预算，降频到 20 Hz"}` with `preview_degraded=False` — i.e. the run judged on its own even though the preview had not degraded.

Live negative control (`case-run-30hz.txt`, session `20261201-185956-7b265f`): 21 s at 30 Hz with light traffic, `run_degraded` stayed `false` — a merely busy machine does not trip the watchdog, so there is no "always degrades" cheat.

### 1.4 Regression suite

`C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest discover -s tests -v` → **64 tests, `OK`** (9.7 s), including the two new modules `tests/test_tick_rate_fallback.py` and `tests/test_backend_start_recovery.py`. (I designed my own probe rather than relying on those files — see 1.2 — but the suite is green.)

**Statement 1 verdict: PASS.**

---

## 2. 陈述 2 — 后端在 CARLA 未起时也能起来并立刻提供 /health，CARLA 起来后自接管，超时不粘错误

### 2.1 Backend with CARLA down — timestamped (raw: `case-backend-start.txt`, 29.6 kB)

Command under test: `pwsh -NoProfile -File Source\TestPlatform\Platform\backend\launch.ps1 -Port 8765` (the same script the panel spawns). Timeline is measured from the script's own `t0`, so add ~4.95 s to get the launch-relative numbers.

```
[   4.95s] started pwsh -NoProfile -File launch.ps1 -Port 8765 (NoNewWindow, stdout/stderr redirected), launcher pid=10468
[   6.93s] 8765 accepts TCP               -> backend bound ≈2.0 s after launch
[   7.01s] /health answered 200
[  18.52s] listener on 8765: pid=17328    (the python child, not the pwsh wrapper — matters for killing it)
[  18.60s] CARLA server started: <engine> <uproject> -game -windowed -ResX=1280 -ResY=720 -nosound -nologtimes
           -carla-rpc-port=2000 -carla-streaming-port=2001 -quality-level=Low
           -ABSLOG=Saved\Logs\accept-degrade-carla-server.log -ExecCmds=<17 low-quality cvars>   pid=14140
[  20.63s] /health connected=false
[  31.33s] /health connected=false
[  42.01s] /health connected=false
[  46.06s] carla.connected=true at 46.04s : {"carla":{"connected":true,... "port_open":true,
           "server_version":"1.0-2e7637280-dirty","client_version":"1.0","version_compatible":true},
           "carla_rpc":{"healthy":true,...}}
[  67.38s] RESULT backend_tcp_s=6.9263508 backend_health_s=7.0114317 carla_connected_s=46.0424484
```

With CARLA down, `/health` is a **200** and says so honestly — no fatal preflight, no exit:

```
{"backend":{"ok":true,"host":"127.0.0.1","port":8765},
 "carla":{"connected":false,"port_open":false,
          "error":"CARLA 未运行：127.0.0.1:2000 上没有监听（先启动模拟器）"},
 "carla_rpc":{"healthy":false,"reason":"not connected to the simulator: …","tick_state":"idle"}}
```

and the launcher prints `preflight   CARLA 未运行（跳过版本检查；配置界面仍可用）` before `INFO:     Uvicorn running on http://127.0.0.1:8765` (case-backend-start.txt:28 and :34). The old behaviour (preflight dies → card stuck) is gone: `preflight.check_carla_compatibility` only raises on a *reachable-but-incompatible* server or a real version error (`Source/TestPlatform/Platform/backend/app/preflight.py`), and the probe is bounded to 2 s (`STARTUP_PROBE_BUDGET_S=2.0`, `carla_bridge.status_bounded`).

Self-adoption needs no restart: `carla_bridge`'s watcher thread flips `connected` on its own — `46.04 s` above is the CARLA server's own boot time (server process started at 18.60 s), not a backend recovery delay; the backend was already answering throughout. `/health` stayed `connected=true` for the following 10 s.

### 2.2 The timeout state machine — console test

`Tests\TestPlatform\run_backend_start_state_test.ps1` (compiles `BackendStartState.test.cpp` with the VS 18 vcvars, runs the exe): **`OK (0 failing checks)`**, raw in `backend_start_state_test.txt`. Coverage: answered early → nothing raised; 45.5 s with no answer → raised; failed at 45.5 s then answered at 60 s → `clears the failure card: got=yes`, flag cleared, no repeat clear, not waiting; ten later ticks still unreachable → raised exactly once; exactly 45.0 s → still waiting; no request in flight → nothing; failed long ago then answers → clears.

### 2.3 Live panel — the card is raised, and it is cleared as soon as /health answers

Editor `-game` (pid 17940) with the real panel; backend taken down; a blocker held `127.0.0.1:8765` accepting-and-closing so the **panel-spawned** backend could not bind; then a real click on 启动后端 at client (614,403). Raw log (`Saved\Logs\accept-degrade-panel.log`, excerpt in `panel-log-excerpt.txt`), verbatim:

```
25026: LogTestPlatformUI: Warning: backend start: no /health answer within 45 s (45.0 s since the request);
       showing the failure card until the backend answers
25118: LogTestPlatformUI: backend start: /health answered 50.8 s after the request (timeout was 45 s);
       cleared the failure card
```

- The panel did spawn the backend itself: `PANEL SPAWNED BACKEND: pid=23432` ~4 s after the click; the card appeared only after the full window (`CARD RAISED = True` at +58.4 s).
- Card content (`final-3-timeout-card.png`): 启动失败：后端在 45 秒内没有应答。请查看「CARLA TestPlatform Backend」窗口里的错误输出。 with 启动后端 / 重试.
- The blocker was then removed and a real backend started: `/health` 200 at 63.5 s → **0.53 s later** `CARD CLEARED = True`, and `final-4-cleared.png` shows the vehicle grid with no card (accent-button pixels in the card region: 1247 → 0 → 0 in final-3/4/6).
- Adoption path also verified from scratch (`final-5-offline.png` → `final-6-adopted.png`, `card-adopt.ps1`): click with a free port → backend spawned by the panel → `/health` 200 ≈ 6.5 s after the click → panel adopted, no card at any point.
- During the blocked window the panel kept polling (2 s interval while unreachable, `STestPlatformUI.cpp:3525`) and logged 331 `LogHttp … ConnectionError` attempts without ever pinning a stale card.

**Statement 2 verdict: PASS.**

---

## 3. Non-blocking observations (not reasons to fail)

1. **The window is 45 s, not ~20 s.** `STestPlatformUI.h:506` `BackendStartTimeoutSeconds = 45.0`; the card says 「后端在 45 秒内没有应答」. The user statement described the old 20 s wording; widening it is a deliberate product choice and the clearing requirement still holds. Flagging only so the change is not mistaken for a silent behaviour shift.
2. **The 同步模式 chip can lie about the degraded rate.** `_note_tick_overrun` changes `_target_hz` only (`session_runner.py:2703`) and never re-applies world settings, while `/sessions/{id}` reports `fixed_delta` from the run config. A run posted at 30 Hz that degrades to 20 Hz still shows 「同步模式 · 30 Hz」 in the top bar (`panel-03-30hz-degraded.png`, 2.2 fps / 454.7 ms, `run_degraded=true`). For the default 20 Hz run the chip happens to agree. Not what the statement asked, but it is the only place a user can see 降频.
3. **`run_fallback` event text is fixed at 20 Hz** even when the run was posted lower and stays lower (`10.0 -> 10.0 Hz` case still logs 「降频到 20 Hz」). Cosmetic.
4. **One stale-budget tick at run start**: `_loop` refreshes its local `budget` only after the overrun check (L2647-2649), so the first post-start tick is still judged against the previous phase's budget. Producer=no false degrade was observed in either probe or live runs.
5. Environment note, **not attributable to the product**: vehicles spawned into a CARLA world by an external client (my own load probe) are not session-owned and survive session destroy; dense traffic then collided on the next create and one `POST /sessions/{id}/start` hung > 90 s with the session parked at `preview, tick=1` (stop/destroy recovered). My probe caused this; recorded here only so it is not mistaken for a hidden defect or silently lost.

## 4. What I could not fully raw-persist

The *exact* "preview degraded first, then run degrades, same session" sequence exists in two forms: (a) the deterministic probe with an old-behaviour control (§1.2, fully reproducible offline), and (b) the live panel session `20261201-185349-fcc8fb` observed at 18:53 with the event text quoted in §1.3. That session was destroyed afterwards, so its `events.json` now 404s; the durable artifacts for (b) are the screenshot `panel-02-running-degraded.png` and the quoted events. The durable raw JSON (`events.json`, `sessions-current-degraded.json`) covers the complementary case (run degrades while the preview did not). Nothing here is claimed as verified beyond that.

## 5. Minimal reproduction

```powershell
# Statement 1 (offline, 30 s): product vs reconstructed-old, prints _target_hz before/after
C:\SoftWare\MiniConda\envs\chat_carla\python.exe C:\Temp\accept-start-degrade\probe_degrade.py

# Statement 2, backend half (CARLA must be down; ports 2000/8765 free)
pwsh -NoProfile -File Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1 -Port 8765
curl.exe -s -o NUL -w "%{http_code}`n" http://127.0.0.1:8765/health      # 200 within ~2 s, carla.connected=false
# then start CARLA (editor -game -carla-rpc-port=2000 …) and watch /health flip to connected=true, no restart

# Statement 2, panel half: with 8765 held by a blocker that accepts and closes,
# launch the editor per Docs/LOW-QUALITY-LAUNCH.md, click 启动后端, wait 45 s -> card,
# release the blocker, start a real backend -> card clears on the first /health 200.
```

## 6. Cleanup state

Verified after the run: `Get-Process UnrealEditor,CarlaUnreal` empty; `Get-NetTCPConnection -State Listen -LocalPort 2000,2001,2002,8765` empty; no leftover `run.py`/`launch.ps1`/`blocker.py` processes (the panel-spawned `wt.exe`/`cmd /k` windows were closed as well). One early cleanup attempt killed its own shell because its command line contained the literal string `launch.ps1`; redone safely from `C:\Temp\accept-start-degrade\cleanup.ps1` (excludes `$PID`).
