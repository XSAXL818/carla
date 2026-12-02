# CarlaUnreal 项目经验库（项目级）

## CarlaUnreal.exe 一启动就不开窗口、约 2 秒内自行退出（Game target 只吃 cooked 内容）

- 日期：2026-11-26
- 引擎 / 项目：UE 5.8 CARLA fork（`G:/Epic/EpicApps/UE_5.8_Carla`）/ `CarlaUnreal`
- 现象：`& "C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Binaries\Win64\CarlaUnreal.exe" -carla-rpc-port=2000 -windowed -ResX=1280 -ResY=720` 运行后始终没有窗口，日志里只有这一组致命错误：`LogShaders: Error: The global shader cache file 'G:/Epic/EpicApps/UE_5.8_Carla/Engine/GlobalShaderCache-PCD3D_SM6.bin' is missing.` 与 `Your application is built to load COOKED content. No COOKED content was found; This usually means you did not cook content for this build.` 与 `Alternatively build and run the UNCOOKED version instead.`；紧接着 `LogWindows: FPlatformMisc::RequestExit(0, CompileGlobalShaderMap)`。日志从 `Log file open`（21:12:28）到 `Log file closed`（21:12:30）共约 2 秒，引擎时间戳只从 21:12:29.124 走到 21:12:30.061（约 0.94 秒），以 `LogExit: Exiting.` 收尾。
- 根因：`CarlaUnreal` 是 `TargetType.Game`（cooked-only）：Game 二进制不含 shader 编译器，源码版引擎目录也没有 `Engine/GlobalShaderCache-PCD3D_SM6.bin`，两者缺一都无法启动未 cook 的内容。编辑器二进制能跑是因为它走未 cook 路径。
- 做法：不 cook 时用编辑器二进制以游戏模式启动：`G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject -game -windowed`（走 `UGameEngine`）。**本机本项目未验证**，先验证再当结论用。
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