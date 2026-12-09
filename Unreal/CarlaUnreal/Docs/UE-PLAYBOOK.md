# CarlaUnreal 项目经验库（项目级）

## CarlaUnreal.exe 一启动就不开窗口、约 2 秒内自行退出（Game target 只吃 cooked 内容）

- 日期：2026-11-26
- 引擎 / 项目：UE 5.8 CARLA fork（`G:/Epic/EpicApps/UE_5.8_Carla`）/ `CarlaUnreal`
- 现象：`& "G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\Binaries\Win64\CarlaUnreal.exe" -carla-rpc-port=2000 -windowed -ResX=1280 -ResY=720` 运行后始终没有窗口，日志里只有这一组致命错误：`LogShaders: Error: The global shader cache file 'G:/Epic/EpicApps/UE_5.8_Carla/Engine/GlobalShaderCache-PCD3D_SM6.bin' is missing.` 与 `Your application is built to load COOKED content. No COOKED content was found; This usually means you did not cook content for this build.` 与 `Alternatively build and run the UNCOOKED version instead.`；紧接着 `LogWindows: FPlatformMisc::RequestExit(0, CompileGlobalShaderMap)`。日志从 `Log file open`（21:12:28）到 `Log file closed`（21:12:30）共约 2 秒，引擎时间戳只从 21:12:29.124 走到 21:12:30.061（约 0.94 秒），以 `LogExit: Exiting.` 收尾。
- 根因：`CarlaUnreal` 是 `TargetType.Game`（cooked-only）：Game 二进制不含 shader 编译器，源码版引擎目录也没有 `Engine/GlobalShaderCache-PCD3D_SM6.bin`，两者缺一都无法启动未 cook 的内容。编辑器二进制能跑是因为它走未 cook 路径。
- 做法：不 cook 时用编辑器二进制以游戏模式启动：`G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject -game -windowed`（走 `UGameEngine`）。**本机本项目未验证**，先验证再当结论用。
- 别再试：不要为了让它跑起来去做 cook/打包——用户在 2026-11-26 明确决定砍掉打包这条线；也不要因为 exe 秒退就判断引擎没装或构建失败（构建产物是好的）。
- 证据：`Saved/Logs/CarlaUnreal-backup-2026.11.26-13.12.30.log`（2026-11-26 21:12:30 收尾的那次 `CarlaUnreal.log`，之后被新的启动轮转成这个名字；同内容另有一份 `CarlaUnreal-backup-2026.11.26-13.11.50.log`）；同类通用条目已存在于 `~/.dsh/ue-playbook/GENERAL.md` 第 39–41 行，本条只记项目侧的增量（本项目哪个 exe、哪条命令、怎么绕）。

## 本 build 的 `sensor.camera.rgb` 没有曝光属性，设了也不报错

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：按官方文档写 `camera_bp.set_attribute("exposure_compensation", "-1.6")` 后，渲染出来的图依然过曝；`has_attribute()` 守卫里的一切都不生效，**没有任何报错**。
- 根因：`UActorBlueprintFunctionLibrary::MakeCameraDefinition()` 只在 `bEnableModifyingPostProcessEffects` 分支里把曝光/胶片曲线那批属性 `Append` 进 `Definition.Variations`；本 build 注册出来的 `sensor.camera.rgb` 属性集实测只有 `role_name / enable_postprocess_effects / ros_* / enable_dlss / sensor_tick / image_size_x|y / fov / lens_* / use_ray_tracing / dlss_screen_percentage / post_process_profile / show_only_*`，曝光不在这份清单里。
- 做法：**先打印属性清单再写代码**：`sorted(a.id for a in world.get_blueprint_library().find("sensor.camera.rgb"))`。需要控曝光就换路径——`post_process_profile` 选预设（`AutomotiveHDR` 偏亮、`AutomotiveHDRClean` 辉光更弱、`LogHDR`/`Smartphone` 压得更狠），或者依赖 eye adaptation 但**必须等它收敛**（见下条）。
- 别再试：不要以为 `has_attribute()` 返回 True 就代表属性被引擎消费；也不要因为没报错就认为设置生效了。
- 证据：`acceptance/evidence-20-vehicle-art/probe_silhouette.py` 的属性打印；`Plugins/Carla/Source/Carla/Actor/ActorBlueprintFunctionLibrary.cpp:384-517`。

## 新建相机的头几帧曝光会过冲，必须丢弃后再取图

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：spawn 一个 `sensor.camera.rgb` 后立刻抓"下一帧"，得到的图比稳定后暗约 2.5 倍，且直方图分裂（p50 43.8 / p95 194.5，暗部压死 + 高光过曝同时出现）；第 4 帧起正常。
- 根因：新相机没有 eye adaptation 历史，从默认曝光开始收敛。引擎侧有 `carla.Camera.SpawnCameraCuts`（默认 2）把前几次 capture 当镜头切换让曝光跳到目标值，但第一张仍是从零测光的、第二张才稳——实测要 4 帧以上才稳定。
- 做法：取图前先丢弃若干帧（本项目素材用 `WARMUP_FRAMES = 14`，并在每个转台角度再多等 2 帧），确认 `grabber.serial` 真的前进了再保存。
- 别再试：不要用 `time.sleep()` 代替等帧——异步模式下帧不一定按时到；用回调序号自增判断。
- 证据：`acceptance/evidence-20-vehicle-art/probe_loop.py` 的三次重复实测；`Plugins/Carla/Source/Carla/Sensor/SceneCaptureSensor.cpp:99-104`。

## `PostMessage` 点不动 `-game` 窗口的面板；真实注入输入可以，但坐标要靠实测

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`（`-game` 模式）
- 现象：对 `-game` 窗口 `PostMessage(WM_MOUSEMOVE/WM_LBUTTONDOWN/WM_LBUTTONUP)`
  **完全无效**，面板毫无反应，看起来像「按钮坏了」。改成真实注入输入
  （`SetCursorPos` + `mouse_event`，必要时先 `AttachThreadInput` + ALT 抢前台）
  则**有效**——已实测：同一个像素坐标，post 后日志无变化，真实点击后立刻出现
  `run layout: config region re-shown`。
- 根因：`WindowsApplication.cpp` 把 `WM_*BUTTON*` 走 `DeferMessage` 交给消息泵；
  Slate 的路由还要求窗口持有真实激活状态，post 来的消息不满足，
  而真实注入输入会先经过 `SetForegroundWindow` 那一跳。两条已知前提：
  ① 必须先抢到前台（`SetForegroundWindow` 在非前台进程里会被拒，
  要先 `keybd_event` 打一下 ALT 再 `AttachThreadInput`）；
  ② `PrintWindow(hwnd,hdc,3)` 的截图尺寸是 **1296×759**，而 client 是 **1280×720**，
  两者不等，所以 capture 像素**不能**直接当 client 像素用。
- 做法：验证 -game 面板的点击，用真实注入输入，并且**坐标一律实测**：
  先截图，再按 fill 颜色量出目标控件的 bbox（本项目的 `停止并导出` 是唯一的
  accent teal 填充——当时文案，现已改名「停止」；量到 `x 1187..1270, y 47..70`），点其中心。
  不要照着肉眼估计的 y 去点——本轮 y 猜 33/45 全落空，实测 52/58 才命中。
  更稳的办法：照 `TestPlatform.Panel` / `TestPlatform.StartBackend` 的既有模式
  加一个控制台命令，让它调用按钮处理函数本身（本轮加了
  `TestPlatform.RunLayout 1|0` → `SetRunExpanded`），并从日志核对，
  GUI 输入只用来证明按钮真的连着这个函数。
- 别再试：postclick（`PostMessage` 那条路）在 -game 窗口上就是不通，别浪费时间；
  也别用「扫一串候选 y 坐标」代替量 bbox——本轮扫了 21 个点只中 1 个。
- 证据：`Saved/runstate/clicktheory.ps1` 的实测输出——post 于 (1147,58) 后
  `run layout:` 无新行，real click 于同点后出现
  `LogTestPlatformUI: run layout: config region re-shown, session still running`；
  `Engine/Source/Runtime/ApplicationCore/Private/Windows/WindowsApplication.cpp` 的
  `case WM_LBUTTONDOWN` 分支走 `DeferMessage`。

## 面板显示 0.0 km/h 要先查后端原始 JSON，别当成符号显示错

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal` TestPlatform
- 现象：运行态截图里速度恒为 `0.0 km/h`，而画面里主车在用正常速度行驶，
  很容易判成「显示错误」。
