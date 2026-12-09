# 交接说明（给下一个接手本项目的 agent / IDE）

- 交接时间: 2026-12-09 13:40 +0800
- 交接人: 本机 MCode 会话（MiniMax Code / MiniMax-M4）
- 读者: 用户接下来要用 Google Antigravity 开发一段时间，接手的是另一个 agent / IDE；本会话上下文不会跟过去，以下自洽。
- 背景: 12-09 上午做完了座舱动效、启动默认最低画质、终端 profile 改指 G 盘；11:00 后用户改口「画质就是默认的就行，现在特别糊」；随后用户自己删掉了 C 盘旧副本。

---

## 0. 最要紧的三件事

1. **工作树 50 项改动全部未提交、未推送，而且现在没有任何备份。**
   - C 盘旧副本 `C:\GameProject\CarlaUE5\carla` 已被用户删除（12-09 中午），它那份 zip 备份也没留下（E 盘、C 盘都没找到 `CarlaUE5.zip`）。
   - G 盘 `dev` 与 `origin/dev` 齐平（0/0），HEAD `cbb33ec03`。这 50 项只存在于这台机器的 G 盘工作树里。
   - **提交 / 推送必须用户明确授权**，本会话从未获授权，一次都没做过。

2. **画质：用户 11:00 明确改口 —— 「画质就是默认的就行，现在特别糊」。**
   - 我做的 PIE 自动最低画质钩子（`Unreal/CarlaUnreal/Content/Python/init_unreal.py`）已删除（进回收站）。注意：如果某个编辑器进程是在钩子存在期间启动的，那个进程里回调还挂着，再按 Play 仍会被套最低画质，**重启编辑器即解除**。
   - **启动器默认仍是最低画质，我按「别改了」没动**：`run-holo-cockpit.ps1` 默认走最低清单（`-HighQuality` 才是退出）；终端 profile「CARLA 测试平台（编辑器·低画质）」跑 `-Client editor -Screen 50`；`run-editor-lowquality.ps1` 名字即低画质。**要不要改回引擎默认，用户还没发话 —— 这是接手后该问的第一件事。**

3. **「发行版」profile 现在起不来。**
   - G 盘 `Unreal/CarlaUnreal/Binaries/Win64` 只有编辑器模块（`UnrealEditor-*.dll`），**没有 `CarlaUnreal-Win64-Shipping.exe`** —— 它原先只存在于已删除的 C 盘副本。
   - `run-platform.ps1 -Client package` 会找不到 clientExe。要跑发行版得先重编 shipping。

---

## 1. 项目与仓库

| 项 | 值 |
|---|---|
| 仓库根 | `G:\Epic\UEProject\CarlaUE5\carla` |
| UE 工程 | `Unreal/CarlaUnreal/CarlaUnreal.uproject` |
| 引擎 | `G:\Epic\EpicApps\UE_5.8_Carla`（UE 5.8 CARLA fork；不是 git 仓库，查不到引擎侧改动） |
| Python | `C:\SoftWare\MiniConda\envs\chat_carla\python.exe` |
| 分支 / HEAD | `dev` / `cbb33ec03 fix(holo): 卡片标题统一走同一个入口，中栏重新配比` |
| 同步 | 与 `origin/dev` 一致（0 未推送） |
| 远端 | `https://github.com/XSAXL818/carla.git` |
| 旧副本 | `C:\GameProject\CarlaUE5\carla` **已删除**（12-09）；`C:\GameProject` 只剩 `games101`、`Rouge` |
| 平台 | win32，pwsh 7.7.1 |

**先读这三份**：`Docs/UE-PLAYBOOK.md`（历代踩坑，12-09 又追加三条）→ `Docs/DELIVERY-GATE.md`（提交闸门）→ 上一篇交接 `Docs/HANDOFF-2026-12-07-minimax-bot.md`（MCP 端口 6256 的裁决、座舱窗口锁 1600×900 等；那篇里的 HEAD 已过时）。

