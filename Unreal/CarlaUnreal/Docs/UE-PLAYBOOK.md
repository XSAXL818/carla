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

## 生成图片的"不裁切"保证要靠数值，不要靠肉眼

- 日期：2026-11-29
- 引擎 / 项目：UE 5.8 CARLA fork / `CarlaUnreal`
- 现象：给车辆卡片图套固定椭圆 alpha 遮罩，肉眼看小图"好像没问题"，实际车头车尾被裁。
- 根因：遮罩是按"大致居中、大致大小"手调的，而车的有向包围盒投影到画面上会随转角变化（16 帧里宽度能差 2 倍），手调只能对某一个角度成立。
- 做法：渲染端把每辆车 16 个角度的最坏投影包络记进 `framing.json`；后处理端读它，包络没完全落在不透明区就**拒绝出图**；再用独立脚本复核"包络内 alpha 最小值是否 255"。三处用同一判据，才不会互相打架。
- 别再试：不要用"把遮罩调大一圈"来收工——车队里有 4.7 m 到 8.6 m 的跨度，调大一圈就会把小车压得很小，或者又把大车裁掉。
- 证据：`Source/TestPlatform/Platform/tools/verify_art.py`、`postprocess_vehicle_art.py` 的 `envelope_clear()`、`acceptance/evidence-20-vehicle-art/after/verify.json`。
