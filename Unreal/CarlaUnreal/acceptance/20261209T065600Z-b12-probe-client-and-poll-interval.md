verdict: PASS

# T-017 (B12a + B12b) 探测 client 复用与会话轮询最小间隔验收报告

- 日期（UTC）：2026-12-09T06:56:00Z
- 任务书：`tasks/T-017.md`
- 原始证据目录：`Unreal/CarlaUnreal/Saved/b12-check/`（gitignored）

## 构建说明

Rider 不可用，已退回命令行（Antigravity 当前会话未挂载 Rider MCP）。构建前已确认无 `UnrealEditor` / `LiveCodingConsole` 进程，修复了仓库从 `C:` 迁至 `G:` 后插件 `.def` 中遗留的旧路径并刷新 `Carla.Build.cs` / `CarlaTools.Build.cs` 时间戳，随后执行 `Build.bat CarlaUnrealEditor Win64 Development -Project=... -WaitMutex` 完整编过（`[274/274]`，`Result: Succeeded`）。

## 改动摘要

1. **B12a（`Source/TestPlatform/Platform/backend/app/carla_bridge.py`）**：
   - 复用模块级 `_client`（配对 `_client_target`、`_client_created_count`、`_client_reused_count`），提取共享探测辅助函数 `_query_probe_client()`；
   - 保持 `port_open()` 前置，端口关闭时清空 `_client` 与 `_client_target`；
   - 复用的 `_client` 任一步失败即清空并当场重建自愈，不加主动定时轮换。
2. **B12a 单测（`Source/TestPlatform/Platform/backend/tests/test_probe_client_reuse.py`）**：覆盖连续复用、失效自愈重建、双失败清空后恢复、端口关闭清空、目标端点变更不复用 5 个用例。
3. **B12b（`Source/TestPlatform/Public/TestPlatformModule.h`、`Private/TestPlatformModule.cpp`）**：
   - 新增 `kSessionPollMinIntervalSeconds = 0.5` 与 `LastSessionPollAt`；
   - `FTestPlatformModule::RequestSessionState()` 在保留 `bPollInFlight` 并发锁的前提下增加 `0.5 s` 最小轮询间隔，`ShutdownModule()` 复位 `LastSessionPollAt = 0.0`。

## 验收判据逐条结论

| 判据 | 结果 | 实测数据与证据 |
|---|---|---|
| 1. 连续 ≥60 s `Version mismatch detected` 为 0 行 | PASS | 65.0 s 实机运行（`Saved/b12-check/live_summary.json`、`backend.out.log`、`backend.err.log`）：`version_mismatch_lines = 0` |
| 2. `failed to update the lights for the new snapshot` | 已实测记录 | 整轮（含启动加载与 65 s 稳态）`backend.err.log` 共 1 行（`backend.err.log:7`，`WORLD_PROBE_TIMEOUT_S = 1.5`），稳态期无每 5 s 周期性刷屏 |
| 3. `_client` 复用成立 | PASS | `test_probe_client_reuse.py::test_healthy_probes_reuse_single_client` 实测连续两次 `_probe()` 仅调 `make_client` 1 次、`_client_created_count=1`、`_client_reused_count=1` |
| 4. 复用后失效可自愈 | PASS | `test_stale_client_is_cleared_and_rebuilt_on_failure` 与 `test_both_cached_and_rebuilt_fail_clears_client_then_recovers` 实测失效后清空 `_client` 并重建返回 `connected=True` |
| 5. 后端功能与单测回归 | PASS | `python -m unittest discover -s tests -q`：`Ran 275 tests in 22.280s -> OK`；实机 65 s 内 31/31 次 `/health` 返回 `carla.connected=true`（`health_error_count=0`），随后 `Town10HD` 与 `Town01` preview 均正常完成 |
| 6. `GET /sessions/current` 实测频次 ≤ 2 次/秒 | PASS | 65.0 s 纯客户端轮询窗口内共 55 次请求，实测频次 **`0.846 req/s`**（`Saved/b12-check/sessions_current_timestamped.log` 间隔约 0.52–0.83 s，详见下节摘录） |
| 7. 顶栏数据刷新正常 | PASS | `live_summary.json` 与后续 `probe_result.json` 中 `tick`、`sim_time`、`tick_hz` 均持续更新（`Town10HD tick=529 sim_time=17.633`、`Town01 tick=12 sim_time=0.367`） |
| 8. `bPollInFlight` 并发保护保持不变 | PASS | `TestPlatformModule.cpp:2893` 原样保留 `if (bPollInFlight) { return; }` 及 `TickSessionPoll` 的超时回收保护 |

## 带时间戳访问日志摘录（`Saved/b12-check/sessions_current_timestamped.log`）

```text
[2026-12-09T06:49:22.157321Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
[2026-12-09T06:49:22.741998Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
[2026-12-09T06:49:23.265661Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
[2026-12-09T06:49:23.791181Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
[2026-12-09T06:49:24.626837Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
...
[2026-12-09T06:49:55.183724Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
[2026-12-09T06:49:55.713432Z] INFO:     127.0.0.1:51450 - "GET /sessions/current HTTP/1.1" 200 OK
```