仓库根 `AGENTS.md` 说明：`Skills/` 下有 64 个 CARLA 流程 skill，是构建 / 打包 / 导入 / 跑服务器等任务的权威流程；`.mcp.json` 注册了 `unreal-mcp`（`http://localhost:6256/mcp`），**只在完整编辑器打开时可用**（`-game` 和打包构建里没有）。

---

## 2. 怎么跑

```powershell
# 座舱（1920×1080 设计空间，窗口锁 1600×900）
pwsh -NoProfile -ExecutionPolicy Bypass -File '…\Platform\tools\run-holo-cockpit.ps1' -ResX 1600 [-KillExisting] [-ShowFps] [-Screen 100] [-HighQuality]

# 编辑器 + 后端（终端 profile 用的就是这条，带 -Screen 50）
pwsh -NoProfile -ExecutionPolicy Bypass -File '…\Platform\tools\run-platform.ps1' -Client editor -ResX 1600 -ResY 900 -Screen 50

# 只起后端 / 只解析路径不启动
pwsh -NoProfile -ExecutionPolicy Bypass -File '…\Platform\tools\run-platform.ps1' -NoClient
pwsh -NoProfile -ExecutionPolicy Bypass -File '…\Platform\tools\run-platform.ps1' -Check

# 交付闸门（cwd 必须在仓库根）
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' -m pytest 'Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\tests\test_delivery_gate.py' -q   # 12-09 实测 18 passed
```

Windows Terminal 两个 profile（「CARLA 测试平台（发行版）」、「CARLA 测试平台（编辑器·低画质）」）已改指 G 盘。片段在 `%LOCALAPPDATA%\Microsoft\Windows Terminal\Fragments\carla-testplatform\carla-testplatform.json`，由 `tools/install-terminal-profile.ps1` 从仓库模板安装。**Terminal 只在启动时读片段，改了要完全关掉所有窗口再开。**

---

## 3. 代码结构要点

- 座舱 = 1920×1080 设计空间 + `SScaleBox` 等比缩放；几何常量在生成的 `Source/TestPlatform/Private/TestPlatformHoloGeometry.h`。**改版式要改 `tools/holo/gen_textures.py` 再重新生成并刷资产**，不要手改生成物。
- 宿主 `Source/TestPlatform/Public|Private/TestPlatformHoloHost.h/.cpp`；自绘控件 `SHoloCardGlow`（呼吸发光）、`SHoloVehicleSlot`（悬停洗色 + 选中框呼吸）、`SHoloTabArt`（页签底纹 / 边框淡入淡出）、`SHoloSelectionFrame`（选中框淡入淡出），都实现 `IHoloAnimated::AnimateHolo(float)`。宿主 `Tick()` 推进 `HoloClockSeconds` / `HoloBreath()`，并写诊断日志 `cockpit: anim t=… breath=… scale=… underline=… badge=… wash=… flight=N`（静止 1 Hz，有东西在动 10 Hz）。
- **动效只允许动 overlay 层与渲染变换，不动布局**（动布局会让点击热区错位）。
- 画质清单唯一副本：`tools/lib/quality.ps1` 的 `Get-PlatformQualityCmds -Screen N [-ShowFps] [-CapFps]`（18 条：全部 `sg.*` 0、Lumen GI / 反射方法 0、虚拟阴影关、无 AA / SSR / AO / Bloom / MotionBlur / DOF，外加 `r.ScreenPercentage N`）。三个启动脚本都 dot-source 它。**它现在是未跟踪新文件。**
- 便于定位的几何：`VehicleSlots[0]={438,765,123.38,67}`、`VehicleSlots[1]={565.38,777.73,123.38,67}`；地图卡 `ListX=24 / ListY=108`（Town01 卡约 y 372..627）。
- 实机点击取证工具（gitignored）：`Saved/holo/winshot.ps1 -TargetPid <pid> -Out <abs>.png`、`Saved/holo/_click_fg.ps1 -TargetPid <pid> -Dx <designX> -Dy <designY>`（**必须用带前台切换的这份**，否则点击落到后端窗口）；设计→屏幕 `sx=8+dx*scale, sy=31+dy*scale, scale=min(cw/1920, ch/1080)`。

