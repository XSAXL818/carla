verdict: PASS

# 验收：预览降频不再饿死渲染 + 终端噪音消除

- 时间：2026-12-06 16:00Z（本地 16:00）
- 需求来源：用户看完终端日志后明确「不要有这个」（指终端里的降频行与版本不匹配告警），并经问卷选择「原生面板这屏先不动，只改降频策略」。
- 验收方式：**独立验收 agent**（verifier）两轮实测取证：第一轮判定 PASS 并指出 3 处需修正，实现方修完后由同一 agent 追加第二轮复核（结论同为 PASS）。
- 改动范围：仅后端（`Source/TestPlatform/Platform/backend/`）+ 一行架构文档；**未改动任何 C++ / UI**。

## 用户原话

> 你看这个终端跑的信息，不要有这个

## 逐条判定

### 1. 预览不再被降到 0.5 Hz（编辑器不再被钉死）— PASS

根因：同步模式下客户端 tick 率**就是**编辑器帧率（模拟器在两次客户端 tick 之间停着等），后端每睡 1 秒，编辑器就一帧不画。旧逻辑 `_degrade_rate("preview_fallback", …, 0.5, apply_world=False)` 把 tick 预算从 33 ms 变成 2 s，于是后端主动睡 1.9 s —— 那不是保护，是冻结。

改法：**preview 不再降低 `_target_hz`**。慢 tick 时 `sleep_for = budget - elapsed` 本来就是负的（不睡），所以「什么都不降」= min(请求速率, 主机能力) = 主机自己的速率，没有额外人为空转。

独立 agent 逐路径核查 `_target_hz` 的全部赋值点，确认 preview 阶段恒为 30.0：

| 行号 | 赋值 | 阶段 |
|---|---|---|
| `session_runner.py:1909` | `self._target_hz = PREVIEW_HZ` | `__init__`（30.0） |
| `session_runner.py:3375` | `self._target_hz = PREVIEW_HZ` | `preview()`（30.0） |
| `session_runner.py:3784` | `self._target_hz = max(1.0, min(hz, 100.0))` | `start()`（进入 running） |
| `session_runner.py:4664` | `self._target_hz = applied_hz` | **仅** `_degrade_rate()` 内部，而它唯一的生产调用点在 `_note_tick_overrun` 的 `running` 分支 |

`PREVIEW_FALLBACK_HZ` 常量已删除，全仓库 0 命中。

### 2. 实机：目标保持 30 Hz，实测回到 21 Hz — PASS

独立 agent 用**第二个 carla.Client**（只监听 `world.on_tick`、不驱动世界，与历史证据 `acceptance/20261201T210102Z-final-four.md` 同口径）交叉验证：

```json
{ "observer_ticks": 258, "observer_span_s": 12.0, "observer_hz": 21.417,
  "observer_median_interval_s": 0.047,
  "world_fixed_delta_before": 0.03333333333333333,
  "world_fixed_delta_after":  0.03333333333333333,
  "world_sync_mode": true,
  "backend_target": 30.0, "backend_measured": 21.461,
  "backend_fixed_delta": 0.03333, "backend_preview_degraded": false }
```

后端 `/sessions/current` 原始采样（实现方最终代码那一轮，会话 `20261206-155928-78fe3f`）：

```
15:59:39 state=preview tick=73  target=30 measured=21.492 chip=21.492 interval=0.04653 fixed_delta=0.03333 degraded=False
15:59:44 state=preview tick=181 target=30 measured=21.407 chip=21.407 interval=0.04671 fixed_delta=0.03333 degraded=False
15:59:49 state=preview tick=288 target=30 measured=21.395 chip=21.395 interval=0.04674 fixed_delta=0.03333 degraded=False
15:59:54 state=preview tick=396 target=30 measured=21.445 chip=21.445 interval=0.04663 fixed_delta=0.03333 degraded=False
```

| 判据 | 旧行为 | 现在 | 判定 |
|---|---|---|---|
| 节奏目标 | 0.5 Hz | **30 Hz**（未被降频） | PASS |
| 实测 tick 率 | 0.500 Hz（观察者）/ 0.499 Hz（后端） | **21.417 Hz**（观察者）/ 21.4 Hz（后端） | PASS（约 43×） |
| 世界步长 | 0.0333 s | 0.03333 s（直接读模拟器 `fixed_delta_seconds`） | PASS |
| 同步模式 | true | true | PASS |

### 3. 终端噪音 — PASS

| 日志文件 | `Version mismatch detected` | `Client API version` | `Simulator API version` | `降频` | `预览 tick 连续` |
|---|---|---|---|---|---|
| `backend.log`（改动前那轮） | 0 | 0 | 0 | **2** | **2** |
| `backend.log.err`（改动前那轮） | **207** | **207** | **207** | 0 | 0 |
| `backend.log`（现在） | **0** | **0** | **0** | **0** | **0** |
| `backend.log.err`（现在） | **0** | **0** | **0** | **0** | **0** |

