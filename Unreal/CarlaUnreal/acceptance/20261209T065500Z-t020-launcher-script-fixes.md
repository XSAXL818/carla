verdict: PASS

# T-020 启动器三处缺陷修复验证报告

- 日期（UTC）：2026-12-09T06:55:00Z
- 任务书：`tasks/T-020.md`
- 目标脚本：`Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1`
- 原始证据目录：`Unreal/CarlaUnreal/Saved/t020-launcher/`（gitignored）

## 改动摘要

1. **PS 5.1 解析修复（B15）**：保留全部中文注释，将 `run-editor-lowquality.ps1` 保存为 **UTF-8 with BOM**（首 3 字节 `EF BB BF`），并在文件头注释写明团队约定统一用 `pwsh -NoProfile -ExecutionPolicy Bypass -File ...`。
2. **真编辑器模式（B17）**：新增 `[Alias('RealEditor', 'NoGame')][switch]$EditorMode` 与 `[int]$McpPort = 6256`。默认仍保持 `-game` 模式（向后兼容），在 `-game` 模式启动注释与控制台均明示「`-game mode does not start the Unreal MCP server (use -EditorMode for MCP on port 6256)`」。`-EditorMode` 下不传 `-game`、不传 `-TestPlatformBackend=...`、不自启后端，保留低画质 cvars（加整串引号 `"-ExecCmds=..."`）、专用 `-ABSLOG` 及 `SW_RESTORE` + `WINDOWCHECK` 窗口夹紧定位。
3. **6256 端口属主自检（B14）**：`-EditorMode` 启动后读取专用日志与 `Get-NetTCPConnection -LocalPort $McpPort -State Listen`，若出现 `HttpListener unable to bind` 或监听属主 `OwningProcess -ne $editor.Id`，打印占用方 PID/进程名并终止本次所起编辑器以退出码 `4` 退出；若日志含 `Created new HttpListener` 且属主一致，输出 `MCPCHECK port=6256 owner=<pid> process=UnrealEditor status=ok`。
4. **自启后端跟踪与 `-Cleanup`**：`-game` 模式自启 `run.py` 时记录 `launcher-backend.pid` 并打印 `auto-started backend pid=<pid>`；新增 `-Cleanup` 一并停止 `UnrealEditor` / `UnrealEditor-Cmd` / `LiveCodingConsole` / `CarlaUnreal` 与自启的 `run.py` 后端进程，并回显 `6256 / 8765 / 2000` 端口状态。

## 验收判据逐条结论

| 判据 | 结果 | 实测证据 |
|---|---|---|
| 1. PS 5.1 `[Parser]::ParseFile` errors=0 | PASS | `Saved/t020-launcher/parse_check.txt`：`BOM=239 187 191 PS51_ERR=0 PWSH_ERR=0` |
| 2. pwsh 7 解析 + `-ResolveOnly` | PASS | `pwsh` 下 `PWSH_ERR=0`；`-ResolveOnly` 与 `-EditorMode -ResolveOnly` 均输出 `MAPRESOLVE` / `WINDOWRESOLVE` / `MODERESOLVE` |
| 3. `-game` 模式不回归且明示不起 MCP | PASS | `Saved/t020-launcher/game_launch.txt`：命令行含 `-game`、`note: -game mode does not start the Unreal MCP server (use -EditorMode for MCP on port 6256)`、`UI is up (pid 21660); session state: preview_loading map: Town10HD` |
| 4. 真编辑器形态 + 6256 监听 + 四步 MCP 握手 + 工具调用 | PASS | `Saved/t020-launcher/free_6256_launch.txt`：命令行无 `-game`、`LocalPort 6256 Listen OwningProcess 25856`、`Saved/Logs/editor-launch-20261209-143911.log` 含 `Created new HttpListener on 127.0.0.1:6256`；`Saved/t020-launcher/mcp_handshake.txt`：`GET /mcp -> 405`、`initialize -> 200 + Mcp-Session-Id`、`notifications/initialized -> 202`、`tools/list -> [list_toolsets, describe_toolset, call_tool]`、`list_toolsets -> 200`、`describe_toolset(EditorToolset.EditorAppToolset) -> 200`、`call_tool(toolset_name="EditorToolset.EditorAppToolset", tool_name="GetCameraTransform") -> 200`（`HANDSHAKE_EXIT=0`） |
| 5. 窗口夹紧与 `WINDOWCHECK inside=True` | PASS | `-EditorMode` 下经 `SW_RESTORE` 解除最大化：`WINDOWCHECK monitor=DISPLAY2 work=L0 T0 R1920 B1032 rect=L=0 T=0 R=1296 B=759 (1296x759) inside=True` |
| 6. 仍走低画质启动器路径 | PASS | 命令行实测包含 `"-ExecCmds=sg.ViewDistanceQuality 0,...,r.ScreenPercentage 70,t.MaxFPS 30"`，未加 `-HighQuality` |
| 7. 只改 `/Platform/tools/**` 脚本 | PASS | T-020 仅修改 `Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1` |
| 8. 收尾清理含自启后端 | PASS | `game_launch.txt` 记录 `auto-started backend pid=40824 on http://127.0.0.1:8765`；`game_cleanup.txt` 输出 `CLEANUP ue_stopped=[LiveCodingConsole:4768,UnrealEditor:21660] backend_stopped=[pid=40824 (from pidfile)] remaining_ue=0 remaining_run_py=0` 与 `PORTCHECK port=6256/8765/2000 state=FREE` |
| 9. 6256 归属自检（空闲通过 / 占用非零退出） | PASS | 占用：`hold_6256.py`（pid 35560）占 6256 时 `occupied_6256.txt` 输出 `MCPCHECK failed: port 6256 bind failed in editor pid 10188; port 6256 is occupied by pid=35560 (python)`，`EXIT_CODE=4`；空闲：`free_6256_launch.txt` 输出 `MCPCHECK port=6256 owner=25856 process=UnrealEditor status=ok`，`EXIT_CODE=0` |