---

## 4. 硬约束（都是踩过坑换来的）

1. **提交 / 推送必须用户明确授权。** 本会话一次都没做过。
2. **删除一律走回收站脚本**：`& 'C:\Users\LoongTory\.minimax\bin\mavis-trash-8a807ea6268a.cmd' <绝对路径>`。这是本机 MCode 装的脚本，换 IDE 后可能不存在，那就按用户要求用系统回收站。超大目录可能因回收站配额失败，失败就如实报告、别硬删。
3. **路径按脚本自身位置推导（`$PSScriptRoot`），不写死盘符** —— 仓库 12-09 刚从 C 盘搬到 G 盘，写死的全废了。
4. **编译前必须关 `UnrealEditor` + `LiveCodingConsole`**；**刷资产前必须停座舱**（uasset 被锁时 WBP 会静默存不下来：`saved_wbp: False` 而 `errors` 仍空）。
5. **禁止对 `Content/Carla/**` 做 `save_current_level`**；证据放 gitignored 的 `Saved/`。
6. **历史证据不批量改写路径**：`acceptance/*`、`Docs/WORKLOG.md` 是「当时发生了什么」的记录。注意 G 盘 `acceptance/**` 与 `Source/TestPlatform/acceptance/**` 下有若干取证脚本写死了 C 盘路径（如 `stop-outage-evidence/launch.ps1`、`d2d3d1-verify/verify.ps1`），正常不会执行，要再跑得先改路径。
7. **140 条文本是 UMG 索引契约**：不能删、不能插队，只能改内容或打 hidden，新增只能末尾追加；UE 5.8 的 Python 无法在 WBP 里新建 TextBlock。
8. **颜色**：sRGB 十六进制直接塞进 `FLinearColor` 会亮一档，必须走 `Srgb()`；1px 宽的盒子在 0.5 像素起点会被舍成零宽，边框用 `MakeLines` 画。
9. **`-ExecCmds` 必须整体作为一个带引号参数传给引擎**，否则只有第一个 cvar 生效（验证方法：读日志 `LogInit: Command Line:` 的**原始字节**）。
10. **动效 / 状态的判据用数值日志，不要用整帧像素差分** —— 3D 视口是实时场景，像素差分会被飘云淹没（实测「静止」区差 0.33 反而大于选中卡区 0.074）。
11. **同一时刻只允许一个编辑器进程**（单实例）。另开一个会互相阻塞（曾因此卡 45 分钟）。
12. **用完的工具要关掉**（座舱 / LiveCodingConsole 等）；**用户自己的编辑器进程不要动**。

---

## 5. 已知坑（别重试）

- `TSharedRef` 没有 `AsShared()`；`StaticCastSharedPtr` 只吃 `TSharedPtr` → 先 `TSharedPtr<Base>(TSharedRef<Derived>)` 再上转。
- Slate 控件的 render opacity **默认是 1**：把状态搬进数组时，必须在控件登记时同步 `SetRenderOpacity(Current)`（否则八张车的徽章会同时亮着）。
- PowerShell 控制台回显长命令行会出现**假乱码**；读引擎日志要用原始字节（`Get-Content -Raw -Encoding UTF8` 或 Python `open(...,'rb')`）。
- JSON 里的路径是转义形式（`C:\\GameProject\\...`），单反斜杠匹配不到。
- 内联 `python -c` 会被转义吃掉 → 写成 `.py` 文件再跑；raw string 不能以反斜杠结尾。
- 后端会被座舱自动拉起，停掉后会自己重启；8765 上换 pid 是正常的。
- `stat fps` / `stat unit` 经 `-ExecCmds` 启动时**不会**出现覆盖层；要看帧率用脚本的 `-ShowFps` 单独跑一次。
- 工具输出被截断时按续读提示继续（`call glob again with offset=60` 之类），不要当成「没有更多」。
- 安全策略会拦「先 `Set-Location` 再写文件」→ 用 `git -C <绝对路径>` + 绝对路径。