两处噪音的来源与处理：

- **降频行**：preview 不再降频，且降频报告**不再打印到终端**（只写 `kind="preview_shortfall"` 事件，面板事件列表仍可见）。run 阶段真降频时仍然打印（那时世界步长确实变了）。
- **版本不匹配告警**：原生 carla 客户端库在 `get_world()` 时按**字符串精确比较**打印三行（客户端 `1.0` vs 模拟器 `1.0-1fd066f84-dirty`）。两边是同一份代码，后端自己按主版本校验（`version_check()`）并在 `/health` 里报 `version_compatible: true`。现由 `carla_bridge.install_stderr_filter()` 把整个进程的 stderr 过一道管道过滤器，**只丢这 3 行**，其余（uvicorn 日志、真实 RuntimeError、Traceback）原样转发。

独立 agent 的合成验证：

```
filter installed: True
→ 终端收到: "ERROR: synthetic failure reached stderr"
→ 终端收到: "Traceback (most recent call last): synthetic"
→ 被吞掉:    "WARNING: Client API version     = 1.0"
→ 被吞掉:    "WARNING: Version mismatch detected: …"
```

正常内容未被误吞：本轮 `backend.log` 有 1850+ 行 uvicorn 访问日志与 23 行会话业务打印，`backend.log.err` 有 4 行 uvicorn 启动 stderr；真实错误（背景车生成 `RuntimeError: Spawn failed because of collision`）在日志里可见。

### 4. 回归测试 — PASS

```
cd Source/TestPlatform/Platform/backend
python -m unittest discover -s tests -q
→ Ran 264 tests ... OK
```

（改动前 256 条，新增 8 条：preview 循环不冻结、测量窗口跟随实测间隔、阶段切换清零观测间隔、版本噪音过滤 4 条等。）

**反证实验**（独立 agent 在**副本**上把旧逻辑注入回运行时，新测试确实失败，仓库文件未动）：

```
test_a_slow_preview_keeps_ticking_instead_of_being_frozen ... FAIL
  AssertionError: 0.5 != 30.0
```

同口径吞吐对比（假世界每 tick 0.08 s，观测 3 s）：

| 逻辑 | 3 秒内 tick 数 | `_target_hz` | `measured_tick_hz()` |
|---|---|---|---|
| 新（只报告不降频） | **32** | 30.0 | 10.688 |
| 旧（0.5 Hz 地板） | **6** | 0.5 | **None**（回落成目标值撒谎） |

### 5. 测量窗口跟随实测间隔（配套项）— PASS

主机慢于目标时，固定 2 s 窗口装不下 3 个 stamp → `measured_tick_hz()` 为 `None` → 芯片回落到目标值**撒谎**（正是 `final-four` 验收里「陈述 1 FAIL」的同类问题）。窗口改为 `max(2 s, 3/目标, 3×实测间隔)`。

独立 agent 数值仿真（用真实实现）：

| 目标 | 实测间隔 | 窗口 | 测得 | 真值 |
|---|---|---|---|---|
| 30 Hz | 2.00 s (0.5 Hz) | 6.00 s | 0.500 | 0.500 ✅ |
| 30 Hz | 0.0467 s (21.4 Hz) | 2.00 s | 21.413 | 21.413 ✅ |
| 30 Hz | 0.0333 s | 2.00 s | 30.03 | 30.030 ✅ |
| 20 Hz | 0.05 s | 2.00 s | 20.000 | 20.000 ✅ |

一次快 tick 会把 `observed` 拉回、窗口自动缩回 2 s（自愈）；阶段切换时 `_reset_tick_pace()` 清零 `observed`，慢预览不会把 run 的窗口撑大。

## 实现方按验收意见补做的修正

1. **事件语义**：`kind` 由 `preview_fallback` 改名 `preview_shortfall`，文案由「改为按实测速率运行」改为「**未降频**，按实测速率运行」——旧文案说「改为」，而实际上什么都没改，会误导 `events.json` / `config.json` 的下游读者。C++ 侧不过滤事件 kind（已核查 `Source/TestPlatform` 全文 0 处引用），改名无功能影响；`docs/architecture.md` 的事件清单同步更新。
2. **stderr 过滤器健壮性**：`_pump_stderr` 的 `os.write` 原来没有异常保护——若原 stderr 被关闭，线程静默死亡后 fd 2 仍指向管道，管道缓冲写满将使**进程此后每次写 stderr 永久阻塞**。现在写失败会恢复 fd 2 并停止过滤。
3. **陈旧注释**：多处仍在描述 0.5 Hz 地板（`session_runner.py` 的路线刷新寿命、run 前清 stamps、窗口说明、保留样本注释、`_degrade_rate` 注释）与历史证据的相对路径（改为仓库根可解析的 `CarlaUnreal/acceptance/…`）。

## 修正后的复验（第二轮独立验收，verdict: PASS）

