verdict: NOT_REPRODUCED

# T-018 (B5) 同进程第二次 load_world 挂死复现探针报告

- 日期（UTC）：2026-12-09T07:00:00Z
- 任务书：`tasks/T-018.md`
- 原始证据目录：`Unreal/CarlaUnreal/Saved/b5-probe/`（gitignored）
- 结论：**在两轮 `-game` 实机探测中均未复现 B5 挂死**；同进程连续 `load_world`（含 `Town10HD -> Town01` 跨地图切换）正常完成，编辑器窗口 `Responding: True`，`/health` 保持 `connected: true`，不改产品代码。

## 运行形态与命令行

两轮探针均使用 `run-editor-lowquality.ps1` 的 `-game` 模式（该模式下**不启动** Unreal MCP server）：

```text
"G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe" "G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" -game -windowed -ResX=1280 -ResY=720 -nosound -nologtimes -TestPlatformBackend=http://127.0.0.1:8765 "-ExecCmds=sg.ViewDistanceQuality 0,...,r.ScreenPercentage 70,t.MaxFPS 30"
```

## 已试路径与实测结果

### 第一轮（`Saved/b5-probe/probe_result.json`、`editor_log_tail.txt`）

1. **初始进场加载 `Town10HD`**：会话 `20261209-144832-1563d0`，`state: preview`，`load_timing.elapsed_s = 55.16 s`。
2. **同进程第二次加载（`Town10HD` 重载）**：`POST /sessions/preview_map {"map":"Town10HD"}` → `HTTP 200`，会话 `20261209-144955-865b8c`，`load_timing.elapsed_s = 0.39 s`，`settled.elapsed_s = 1.03 s`，`state: preview`，`health_after.connected = true`。
3. **同进程第三次加载（跨地图 `Town10HD -> Town01`）**：`POST /sessions/preview_map {"map":"Town01"}` → `HTTP 200`，会话 `20261209-144957-78a7b4`，`load_timing.elapsed_s = 25.73 s`（编辑器日志 `LogLoad: Took 20.625786 seconds to LoadMap(/Game/Carla/Maps/Town01_Opt)`、`LogCarlaServer: New episode 'Town01_Opt' started`），`settled.elapsed_s = 26.36 s`，`state: preview`，`health_after.connected = true`，进程 `UnrealEditor (pid 30612) Responding = True`。
4. 尝试加载 `Town04`：`HTTP 400`（`未知地图 'Town04'；可选地图：Town01、Town10HD`；当前检出仅含 `Town01` 与 `Town10HD` 两张图）。

### 第二轮（`Saved/b5-probe/probe_result2.json`、`editor_log_tail2.txt`）

1. **初始进场加载 `Town10HD`**：会话 `20261209-145413-3e8131`，`load_timing.elapsed_s = 50.94 s`，`state: preview`（在加载第 15 s 时首次 `POST /sessions/preview_map {"map":"Town01"}` 被后端并发锁正常拒绝：`HTTP 409 正在加载地图 Town10HD（已 15 秒），请稍候再切换地图`）。
2. **同进程第二次加载 `Town10HD`**：`POST /sessions/preview_map {"map":"Town10HD"}` → `HTTP 200`，会话 `20261209-145504-70a81a`，`load_timing.elapsed_s = 1.84 s`，`settled.elapsed_s = 2.03 s`，`state: preview`，`health_after.connected = true`，进程 `UnrealEditor (pid 14816) Responding = True`。

## 与既有修复项的区分

- 非 B2（`session_runner._wait_for_map_ready`）：`Town01` 航点 18/18 全部解析成功，未返回空计划；
- 非 B11 / B12：`/health` 与 `/sessions/current` 在两次切图后均及时应答且未出现 30000 ms 客户端超时；
- 本轮未修改任何产品代码（仅落盘 `Saved/b5-probe/` 证据与本报告）。

## 遗留说明

- 本轮覆盖了 `-game` 形态下的同进程重入与跨地图 `Town10HD -> Town01` 切换（且 `L_HoloConfigUi -> Town10HD_Opt -> Town01_Opt` 均未卡死）；**真编辑器 + PIE** 形态下的二次 `load_world` 未在本轮覆盖，若日后在编辑器 PIE 中再次出现 30000 ms 超时，建议补充「真编辑器 PIE 内两次 `load_world`」对比测试。