---

## 6. 12-09 这一轮做了什么（哪些是已验证的）

| 事项 | 状态 | 证据 |
|---|---|---|
| 座舱动效：呼吸发光 / 淡入淡出 / 缩放过渡 | 已实机验证（数值日志） | `Saved/holo/anim4-hover-lincoln.png`、`anim5-badges-fixed.png`、`anim6-town01-selected.png`、`anim7-1280x720.png` |
| 修两个真 bug：八张车徽章同时亮；像素差分判据失效 | 已修 | 同上 + `Docs/UE-PLAYBOOK.md` 追加三条 |
| 画质清单收成单一来源 + 座舱默认最低画质 | 已实现并验证，**但与用户 11:00 后的意愿冲突**（见 §0.2） | `Saved/holo/lowq1-cockpit-1600.png`、`lowq2-cockpit-fps-1600.png`、`lowq3-screen100-1600.png`；Screen 70 vs 100 差异像素 199,400 中 95% 落在 3D 带内，UI 控制区边缘能量比 1.000 |
| 终端 profile 改指 G 盘 | 已装 + G 侧 `run-platform.ps1 -Check` 干跑通过 | 片段文件内容已核 |
| PIE 自动最低画质钩子 | **已删除**（用户嫌糊） | 文件进回收站；`Content/Python/` 现为空目录 |
| C 盘旧副本 | **用户已自行删除**；zip 备份未找到 | `Test-Path 'C:\GameProject\CarlaUE5\carla'` → False；C 空闲 233.9 GB |

**没有实测的部分**（接手时别当成已验证）：PIE 在最低画质下到底能跑多少帧（编辑器单实例，没法另开一个测）；发行版 / shipping 路径（缺二进制）。

---

## 7. 待决事项（按优先级）

1. **画质默认要不要改回引擎默认？** 用户 11:00 说「画质就是默认的就行」，但我按「别改了」没动启动器。要改的话涉及：`run-holo-cockpit.ps1`（默认最低 → 默认引擎画质，最低画质变成显式开关）、终端 profile 的 `-Screen 50`、`run-editor-lowquality.ps1`。**先问用户，别自己决定。**
2. **`Docs/LOW-QUALITY-LAUNCH.md` 里「PIE：按 Play 也是最低画质」一节已经失效**（钩子已删），需要删掉或改写；同一文件里「座舱默认最低画质」一节是否还成立，取决于第 1 条。
3. **50 项未提交改动 + 2 个未跟踪文件，当前零备份。** 是否提交 / 推送需用户授权。这是删掉 C 盘副本之后唯一的风险点。
4. **发行版起不来**（缺 shipping exe），要跑 `-Client package` 得先重编。
5. **Rider MCP 与 unreal-mcp 在本会话末段都掉线。** 要编译时：优先 Rider（`build_solution_start` → `build_solution_state`）；Rider 不可用才退回命令行 `Build.bat`，并且**必须在回报里逐字写明「Rider 不可用，已退回命令行」**并附失败原因行。
6. `Unreal/CarlaUnreal/Content/Python/` 是钩子删除后的空目录，可删可留。

---

## 8. 交接时刻的机器状态（2026-12-09 13:35）

- `UnrealEditor` / `LiveCodingConsole` **都没在跑**（用户已关编辑器）；座舱也没在跑。
- 后端 python 与若干 node（MCP / agent 工具）还在跑。
- 磁盘空闲：C 233.9 GB、D 222.2 GB、E 361.4 GB、G 113.4 GB。
- Bandizip 已退出，没有正在进行的压缩。

---

## 9. 给接手者的建议动作

1. 先读 `AGENTS.md`、`Docs/UE-PLAYBOOK.md`、`Docs/DELIVERY-GATE.md`，再看本篇。
2. **动手前先问用户两件事**：画质默认是否回退到引擎默认；这 50 项是否现在提交 / 推送。
3. **不要替用户删除、提交、推送。** 本会话因此被用户两次纠正（一次是「我又没让你删」，一次是「你还是别改了」）。
4. 编译 / 刷资产 / 起座舱的先后顺序按 §4 的第 4、11 条走。