上述 3 处修正是**在**第一轮独立验收之后做的，因此由同一验收 agent 追加了一轮复核（只复核这 4 项，不重复第一轮取证）：

- **全量后端测试**：Ran 265 tests … OK（较上一轮 +1 条新测试）。
- **新测试的反证效力**：在无 os.write 保护的旧版 _pump_stderr 上，该测试会失败（写失败后 fd 2 仍指向无人读取的管道）。
- **preview_shortfall 改名**：全仓库 preview_fallback 的残留只出现在**历史证据与历史导出数据**里（acceptance/20261201T184315Z-*/e-events.json 等），不是活代码；C++ 侧全文 0 处引用该 kind。
- **失败恢复路径实测**（本机 Windows）：写端关闭后 fd 2 立刻 EOF（管道写端引用归零，不会被重新接上），恢复后的 fd 2 落在原目标上 → 不会再出现「管道写满 → 进程永久阻塞」。
- **实机（最终代码 pid 35672，会话 20261206-160634-ae4d0a）**：target=30 | measured=20.2–20.5 | interval≈0.049 s | fixed_delta=0.03333 | preview_degraded=False；日志 8 个标记全部 0 命中。
- **事件流**：本次未产生 shortfall 事件（看门狗阈值 2.5× 预算，本机 49 ms/tick 未达 83.3 ms）；一旦触发，kind 为 preview_shortfall、文案含「未降频」（进程内实验确认）。

## 已知副作用与遗留（不阻塞）

- **面板同步芯片会显示黄色**：`STestPlatformUI.cpp:3844-3852` 在实测与目标相差 >5% 时把 `同步模式 · 21.4 Hz（目标 30 Hz）` 染成警告色。改动前（目标 0.5、实测 0.5）两者相等不会告警，现在会常亮。这**属实且有信息量**（仿真只跑到 0.71× 实时），但属于 UI 表现 —— 按用户决定「原生面板这屏先不动」，本轮**未改**。
- **后端与编辑器抢 CPU**：第一轮列为「中」风险，第二轮验收 agent 实测后降级为「低」——预览期后端进程只占**单核 7.5%**（10 s 采样 cpu_seconds_delta=0.75），约 92% 的时间阻塞在 world.tick() 等模拟器。也就是说 tick 速率的上限由**模拟器一 tick 的成本**决定，不是后端在烧 CPU 抢核。残余项：满交通 / 大地图下单 tick 成本上升，后端占用随之上升，但那部分工作量本来就是仿真必须做的，与旧设计相比并不新增。
- **仿真时间不再与墙钟 1:1**：预览阶段 21.4 Hz × 0.0333 s ≈ 0.71× 实时（12 s 墙钟推进 8.567 s 仿真时间）。旧行为更极端（0.5 Hz ≈ 1.7%）。
- **看门狗阈值仍为 2.5× 预算（功能债，建议排期）**：阈值 = 1/30 × 2.5 = 83.3 ms/tick，即**只有慢到 12 Hz 以下**才会产生 shortfall 事件；20–21 Hz 的主机上「跟不上 30 Hz 目标」永远不进入事件流，preview_degraded 恒为 false。该事实已由 measured_tick_hz + target_tick_hz 在 API 与面板芯片上如实呈现（芯片显示「同步模式 · 20.3 Hz（目标 30 Hz）」），用户侧无盲区，缺口只在事件记录/导出这一层。
  最小可行方案（纯增量、不动节奏）：在 _note_tick_pace() 或 status() 里加一条与节奏解耦的判定——measured_tick_hz < 0.8 × target_tick_hz 连续 ≥5 个测量窗口时，追加一次性事件 preview_shortfall（文案「实测 X Hz 低于目标 Y Hz，未降频」）并置 preview_degraded=True；**绝不可改回任何「降 preview 节奏」的逻辑**。实施时建议同时把 preview_degraded 改成由 shortfall 规则驱动，避免同名不同义。
- **一处环境性 flaky**（与本改动无因果关系）：`test_shared_client_recovery.test_stale_probe_is_refreshed_off_the_request_thread` 依赖被多个模块改写的模块级全局 `_shared_probe`；首轮全量跑失败，后两轮全绿，单跑/模块内均绿；用 HEAD 旧版覆盖副本重跑同样不失败。建议改成 per-test fixture。
- **uvicorn 访问日志仍在**（`INFO: 127.0.0.1:… - "GET /sessions/current HTTP/1.1" 200 OK`）：那是面板每 0.2 s 轮询的正常访问日志，与本次要消的异常噪音无关；若连这个也不要，把 `run.py` 的 `log_level="info"` 改成 `"warning"` 即可。

## 判定

用户要的「终端里不要有这些」与「降频不再饿死渲染」两条均以独立数据达成：目标保持 30 Hz、实测 21.4 Hz、观察者同口径 21.417 Hz（历史同口径为 0.500 Hz），终端噪音计数 0/0 且正常日志与真实错误未被误吞；run 阶段的降频行为未改。整体判 **PASS**。