- 根因：`speed_kmh` 一路都在（后端 `_ego_pose()` 用 `actor.get_velocity()` 取模长
  ×3.6，`/sessions/current` 原样返回，C++ 侧 `TryGetNumberField` 正常解析）。
  那次 0.0 是**真值**：主车在等红灯。实测已确认——`ego.is_at_traffic_light()=True`、
  `ego.get_traffic_light()` 返回 id=16 `state=Red`，`throttle=0.000 brake=0.600`，
  40 m 内只有两个红绿灯、没有其他车辆；此时车已走 86.64 m（不是「计划跑完了」）。
- 做法：判「显示错 / 后端无值 / 真停滞」只看两件原始事实——
  ① `curl /sessions/current` 的 `ego.speed_kmh` 与 `ego.control.{throttle,brake}`
  ② 同一时刻的截图。两者一致就是真值，不一致才是显示错。
  想知道车为什么停，用 `Saved/runstate/probe_ego.py` 直接读活世界：
  `ego.is_at_traffic_light()` / `get_traffic_light()` 能一句话定性，
  不要靠读代码猜。另外截图取证时**必须挑后端报高速度的那一刻**
  （轮询到 `speed_kmh>15` 再拍），否则拍到的很可能是一次正常等灯。
- 别再试：不要因为「车在动、数字是 0」就改显示层；也不要相信「两张截图间隔 23 s
  速度还是 0」这种叙述——`00:23` 与 `22.6 s` 分别是运行条与底栏两种格式的同一个
  时刻，不是两次采样。**也不要只看行驶距离就推断停滞原因**：曾据「停在计划
  起点前 8.6 m」推断是 BehaviorAgent 计划用尽，随后实测推翻了它（那次是
  `map_spawn_point` 出生、红灯前停车；另一次走 86.64 m 也停在红灯前）。
- 证据：`Saved/runstate/speed2-shots/json-02.json`（`speed_kmh: 25.97`）与
  `topbar-02.png`（屏上 `25.9 km/h`）；`Saved/runstate/stallpt1-probe.txt`
  （`is_at_traffic_light()=True`、`get_traffic_light() id=16 state=Red`、
  `throttle=0.000 brake=0.600`、`travelled=86.64 m`）；`why3-probe.txt`
  （另一次停在 40 m 内无车、前方 43 m 灯 Yellow 的位置）；
  `Platform/runs/20261129-153332-415d44/metrics.csv` 的 110 s 零速窗口。

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：给车辆卡片图套固定椭圆 alpha 遮罩，肉眼看小图"好像没问题"，实际车头车尾被裁。
- 根因：遮罩是按"大致居中、大致大小"手调的，而车的有向包围盒投影到画面上会随转角变化（16 帧里宽度能差 2 倍），手调只能对某一个角度成立。
- 做法：渲染端把每辆车 16 个角度的最坏投影包络记进 `framing.json`；后处理端读它，包络没完全落在不透明区就**拒绝出图**；再用独立脚本复核"包络内 alpha 最小值是否 255"。三处用同一判据，才不会互相打架。
- 别再试：不要用"把遮罩调大一圈"来收工——车队里有 4.7 m 到 8.6 m 的跨度，调大一圈就会把小车压得很小，或者又把大车裁掉。
- 证据：`Source/TestPlatform/Platform/tools/verify_art.py`、`postprocess_vehicle_art.py` 的 `envelope_clear()`、`acceptance/evidence-20-vehicle-art/after/verify.json`。

- 日期：2026-12-01
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：把 `[/Script/TestPlatform.TestPlatformSettings] BackendAutoStart=False` 写进
  `Saved/Config/Windows/Game.ini` 再 `UnrealEditor.exe -game` 启动，面板照样拉起 `run.py`。
- 根因：`UnrealEditor.exe -game` 的 `FPaths::GeneratedConfigDir()` 是编译期 `WITH_EDITOR`
  分支，配置目录是 `Saved/Config/**WindowsEditor**/`，不是 `Saved/Config/Windows/`。
  `Windows/` 那份被忽略（同时引擎会顺手写出 `WindowsEditor/Engine.ini`，容易误以为生效）。
- 做法：**ini 覆盖一律写 `Saved/Config/WindowsEditor/Game.ini`**（`-game` 模式下）。
  验证生效不要看文件，看日志里那行配置摘要（本次新增的
  `backend auto-start disabled (UTestPlatformSettings.BackendAutoStart=false …)`）。
  间接铁证：`Saved/Config/WindowsEditor/Engine.ini` 出现 = 该目录确实被当配置根用。
- 别再试：不要用「重启一次还是拉起 run.py」推断开关代码没实现——先确认 ini 落在哪个目录。
- 证据：`%TEMP%\panel-polish\evidence\server-launch1.log`（读 `Windows/`，仍
  `spawning run.py (automatic start)`）vs `server-launch2.log`（读 `WindowsEditor/`，
  `backend auto-start is off, not spawning run.py`）。

- 日期：2026-12-01
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：验收 agent 独立复核时「任何鼠标输入都进不去」——`PostMessage` / `mouse_event` /
  `SendInput` / `AttachThreadInput+SetForegroundWindow` / 真实激活后点击 / 1500 ms 长按
  全部无效，遂判 BLOCKED；换工具后同一台机器上一次点击就成功。
- 根因：三件事叠加——① `ui.ps1` 必须在 **Windows PowerShell 5.1** 下跑（pwsh 7 里
  `Add-Type` 的 `P/Invoke` 行为不同，注入静默失效）；② Slate 按钮要求**先 hover 再按下**，
  裸 click 会被吞；③ tooltip 是**独立顶层窗口**，`PrintWindow(hwnd,…)` 抓主窗口永远抓不到它。