---

## 10. 文件索引（相对仓库根）

| 用途 | 路径 |
|---|---|
| 座舱宿主 C++ | `Unreal/CarlaUnreal/Source/TestPlatform/Public|Private/TestPlatformHoloHost.h/.cpp` |
| 座舱几何（生成物） | `Unreal/CarlaUnreal/Source/TestPlatform/Private/TestPlatformHoloGeometry.h` |
| 美术生成 / 版式 | `…/Platform/tools/holo/gen_textures.py`、`holo/layout_v2.json` |
| 启动器 | `…/Platform/tools/run-holo-cockpit.ps1`、`run-platform.ps1`、`run-editor-lowquality.ps1` |
| 画质清单（唯一副本，未跟踪） | `…/Platform/tools/lib/quality.ps1` |
| 路径解析 | `…/Platform/tools/lib/resolve-config.ps1` |
| 交付闸门测试 | `…/Platform/tools/tests/test_delivery_gate.py` |
| 终端 profile 安装器 / 模板 | `…/Platform/tools/install-terminal-profile.ps1`、`tools/windows-terminal/carla-testplatform/carla-testplatform.json` |
| 低画质 / PIE 说明（部分已失效） | `Unreal/CarlaUnreal/Docs/LOW-QUALITY-LAUNCH.md` |
| 经验库 | `Unreal/CarlaUnreal/Docs/UE-PLAYBOOK.md` |
| 提交闸门说明 | `Unreal/CarlaUnreal/Docs/DELIVERY-GATE.md` |
| 上一篇交接 | `Unreal/CarlaUnreal/Docs/HANDOFF-2026-12-07-minimax-bot.md` |
| 验收报告 | `Unreal/CarlaUnreal/acceptance/`（含 `20261208T075000Z-holo-terminology.md`） |
| 取证截图（不进 git） | `Unreal/CarlaUnreal/Saved/holo/` |

---

## 附：工作树 50 项改动清单（48 改 + 2 新）

**Modified**

- 配置：`Unreal/CarlaUnreal/Config/DefaultEngine.ini`（**本会话没动过它**，来源未确认，接手时先 diff 一眼）
- 座舱资产：`Content/TestPlatform/UI/Holo/**` —— `T_MapCardActive`、`T_MapCardIdle`、`T_Map_Town01`、`T_Map_Town04`、`T_Map_Town07`、`T_Map_Town10HD`、`T_HoloBg`、`T_HoloHeader`、`T_HoloLeft`、`T_HoloPedestal`、`T_HoloRight04`、`T_HoloRight05`、`T_HoloRight06`、`T_HoloViewport`、`T_HoloWeather`、八张 `T_Veh_*`、`WBP_CarlaHoloCockpit`
- 源码：`Source/TestPlatform/Public|Private/TestPlatformHoloHost.h/.cpp`、`Private/TestPlatformHoloGeometry.h`
- 工具：`…/Platform/tools/ensure-rider.ps1`、`run-editor-lowquality.ps1`、`run-holo-cockpit.ps1`、`run-platform.ps1`、`holo/gen_textures.py`、`holo/layout_v2.json`、`holo/race-cycle.ps1`
- 文档：`Docs/HANDOFF-2026-12-07-minimax-bot.md`、`Docs/LOW-QUALITY-LAUNCH.md`、`Docs/PACKAGING-RESULT.md`、`Docs/UE-PLAYBOOK.md`、`Docs/UI-MIGRATION-BRIEF.md`、`Docs/ue-project-plan.md`、`Source/TestPlatform/Platform/docs/architecture.md`
- 任务 / 验收：`Unreal/CarlaUnreal/tasks/T-009.md`、`T-016.md` ` T-019.md`、`acceptance/20261208T075000Z-holo-terminology.md`

**Untracked**

- `PythonAPI/examples/autopilot_drive.py`（非本会话产物）
- `Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/lib/quality.ps1`（本会话新建，画质清单唯一副本）

