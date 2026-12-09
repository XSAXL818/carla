# CARLA 低画质启动参数（权威定义）

> 本文件是**唯一权威**的低画质启动参数清单。任何 agent / 脚本 / 人手敲命令行启动
> `UnrealEditor.exe` 跑本项目时，都应照抄这里的内容，不要各自发明。
>
> 这份清单的机器可读副本是 `Source/TestPlatform/Platform/tools/lib/quality.ps1`
> 里的 `Get-PlatformQualityCmds`。三个启动脚本都 dot-source 它，所以清单不会再
> 各自抄一份、各自漂移：`run-editor-lowquality.ps1`（默认低画质，`-HighQuality` 退出）、
> 以及**默认走引擎画质、仅在传入 `-LowQuality` 时启用本清单**的
> `run-platform.ps1 -Client editor` 与座舱 `run-holo-cockpit.ps1`。
> 要改参数，改那个函数，不要改脚本。

## 为什么需要

这台机器跑 CARLA 的编辑器二进制很重：`-game` 模式常驻约 13 GB、默认画质下 15–16 FPS，
仿真时钟只能跑到实时的 0.14–0.8×。降到最低画质后能明显回收帧率，也让真机验证变得可承受。

## 基准参数（1280×720，ScreenPercentage 70）

```
ResX=1280  ResY=720  r.ScreenPercentage 70
```

需要看清界面文字时提到 `1600x900 / 50`；只是跑行为验证时用基准值即可。

## 画质 cvar（全部置最低/关闭）

```
sg.ViewDistanceQuality 0
sg.ShadowQuality 0
sg.PostProcessQuality 0
sg.TextureQuality 0
sg.EffectsQuality 0
sg.FoliageQuality 0
sg.ShadingQuality 0
sg.AntiAliasingQuality 0
r.DynamicGlobalIlluminationMethod 0     # 关 Lumen GI
r.ReflectionMethod 0                    # 关 Lumen 反射
r.Shadow.Virtual.Enable 0               # 关虚拟阴影贴图
r.AntiAliasingMethod 0
r.SSR.Quality 0
r.AmbientOcclusionLevels 0
r.BloomQuality 0
r.MotionBlurQuality 0
r.DepthOfFieldQuality 0
```

## 完整命令行（`-game`，跑行为/视觉验证）

```
& "G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe" `
  "G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" `
  -game -windowed -ResX=1280 -ResY=720 -nosound -nologtimes `
  -TestPlatformBackend=http://127.0.0.1:8765 `
  -ABSLOG="G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\Logs\verify-<case>.log" `
  -ExecCmds="sg.ViewDistanceQuality 0,sg.ShadowQuality 0,sg.PostProcessQuality 0,sg.TextureQuality 0,sg.EffectsQuality 0,sg.FoliageQuality 0,sg.ShadingQuality 0,sg.AntiAliasingQuality 0,r.DynamicGlobalIlluminationMethod 0,r.ReflectionMethod 0,r.Shadow.Virtual.Enable 0,r.AntiAliasingMethod 0,r.SSR.Quality 0,r.AmbientOcclusionLevels 0,r.BloomQuality 0,r.MotionBlurQuality 0,r.DepthOfFieldQuality 0,r.ScreenPercentage 70"
```

## 座舱与平台启动器：默认引擎画质

`run-holo-cockpit.ps1` 与 `run-platform.ps1 -Client editor` **默认不施加降画质参数**，直接沿用引擎默认画质与分辨率百分比；只有在需要压帧率或降显存时才通过参数显式开启：

| 开关 | 作用 |
|---|---|
| （默认） | 引擎默认画质（不传 `-ExecCmds`） |
| `-LowQuality` | 套用本文件列的最低画质清单（Lumen 关、阴影关、后处理关、默认 `ScreenPercentage 70`） |
| `-Screen N` | 显式覆盖 `r.ScreenPercentage`（不传时沿用引擎默认；配合 `-LowQuality` 时默认 70） |
| `-ShowFps` | 画帧率覆盖层（仅 `run-holo-cockpit.ps1`）。**默认不画** —— 它画在画面上，会污染截图取证 |

`run-editor-lowquality.ps1` 作为专用低画质启动器仍保留默认低画质（可用 `-HighQuality` 退出）。

座舱的界面是 Slate/UMG 画的，**不随 `r.ScreenPercentage` 变糊**；只有中间那条
3D 带受渲染比例与抗锯齿影响。

## 三条纪律（比参数本身更重要）

1. **必须带 `-ABSLOG=<独立路径>`**。多个进程共用 `Saved/Logs/CarlaUnreal.log` 会互相轮转覆盖，
   导致别的 agent 的证据被冲掉。每个验证用例一个日志文件。
2. **不要加 `stat fps` / `stat unit`**，除非明确要看帧率——那个覆盖层会污染截图取证。
   需要帧率时用脚本的 `-ShowFps` 开关单独跑一次（它默认是关的）。
   提醒：这两个命令经 `-ExecCmds` 在启动时执行时不一定生效（实测座舱这一路没有
   出现覆盖层），要看帧率更可靠的办法是单独跑一次带 `-ShowFps` 的运行。
3. **同一时刻只允许一个编辑器进程**。它是单例：两个 agent 同时要就会互相阻塞（已经发生过一次，
   一个 agent 因此卡了 45 分钟）。需要抢资源时先确认端口 2000/2001/2002 没有监听。

## PIE 验证的三个坑（会产出假结论，比参数更危险）

1. **`-ExecCmds` 必须整体加引号**。不加引号时命令行只把第一个 token 当成 ExecCmds，后面的
   （如 `TestPlatform.BackendAutoStart 0`）**不会生效** —— 后端会自动拉起并 `load_world` 一张图，
   把“应该没有面板”的否定用例变成假阳性。已实测踩中一次。
2. **地图参数必须写在 `-pie` 之前**。`-pie /Game/Carla/Maps/Town05_Opt` 会**静默打开启动图**，
   测的并不是你指定的那张图。
3. **不要用 `-ExecutePythonScript=` 驱动编辑器**。脚本返回时 `EditorPythonExecuter.cpp:125`
   会调用 `RequestExit()`，**直接把编辑器关掉**。改用控制台 `py` 命令；并且 `load_level()` 是同步的、
   会重入 slate post-tick 回调，调用前必须先推进 phase，否则崩在 `FlushLevelStreaming`。

**PIE 的启动方式**：本引擎**没有**控制台 `Play` 命令，用启动开关 `-pie`
（`UnrealEdMisc::OnInit` 加载地图后，`UnrealEdGlobals.cpp:310` → `StartLevelEditorPIE`）。

## 已知的启动异常（不是参数问题）

- 编辑器偶发在启动阶段崩在引擎 `DevHttp`（`InheritedContext.cpp:130` 断言），**原样重试即可**，与本次改动无关。
- 运行中偶发 `WM_CLOSE` 无响应（编辑器卡死），只能强杀；杀完确认端口释放再继续。
- `PrintWindow(hwnd, hdc, 2)` 对 UE 的 D3D 交换链常返回全黑客户区，**用 `3`（`PW_CLIENTONLY`）**。

注意：**别在后台有大 IO/CPU 负载时量帧率**（比如正在压缩整个工程目录），那会把结论带偏。