- 做法：取证/验收窗口统一用 `%TEMP%\panel-polish\tools\ui.ps1`
  （`-Action info|cap|hover|click`，`PrintWindow(hwnd,hdc,3)` 抓的是 client 区，坐标可直接回喂）、
  `tipscan.ps1`（枚举悬停后新出现的可见窗口找 tooltip）、`grab.ps1`（按屏幕矩形抓 tooltip）。
  视口可能只有 ~0.5 fps，`-SettleMs` 至少 4500，否则 tooltip 来不及绘制。
- 别再试：不要把「合成输入全失败」当成产品缺陷上报；先换 PowerShell 5.1 + hover→click 顺序。
  也别让新起的子 agent 从零发明注入脚本——把 `%TEMP%\panel-polish\tools\` 直接交给它。
- 证据：`%TEMP%\panel-polish\acceptance\final-20261201-0511Z.md`（BLOCKED 版）与其 PASS 版
  `final-20261201-0533Z.md`（同一批检查，换工具后逐条通过，含 `z-tooltip.png`）。

- 日期：2026-12-01
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：改了 `Source/TestPlatform` 的 C++、build 报 `Result: Succeeded`，进游戏却完全没有变化；
  另有一次在 `TickRefresh` 里新加的一行 `FString` 代码直接把编辑器打死
  （`Assertion failed: SubStrLen >= 0 … String.cpp.inl:466`，`Invalid SubStrLen: -1`）。
- 根因一：`Build.bat CarlaUnreal **Win64** Development -game` 产出的是 `Binaries\Win64\CarlaUnreal.exe`
  （Game 目标），而 `run-editor-lowquality.ps1` 起的是 `UnrealEditor.exe`，加载的是 **Editor 目标**的
  `Binaries\Win64\UnrealEditor-TestPlatform.dll` / `Plugins\Carla\Binaries\Win64\UnrealEditor-Carla.dll`。
  build 成功 ≠ DLL 更新；要看 DLL 的 `LastWriteTime`。
- 根因二：`FString::Find(TEXT("://"), OutIndex)` 这种「TCHAR* + int32&」混参写法会解析到别的重载并在
  运行时断言；用**单参** `Find(const TCHAR*)` 返回索引、再用 `Left/Mid` 切，最稳。
- 做法：改编辑器模块就 build `CarlaUnrealEditor`（同为 `Development`，`-project=…uproject -buildscw`，
  增量 ~15 s）；`-project=$proj` 在 PowerShell 里不会展开，必须写成
  `'-project=C:/…/CarlaUnreal.uproject'` 这种已展开的整串。
- 别再试：链接报 `LNK1104 … UnrealEditor-TestPlatform.dll` / UBA `ERROR opening file … for write`
  时不要怀疑沙箱——是崩溃后残留的 `CrashReportClientEditor.exe` 还开着这个 DLL，先 `Stop-Process`。
- 证据：`Unreal/CarlaUnreal/acceptance/panel-stop-and-outage/build-editor-20261201-*.log`
  （`CarlaUnrealEditor` → `[3/4] Link UnrealEditor-TestPlatform.dll`、`Result: Succeeded` 15.65 s）、
  `s2-editor.log`（`IsLoopbackUrl` 崩溃的完整 callstack）。

- 日期：2026-12-02
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：给 `/sessions/current` 新增 `tick_hz` 并在 `TestPlatformApi.cpp::ParseStatus` 与面板 chip 都读它，
  build 成功、DLL 也确认是新的，面板 chip 仍显示旧的 `30 Hz`（preview 实际 0.5 Hz）。
- 根因：面板的 0.2 s 轮询**不走** `FTestPlatformApi::ParseStatus`。`FTestPlatformModule::TickSessionPoll`
  → `RequestSessionState()` GET `/sessions/current` → `OnSessionStateResponse` → `HandleSessionState`
  在 `TestPlatformModule.cpp` 里**手工 `FSessionStatus Status` 逐字段解析**再 `UI->SetSessionStatus`；
  这里没解析的字段永远是默认值。同一份 JSON 有两个解析点，改一个不够。
- 做法：改 `/sessions/current` 的字段时，同时改 `ParseStatus`（`TestPlatformApi.cpp`）和
  `HandleSessionState`（`TestPlatformModule.cpp`）；用 `UE_LOG` 打一次 `had_tick_hz` 就能立刻定位是哪条路径。
- 另一坑：`run-editor-lowquality.ps1` 是 **UTF-8 无 BOM**，用 Windows PowerShell 5.1 的 `-File` 启动会
  在第 350 行报 `The string is missing the terminator: '`（中文把引号吃进多字节序列）；改用 `pwsh -File` 即正常。
- 证据：`Source/TestPlatform/acceptance/finish-display-and-export/preview-final-0.5hz-b.png`（chip `0.5 Hz`，
  同时刻 `tick_hz:0.5`/`fixed_delta:0.03333`）、`run-final-20hz-top.png`；日志 `TPDEBUG poll … had_tick_hz=1 tick_hz=0.500`。

- 日期：2026-12-02
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：想截「运行态同步模式 chip」的图，于是直接用 HTTP `POST /sessions/preview_map` 驱动后端换图；
  后端一切正常（`/sessions/current` 是 `preview`、`/health` 已连接），但 PrintWindow 截到的 `-game`
  窗口里**没有任何面板**（只有 3D 画面）。
- 根因：面板有反劫持门（`LogTestPlatform: panel gate:`）：世界一旦变成「面板没有请求过」的地图，
  就 `test platform UI removed: … the panel stays off for the rest of this run` —— 整个编辑器进程里
  不再回来。所以验面板必须让面板自己发起加载，不能用裸 HTTP 绕过去。
- 做法：(1) 面板只在后端**没有** current session（`state:none`）时才会在启动时自己 preview 默认地图；
  要重来就先 `run-platform.ps1 -Stop` 再起后端，然后起编辑器，日志里会看到 `panel gate … the panel is armed`。
  (2) 之后对同一个 session `POST /sessions/{id}/start`（不换地图）不会触发门，面板会自己切布局
  （`panel layout: minimal run state`），chip 也随之进入运行态。
  (3) `-game` 窗口即使被别的全屏程序整个盖住，`PrintWindow(PW_RENDERFULLCONTENT)` 也能截到完整 Slate
  面板（含顶栏 chip）——不需要抢前台、不需要注入点击，只按 `GetWindowRect` 定位即可。
- 证据：`C:\Temp\tp-refix\chip-preview-05hz.png`、`C:\Temp\tp-refix\chip-run-20hz.png`
  （后者 chip 读 `同步模式 · 0.9 Hz（目标 20）`）；`Saved/Logs/CarlaUnreal.log` 的 `panel gate:` /
  `panel layout:` 行。

- 日期：2026-12-02
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`（`Platform/backend`，python `carla` 1.0 wheel）
- 现象：想验证「后端握着死连接能否自愈」，做法是杀编辑器再 `POST /sessions/preview_map`。第一次实测
  后端**进程直接消失**（`/health` 连接被拒），日志最后一行是
  `ERROR: failed to update the lights for the new snapshot: time-out of 30000ms while waiting for the simulator`；
  没有 traceback、没有 WER 事件、`%LOCALAPPDATA%\CrashDumps` 也没有当天的 dump。
- 根因：（1）`carla` 的 pybind11 绑定**不释放 GIL**，进程里任何一个线程在等 30 s 的 RPC，其它线程
  （含 FastAPI 的 `/health`）全都进不去——所以「后端活着」不能靠 HTTP 判据，只能靠 socket 探端口；
  （2）更关键的是**旧 `carla.Client` 的 Episode / snapshot 流线程不随 `_shared_client = None` 一起消失**
  （旧 session 记录还持有引用），编辑器重启后这些线程自己重连到新进程，**约 60 s 后把后端带崩**。
  用「重启编辑器后 90 s 内不发任何请求」的对照实验可以把这个和「新建 client」彻底分开：
  `total_calls=2`、一个请求都没有，进程照样死在 +60 s。
- 做法：验自愈时，编辑器重启后**尽快**发一次请求（新 client 一建立，旧 Episode 才被释放，实测能活下来）；
  别把「后端能自愈」写死成"永远能"——这条自愈只是把"用户必须重启后端"变成"重启后几秒内会自己恢复"，
  而 60 s 空窗期仍是崩溃窗口。判死活用 `carla_bridge.port_open()`（纯 socket，不碰 CARLA API），
  别用长超时的 CARLA 调用探活。
- 证据：`C:\Temp\tp-refix2\selfheal3.log`（`STEP 4 backend DIED on its own at +60s after the restart,
  with no request issued`、`FINAL backend pid=31644 alive=False`）、`selfheal2.log`
  （`STEP 4 preview after the editor came back: state=preview in 276.7s`、`last_error='shared CARLA client
  lost its simulator'` → 恢复）、`selfheal-backend.err.log`（`failed to destroy actor 170 …` 那几行）。

## ToolsetLibrary 属性访问：嵌套结构体属性（SplineMeshComponent）

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork，Unreal MCP toolsets（ObjectTools.set_properties）
- 现象：对 SplineMeshComponent 调 SetObjectProperties，StartPos/StartTangent/EndPos/EndTangent/StartScale/EndScale 全部报 "could not be set"，GetObjectProperties 读同样名字也失败。
- 根因：这些字段不是组件的直接 UPROPERTY，而是嵌在组件的 `SplineParams`（FSplineMeshParams）结构里。
- 做法：嵌套传值，如 `{"SplineParams": {"StartPos": {"x":..,"y":..,"z":..}, "StartScale": {"x":..,"y":..}}}`；ForwardAxis 是直接属性，枚举用短名 "X"。
- 别再试：不要平铺传 StartPos，也不要怀疑属性名拼错。
- 证据：`Engine/Classes/Components/SplineMeshComponent.h` 124-125 行（SplineParams 成员）；嵌套写入后 readback 返回完整 SplineParams JSON。

## ToolsetRegistry JSON-RPC 用裸 HTTP 驱动 MCP 时的几个坑

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork，MCP 端口 6256（来自 EditorPerProjectUserSettings.ini）
- 现象：(1) schema 没有必填字段的工具（find_actors、AssetTools.delete、CaptureViewport）传 "{}" 被拒："input params are required / incoming is empty"；(2) 长响应按 SSE 分行发 `data:`，朴素 JSON 解析直接炸。
- 做法：(1) 把 schema 声明的所有顶层字段都传占位值（find_actors 需要 `name=""`、`tag=""`、`collision_channels=[]` 三样都带；CaptureViewport 需要完整 annotations 对象含 gridSpacing/gridExtent/gridHeight/maxLabelDistance/classFilter/maxLabels）；(2) SSE 解析按空行切事件、事件内拼接所有 `data:` 行。
- 别再试：不要只传"必填"字段——报错一次只提示缺一个键。
- 证据：报错逐个点名缺键；补占位后全部成功。

## MaterialEditingLibrary：未命名输入 pin 的名字是 "None"，绑定到 GetInput(0)

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork（凡使用 connect_material_expressions 的场景都适用）
- 现象：用 MCP 连材质图，辅助函数把 pin 名 "None" 当无效值跳过，Divide 被静默接到 Clamp 的 Min 引脚 → 着色器报 "Missing Clamp input"；换 "" 又在新建材质上报 "Missing ComponentMask input"。
- 根因：GetExpressionInputByName 里 FName("None")==NAME_None → 返回 GetInput(0)，所以 "None" 就是未命名单输入 pin（ComponentMask/Abs/Frac/OneMinus/Clamp 主输入）的正确名字；过滤掉 "None" 的逻辑会掉到别的引脚（如 Clamp 的 Min）。
- 做法：单输入节点显式传 to_input_name="None"；多输入节点用 "A"/"B"。验证连线用 recompile（会带节点名报错），别信 get_expression_inputs（会报幻影连线）。
- 别再试：不要用 "" 连单输入节点，也不要在 pin 解析里排除 "None"。
- 证据：`Engine/Source/Editor/MaterialEditor/Private/MaterialEditingLibrary.cpp` 的 GetExpressionInputByName；修正后完整的 FH6 风格赛车线材质一次编译通过。

## MaterialTools.get_expressions 读的是"已保存状态"，不是内存新增

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork，MaterialTools.get_expressions
- 现象：add_expression/connect_expressions 之后立刻枚举，返回滞后或空列表，"找刚加的节点"时灵时不灵。
- 做法：先对材质调 AssetTools.save_assets 再枚举；更好的做法是根本不枚举——同一个脚本里直接用 add_expression 返回的引用。另注：ProgrammaticToolset 脚本失败可能留下半成品状态，AssetTools.delete 对未保存资产返回 false——宁可换新资产名也不要复用被污染的。
- 别再试：不要假设枚举能看到未保存的节点。
- 证据：显式 save_assets 后 count 从 0 变 3，多次复现。

## 半透明线条网格默认投阴影：隐藏段（Opacity=0）也投全影，特定视角像"黑条"

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork，赛道线路径线（SplineMesh + 半透明 Unlit 材质）
- 现象：地面贴线（组件在地面 2cm 上方）+ 平行光下，换视角后地面出现一条纯黑条纹，方向沿 -X，疑似"材质坏了变黑"。材质参数、MI 覆盖、输出连线、着色器编译检查全部正常。
- 根因：SplineMeshComponent 默认 CastShadow=true；半透明 Unlit 材质仍投全影，且被 CarProgress 遮罩隐藏的段（Opacity=0）不参与渲染但照常投影 → 地面上出现与线重合的黑影，浅视角下比发光线本身更显眼。
- 做法：给线条组件设 CastShadow=false（set_properties {"CastShadow": false}）。发光路径线不需要自身影子。
- 别再试：不要怀疑 LineColor/材质槽/编译错误——先用"材质检查全绿但仍黑"反推出是影子。
- 证据：`GetLogEntries` 无编译错误 + 全参数读回正常；关阴影后视口截图黑条消失（`racingline-fixed-shadow-off.png` vs 修复前用户截图）。

## 材质缺 `SplineMeshes` usage flag 时 `-game` 整条不渲染，而编辑器侧看起来「编译干净、参数正常」

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`，`M_RacingLineFX` 及其副本 `M_RacingPath` 贴在 SplineMeshActor 的 SplineMeshComponent 上
- 现象：`-game` 跑 `L_PathLineTest` 时整条 16 m 带子完全不出现在画面里（截图 cyan% = 0.000），但同一次工作里 `recompile_material` 返回空错误数组、14 个参数读回正常、材质编辑器里连线也全对。`-game` 日志只有一行线索：`LogMaterial: Warning: Material /Game/PathLine/MI_RacingPath_Blue missing usage flag SplineMeshes! Default Material will be used in game.`
- 根因：`UMaterial` 没勾 "Used with Spline Meshes"，`-game` 找不到对应 shader permutation → 该 mesh 回落到默认材质（不可见的灰件）。编辑器视口/材质编辑器**不做** usage flag 检查，所以「编译无错 + 参数可写可读」根本不能证明材质在游戏里能渲染。原材质 `M_RacingLineFX` 自己也没有这个 flag——这正是上一轮「带子看不见」的真因，`CarProgress`/占位方块只是叠加因素。
- 做法：在 `UMaterial` 上 `mat.set_editor_property("used_with_spline_meshes", True)` → `recompile_material` → `save_asset`。flag 只存在于 `UMaterial`；`MaterialInstanceConstant` 没有这个属性（set 会报 `Failed to find property`），MI 跟父材质走。凡是要给 `-game`/打包用的新材质，建完就顺手把用到的 usage flag 全部补上（spline/instanced/niagara…）。
- 别再试：不要因为 `recompile_material` 干净、参数能读回就判断「材质没问题，一定是遮挡/alpha」；先 grep 一条 `Default Material will be used`。
- 证据：`C:\Temp\racingline-build\usage.txt`（flag False→True，recompile 空错误）；修复前 `p00.game.log` 的那行 LogMaterial 警告，修复后 `shots\p00.game.log` 里 `Default Material will be used`=0 且 `cyan%` 0.000→1.81（`shots\T008-carprogress-0.0.png`）。

## `MaterialEditingLibrary.connect_material_property` 的参数序与 `connect_material_expressions` 相反（property 在最后）

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork（`unreal.MaterialEditingLibrary`，无头 `-run=pythonscript`）
- 现象：照 C++ 习惯写 `connect_material_property(material, MP_OPACITY, expr)` → `TypeError: takes at most 3 arguments (4 given)`；去掉 name 再用 3 个位置参数 → `Failed to convert parameter 'from_expression' … Cannot nativize 'Material' as 'FromExpression'`（引擎把材质本身当成了表达式）。
- 根因：python 侧签名是 `connect_material_property(from_expression, from_output_name, property_)`——**目标 property 在最后**；而 `connect_material_expressions(from_expression, from_output_name, to_expression, to_input_name)` 是 to 在前。两个函数名字太像，参数序刚好相反。
- 做法：`connect_material_property(new_node, "", unreal.MaterialProperty.MP_OPACITY)`；不确定就 `MEL.<fn>.__doc__` 一眼看签名（同一份 doc 还确认了 `create_material_expression(material, class, x, y)`、`layout_material_expressions(material)`）。查「某个 property 现在接谁」用 `get_material_property_input_node(mat, MP_x)`，比枚举节点可靠。
- 别再试：不要凭 `connect_material_expressions` 的参数序猜 `connect_material_property`；报错信息里的 `Cannot nativize 'Material' as 'FromExpression'` 就是参数序反了，不是类型问题。
- 证据：`C:\Temp\racingline-build\probe.txt` 的 `DOC connect_material_property: X.connect_material_property(from_expression, from_output_name, property_)`；`build.txt` 修好后 `connect opacity -> opMul=… reconnected=True`、`connect emissive -> addE=… reconnected=True`。

## `MaterialInstanceConstantFactoryNew` 在 5.8 没有 `initial_parent`；`-game` 抓图脚本要在 PowerShell 5.1 下跑

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；DSH 的 `pwsh`（PowerShell 7.7）
- 现象：`factory.set_editor_property("initial_parent", mat)` 抛 `Failed to find property 'initial_parent'`；另一头，把 T-007 那套 `PrintWindow` 抓图脚本原样搬到 `pwsh` 7 下跑，`Add-Type -ReferencedAssemblies System.Drawing` 编译失败并报 `CS0246: 未能找到类型或命名空间名"List<>"`（7 下显式给 ReferencedAssemblies 会把默认引用换掉）。
- 做法：MI 先 `create_asset` 再 `mi.set_editor_property("parent", mat)`（也可用 MaterialEditingLibrary 的 setter），最后 `save_asset`；抓图脚本用 `powershell.exe -NoProfile -ExecutionPolicy Bypass -File xxx.ps1`（5.1）跑，`Bitmap`/`PrintWindow(PW_RENDERFULLCONTENT=3)` 那套原样可用。
- 别再试：不要为 `initial_parent` 去找别的 factory 参数；也不要在 PowerShell 7 里逐个补 `System.Collections` 之类引用，换 `powershell.exe` 更快。
- 证据：`C:\Temp\racingline-build\build.txt` 里两条 `initial_parent on factory failed` 之后 MI 仍成功保存；`cap.ps1` 在 `powershell.exe` 下 `CAP … PrintWindow=True`。
## Town10HD（CARLA 地图）不吃 emissive：Unlit / Emissive 一律黑，只有 BaseColor 会画

- 日期：2026-12-03
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；地图 `Town10HD_Opt`；`-game` + 后端 8765
- 现象：同一条 spline 带子上（同一 actor、同一几何、同一 MID 参数读回正常），`BLEND_TRANSLUCENT`、`BLEND_OPAQUE`、`BLEND_MASKED` 三种 blend 下**只要颜色走 `MP_EMISSIVE_COLOR`**，屏幕上就是一条近纯黑带（带内 1–5，场景真实影子 14–34）；换成 `VertexColorMaterial`（opaque，Lit，BaseColor 生效）同一条带子正常可见。同一份材质在 `L_PathLineTest` 里却是亮青色发光带。
- 根因：**这张图的渲染路径把 emissive 项丢了，BaseColor 项照常**。不是半透明通道（masked/opaque 一样黑）、不是 UV/顶点（CPU 日志 1086 verts/uvs 正常）、不是 usage flag（`Default Material will be used` 0 次）、不是 MID 参数（回读 LineColor/Boost/Opacity 全对）。Unlit 材质只输出 emissive，所以 unlit 恒黑；Lit 材质在 BaseColor 上有东西就看得见。
- 做法：把「图案色」那条链（原接 `MP_EMISSIVE_COLOR` 的 `Add_1`）**再接到 `MP_BASE_COLOR`**，`shading_model` 改 `MSM_DEFAULT_LIT`，alpha 链接 `MP_OPACITY_MASK`（`BLEND_MASKED`，clip 0.5），emissive 保留一份 ×0.5 给尊重 emissive 的场景。参数名/默认值一个不动。带子立刻可见（主色 (162,230,233)）。
- 别再试：不要在 Town10HD 里用 emissive 做「发光」判据，也不要再拿半透明 cvar（`r.SeparateTranslucency`/TSR/DLSS）当嫌疑；先做一个 **常量洋红 emissive 的 3×blend 矩阵**（3 张图、10 分钟）就能定位到「emissive 项」。
- 证据：`C:\Temp\t009r3\`——`P1-magenta-translucent.png` / `P2-magenta-opaque.png` / `P3-magenta-masked.png` 全黑带，`Q-M_DebugLitBase.png` 洋红带出现，`Q-M_DebugLitEmit.png` 黑带，`A2-running-chase.png` 修复后的青色 chevron 带。

## 更正：Town10HD 的 emissive 不是不亮，是量级差四个数量级（上面那条 2026-12-03 的结论只对了一半）

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；`Town10HD_Opt`
- 现象：`Unlit + Opaque + Emissive = (1,0,1) ×1` 是黑带，但把同一个乘数做成参数、三档 500 / 5000 / 50000 一试：**500 暗紫可见、5000 饱和洋红、50000 过曝成粉白**。同一条带子在 500 就已经能看见。
- 根因：这条渲染路径对 emissive 做常规 tonemap，**可见阈值在「几百」这个量级**（参考实现 `SaaS` 白天用 20000）。之前所有「emissive 死了」的探针都只用 ×1 / ×8，等于拿噪声当判据。半透明同理：量级上去以后 `BLEND_TRANSLUCENT` 一次就亮，不需要 mask/opaque 兜底。
- 做法：发光材质一律把颜色乘一个大标量参数（本项目 `Intensity`/`GlowIntensity` **默认 2500**，青/琥珀都在这一档饱和且不过曝）；探针要按数量级做阶梯（500 / 5000 / 50000），不要只试一档。
- 别再试：不要因为 ×1 或 ×8 的 emissive 是黑的就断言“这张图不吃 emissive”，也不要把半透明判成根因。
- 证据：`C:\Temp\t009r4\S1-a-emit-500.png` / `S1-b-emit-5000.png` / `S1-c-emit-50000.png`；`C:\Temp\t009r5\03-chase-running.png`（Unlit+Translucent，Intensity 2500，Town10HD 实拍）。

## 分段 ribbon（SplineMesh 链）会把箭头变成“一格格方块”——UV.x 每段从 0 重开

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；`ARacingLineActor`
- 现象：180 段 `USplineMeshComponent` 的带子，用户一眼看出“一个方块一个方块堆叠”。每段一个 MID、把全局 0..1 参数按段重映射之后仍然是这样：`ChevronRepeat × span` 让每段只落一个 chevron，长路线上箭头被摊成等距方块。
- 根因：spline 段把 UV **每段重置为 0..1**，图案必须按段重映射，跨段的图案相位与密度都不是连续的；段与段之间的切线/缩放还有肉眼可见的接缝。
- 做法：**一条路 = 一个 `UProceduralMeshComponent`（section 0）+ 一个 MID**，站距 100 cm、末站钉总长；`UV.x` 直接写**弧长（米）**，材质里 `ChevronSpacing`/`PathDistance`/`FadeLength` 全用米——没有归一化就没有重映射，也就没有接缝。分段本来是为了绕开“半透明发黑”，那条已证伪（见上一条）。
- 别再试：不要用“更多段 + 每段更细的重映射”去修阶梯感；先确认 UV 的单位和段数是不是问题的来源。
- 证据：`C:\Temp\t009r5\03-chase-running.png`（连续）、`03b-chase-1to1-crop.png`（1:1 无接缝）、`30-overview-1920.png`（676 m 俯瞰整圈不断开）。

## `-game` 里两个坑：`GEngine->Exec("HighResShot 1")` 不落盘；脚本 `POST /sessions/{id}/preview` 会让面板闸门关掉整轮

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；`UnrealEditor.exe -game ...` + 后端 8765
- 现象 A：按参考实现的做法在 Tick 里 `GEngine->Exec(GetWorld(), TEXT("HighResShot 1"))`，日志连打 16 次“已截图”，`Saved/Screenshots/**` **一个文件都没有**（`-game`、null world 时这条 exec 到不了 game viewport client）。
- 现象 B：用脚本 `POST /sessions/{id}/preview` 换图，画面再也不会出现赛车带/预览相机；日志里是 `panel gate: left the entry flow … the panel stays off for the rest of this run`。
- 根因 B：preview 加载的“合法性”由**面板**发起时 arm（`STestPlatformUI` 点地图 → `OnPreviewRequest` 记下 `ExpectedPreviewMap` 再 POST `preview_map`）。脚本直接 POST，闸门看到的是“没人请求过的换图”，于是把 preview 相机、路线提示、`ARacingLineActor` 全部关掉；`EnsureRacingLine` 在闸门 return 之后，所以带子根本不会被 spawn。
- 做法：A 用 `FScreenshotRequest::RequestScreenshot(FString(), false, true)`（落 `Saved/Screenshots/<Platform>/ScreenShot000NN.png`，1920x1019）。B 在无人值守跑证据时给编辑器加 **`-TestPlatformForceUI`**（模块自带的自动化覆盖），闸门恒开、面板仍可 `HidePanel()` 藏掉；或者老老实实让面板自己点地图加载。
- 附带：`TestPlatform.Panel 0` 在这台机**打不进去**——0.5 fps 的 `-game` 窗口 Windows 判为 unresponsive，UIA 拒绝激活、`SetForegroundWindow` 失败、raw `SendInput` 也丢。要“无面板截图”就在代码里 `HidePanel()`（`FModuleManager::GetModulePtr<FTestPlatformModule>` 是 public）。
- 证据：`C:\Temp\t009r5\stage0-launch.ps1`（最终命令行）、`Saved/Screenshots/WindowsEditor/ScreenShot00013.png`（自截图俯瞰，无面板）、`C:\Temp\t009r5\10-preview-overview-printwindow.png`（闸门关着那次的街景，就是 B 的现场）。

## `save_map(world, copy_path)` 不会把当前世界切到副本；紧接着的 `save_current_level()` 存的是**原图**

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；无头 `UnrealEditor-Cmd -run=pythonscript`
- 现象：脚本按 `load_map(原图) → save_map(副本) → 放 actor → save_current_level()` 跑，`save_map` 返回 True、副本落盘，但**原图在 4 秒后被重写**（mtime 从 2026-11-08 变成当天，MD5 从 `53411CF9…` 变成 `EE0F79D1…`），而且原图里多了一个 actor。日志里唯一的线索是 `world after save: Town10HD_Opt`（存完副本，当前世界仍是原图）。
- 根因：`EditorLoadingAndSavingUtils.save_map()` 只写目标包，不改变 `get_editor_world()`；`save_current_level()` 存的是"当前世界"。
- 做法：**正确顺序 `load_map(原) → save_map(副本) → load_map(副本) → 改 → save_current_level()`**，并在删改前回读 `editor_world().get_name()` 断言当前世界就是副本。要还原已经写坏的原图：`load_map(原) → destroy_actor(误入的 actor) → save_current_level()`（内容回得来，**字节回不来**）。
- 别再试：不要相信 `save_map -> True` 就等于"后面存的是副本"；也不要在没断言 `get_editor_world()` 的情况下对 Content/Carla 里的图做任何 save。
- 证据：`C:\Temp\t009r8\make-level.txt`（`save_map -> True` 与 `world after save: Town10HD_Opt`）、`C:\Temp\t009r8\repair-level.txt`（`destroying RacingLineActor_0` → `original map now has 0 RacingLineActor(s)`）、`C:\Temp\t009r8\town10hd-integrity.txt`（前后 MD5/体积）。

## 同一个 `ARacingLineActor`（PMC + 半透明 MID）在 `-game` 里画、在**编辑器视口**里不画

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；`L_Town10HD_Tune`
- 现象：关卡里放的 actor，无头加载时日志 `racing line geometry: 198 stations | 394 tris | band visible 1`，几何确实存在；但用 MCP `CaptureViewport` 抓编辑器视口（低画质与默认画质各一次）都**只有路面**，青色带子一个像素都没有。同一份 DLL、同一个材质在 `-game` 追车图里正常发光。
- 排除过程（值得记住查法）：先把 actor 的几何数据逐项回退（顶点色→常量、UV.x→0..1、切线→常量、绕序反转、去掉 vertex colour 流），一次编译内跑六级阶梯（`TestPlatform.RacingBisect`，每级一张 `CaptureViewport`）——**六级全都没有带子**，而每级都确实重建了（日志带 `bisect N`、MID 实例号在涨）。几何不是原因。接着只换插座里的材质实例：同一个 actor 把 slot0 从自己那个 MID 换成资产 `MI`（它自己的 `PathDistance` 默认值 0）立刻出现整条带子——**差别在参数值，不在几何也不在通道**。
- 根因：**"手工摆放、没有 ego"的预览分支把材质参数 `PathDistance` 写成了整条路线长度**（`TotalLengthCm * 0.01f`）。材质的 trail 遮罩把 `<= PathDistance` 的部分全部抹掉，于是整条带子被自己抹平；`-game` 里 ego 存在、`PathDistance = Progress ≈ 0`，所以同一份代码在那里正常。
- 做法：`RacingLineActor.cpp::UpdateMaterialProgress()` / `PushMaterialParameters()` 里 `PathDistance = (bUsePreviewSpline && !bEgoValid) ? 0.f : ProgressCm * 0.01f`——没走过任何一段就是整条线亮着。修完两个关卡的真编辑器视口都能看见带子。
- 别再试：不要因为编辑器视口为空就断言"actor 没进关卡/几何没建"——无头回读 actor 数量与 `racing line geometry` 两行日志才是判据；也不要在 PMC 类、半透明通道、顶点数据里找原因，先用"把 slot0 换成资产 MI（参数取资产默认值）"这一步把"几何能不能画"和"参数被谁写坏"分开。
- 附带（MCP 用法）：`ObjectTools.set_properties` 的 `instance` 要传**能解析的 actor refPath**（`…:PersistentLevel.<actor 实例名>`，猜错会得到 `is not valid Object for property`，先用 `find_actors` 取准确名字）；`MaterialInstanceConstant` 没有 `get_material_default_scalar_parameter`（`AttributeError`），读默认参数要在 MID 上 `get_scalar_parameter_value`。
- 证据：阶梯与定因两段在 `C:\Temp\t009r12\f2-bisect-summary.txt`；`m-mi slot0 -> /Game/PathLine/MI_RacingPathTex_Blue` 与 `m-pathdistance MID PathDistance readback=0.00` 在 `C:\Temp\t009r12\probe-material.txt`（同 `stage3.log`）；修好后 `C:\Temp\t009r12\editor-preview-fixed.png`（`L_PathLineTest` 整窗）、`editor-preview-L_Town10HD_Tune.png`（Town10HD 视口，带子压在沥青上）；修前 `C:\Temp\t009r8\editor-preview.png`。
  - 注：定因那张 `C:\Temp\t009r12\m-mi.png` 已被后续阶段脚本的清理通配删掉（`stage4.ps1:26` `Get-ChildItem $root -Filter 'm-*.png' | Remove-Item`），结论保留在 `f2-bisect-summary.txt` 里。

## 顶点用世界坐标喂给 `CreateMeshSection_LinearColor`：包围盒虚高，`-game` 在原点所以看不出来

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`；`ARacingLineActor` 的 `UProceduralMeshComponent`
- 现象：样条取样用 `ESplineCoordinateSpace::World`，顶点没换空间就交给 `CreateMeshSection_LinearColor()`。actor 放在 z=180 的关卡里，带子厚度只有 `LiftCm=30`，读回来的包围盒却是 `z ∈ [180, 390]`（第 11 轮同一 actor 移到原点后变成 `z ∈ [0, 30]`）。`-game` 里 actor spawn 在原点、二次变换恰好是恒等，所以这条 bug 在运行态截图里**完全看不见**，是验收在编辑器里挪 actor 才暴露的。
- 根因：`CreateMeshSection*` 收的是**组件局部**顶点；传世界坐标等于让组件再乘一次 `ComponentToWorld`，偏移被乘了两倍（`2L + local + LiftCm`）。包围盒因此虚高，且拖动 actor 后带子与样条错位。
- 做法：`RebuildMesh()` 用 `Band->GetComponentTransform().Inverse()` 把世界坐标顶点转成组件局部再送进 section；并在 Tick 里检测组件变换变化触发重建，拖动 actor 后带子仍贴在样条上。数值校验：actor 在 z=180 / 样条 z=180 / `LiftCm=30` → 盒 `z[180, 210]`；在 z=0 的关卡 → `z[0, 30]`。
- 别再试：不要拿"包围盒盖住了整条路线"当顶点空间正确的证据——乘了两次的盒子看起来也是"盖住"；也不要用"运行态截图正常"反推空间正确（原点 actor 会把 bug 吃掉）。判据是 **actor 不在原点**时的包围盒，或者干脆断言 `GetComponentTransform().GetLocation() != 0`。
- 证据：`C:\Temp\t009r10\probe-e1.txt`（`actor_bounds origin z=285 extent z=105` → `[180, 390]`）与 `C:\Temp\t009r11\probe-r11.txt`（移到原点后 `origin z=15 extent z=15` → `[0, 30]`）、`C:\Temp\t009r11\A-at-origin.png`；复盘与修法在 `tasks/T-009.md` 第 11 轮 §2–§3 与第 12 轮结尾。

## Slate 里 GetAbsolutePosition 与 GetLocalSize 不在同一个坐标空间

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 / CarlaUnreal（TestPlatform 面板）
- 现象：把 `SViewportCatcher` 自己的屏幕矩形上报给后端当作「可用 3D 区域」，算出的宽度比真实值大 77 px（1351 vs 1275），矩形伸进了右侧设置栏。
- 根因：`FGeometry::GetAbsolutePosition()` 返回**绝对**空间（含 Slate render scale），而 `GetLocalSize()` 返回**未缩放**的本地尺寸。两者相除得到的不是屏幕比例。项目 screen percentage 下两者差 6%（面板 1920×1019 窗口里量到 2035×1080 slate 单位）。
- 做法：位置和尺寸都要么全用绝对（`GetAbsolutePosition()` + `GetAbsoluteSize()`），要么全用本地。要归一化成比例就用同一空间的两个值；要喂给按像素算焦距的东西（如 `focal = viewport_width / 2`）就必须用 `GEngine->GameViewport->Viewport->GetSizeXY()` 的真实像素，而不是 Slate 单位。
- 别再试：不要用 `GetTickSpaceGeometry()`（protected，且 tick 早于首次 layout 时是 identity）。量几何放在 `OnPaint(AllottedGeometry)` 里，那里的 geometry 一定有效。
- 证据：`LogTestPlatformUI: view rect: catcher pos (283.0,162.4) size (1351.2,220.5) | panel space (1920.0,1019.0)` → 改 `GetAbsoluteSize()` 后同一行变成 `size (1274.7,208.0)`。

## Build.bat 报 "Unable to build while Live Coding is active"

- 日期：2026-12-04
- 引擎 / 项目：UE 5.8 / CarlaUnreal
- 现象：命令行 `Build.bat CarlaUnrealEditor Win64 Development` 立刻失败（2.5 s），只有一行 `Unable to build while Live Coding is active. Exit the editor and game`。
- 根因：编辑器（及其 LiveCodingConsole）还在跑，持有热重载锁；命令行 UBT 与 Live Coding 互斥。
- 做法：先 `Stop-Process UnrealEditor, LiveCodingConsole`，再跑 `Build.bat`，一次通过（约 12-16 s 增量）。要么就在编辑器里用 Ctrl+Alt+F11。
- 别再试：不要因为脚本「退出码 1」就去翻 C++ 错误——这一条不是编译错误。
- 证据：`Result: Failed (OtherCompilationError) Total execution time: 2.54 seconds` → 停进程后 `Result: Succeeded ... 12.71 seconds`。

## `StaticCastSharedPtr` 只吃 `TSharedPtr`；`TSharedRef` 上没有 `AsShared()`

- 日期：2026-12-08
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`（座舱 overlay 自绘控件）
- 现象：把自绘控件登记进宿主的 `TArray<TSharedPtr<IHoloAnimated>>` 时，编译报三条错：
  `"AsShared": 不是 "TSharedRef<SHoloVehicleSlot,ESPMode::ThreadSafe>" 的成员`，
  以及两条 `“StaticCastSharedPtr”: 未找到匹配的重载函数`。
- 根因：`TSharedRef` 没有 `AsShared()`；而 `StaticCastSharedPtr` 的入参**只有 `TSharedPtr` 重载**，
  `TSharedRef → TSharedPtr` 是需要显式目标类型的模板转换，模板推导不吃它。
- 做法：先转成同类型的 `TSharedPtr` 再上转：
  `StaticCastSharedPtr<IHoloAnimated>(TSharedPtr<SHoloTabArt>(Art))`；
  调用点多就写一个小模板 `AsAnimated()` 包一层，别每处手写。
- 别再试：不要指望 `StaticCastSharedPtr<Base>(SomeSharedRef)` 能过编译；更不要用 `reinterpret_cast` 绕过去。
- 证据：Rider `build_solution_state` 的 problems（2026-12-08 那次构建，7 条错误全部指向这三处）。

## Slate 控件的 render opacity 默认是 1：把「状态」搬进动画数组必须同时初始化控件

- 日期：2026-12-08
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`（座舱 overlay 自绘控件）
- 现象：把八台车的「Selected」徽章从「显示/隐藏」改成「常驻 + 不透明度」，
  动画数组里每个徽章的初值是 0，实机上**八张徽章同时亮着**。
- 根因：`SWidget` 的 render opacity 默认是 1。动画数组说 0（暗），控件仍是 1（亮）——
  而代码只在「值发生变化」时才 `SetRenderOpacity`，初值 0→0 永远不变，控件就停在默认的 1 上。
- 做法：控件登记进宿主时立刻把当前动画值写进控件（`SetRenderOpacity(Current)`），此后才由动画接管。
- 别再试：不要只在「值变了」的分支里写控件；也不要以为数组里的 0 会自动作用到控件。
- 证据：`Saved/holo/anim4-hover-lincoln.png`（修前：八张徽章全亮）vs `Saved/holo/anim5-badges-fixed.png`
  （修后：只有 Tesla Model 3 一张亮）。

## 动效的判据用数值，不用整帧像素差分

- 日期：2026-12-08
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`（座舱 3D 视口 + overlay）
- 现象：用「连续两帧的像素差分」验证选中卡内发光的呼吸，选中卡区域的平均帧间差是 0.074，
  反而**比同屏 supposedly 静止的区域还小**（0.33）—— 结论完全反了。
- 根因：座舱的 3D 视口里是真实场景（云在飘），整帧到处都有差；而呼吸本身只是 1.5 px 宽、
  α 在 0.14..0.20 之间动的几道细线，量级远小于背景变化。
- 做法：让组件自己把动画状态写进日志（呼吸值、缩放值、不透明度），再拿数字判；
  像素只用来确认「画面没坏」。
- 别再试：不要再用整帧差分证明「某个控件在动」——尤其是屏幕里有实时渲染场景的时候。
- 证据：`Saved/holo/holo_run.log` 的 `cockpit: anim` 行（静止 1 Hz、有东西在动 10 Hz）。


## 仓库搬盘后 `Build.bat` 报 `fatal error C1083: util/ue-header-guard-begin.h`

- 日期：2026-12-09
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：仓库从 `C:\GameProject\CarlaUE5\carla` 移到 `G:\Epic\UEProject\CarlaUE5\carla` 后，执行 `Build.bat CarlaUnrealEditor Win64 Development` 时 `TestPlatform` 能过，但 `Carla` / `CarlaTools` / `CarlaUnreal` 编译全部报 `fatal error C1083: 无法打开包括文件: “util/ue-header-guard-begin.h”: No such file or directory`。
- 根因：gitignored 的 CMake 生成产物 `Plugins\Carla\{Definitions,Includes,Libraries}.def` 与 `Plugins\CarlaTools\{Definitions,Includes,Libraries}.def` 里仍写死着旧路径 `C:/GameProject/CarlaUE5/carla/...`（该目录已被删）。
- 做法：把上述 `.def` 文件里的旧仓库根路径替换为当前路径（或重新跑 CMake configure），并**刷新 `Plugins\Carla\Source\Carla\Carla.Build.cs` 与 `Plugins\CarlaTools\Source\CarlaTools\CarlaTools.Build.cs` 的 `LastWriteTime`**（否则 UBT 复用 `Intermediate\Build\...\Makefile.bin`，`*.Shared.rsp` 里仍保留旧 `/I` 路径），然后再 `Build.bat`。
- 别再试：不要去改 `Carla.Build.cs` 或怀疑头文件丢失；先 `Select-String` 搜 `Plugins\**\*.def` 里的旧盘符。
- 证据：`Plugins\Carla\Includes.def`、`Plugins\CarlaTools\Includes.def`、`Plugins\*\Libraries.def`、`Plugins\*\Definitions.def`。
