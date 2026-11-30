# 待修 Bug 清单

> 人工跑测期间发现的问题，统一记录、后续一起修。
> 每条格式：**现象 → 证据 → 根因（已知/待查）→ 建议修法 → 影响面**。
> 状态标记：🔴 阻塞核心功能 / 🟡 影响体验或数据准确性 / ⚪ 小问题

---

## B1 🔴 天气接口返回 400 Bad Request

**现象**：界面上切换天气，后端日志出现
```
POST /sessions/20261128-194139-127367/weather HTTP/1.1" 400 Bad Request
```
连续两次都失败。

**证据**：用户实跑的后端访问日志（2026-11-28 19:4x）。

**根因（已定位）**：`session_runner.py` 的 `_apply_weather()`（约 468-482 行）只有一条路径抛这个错：
```python
preset_obj = getattr(carla.WeatherParameters, preset, None)
if preset_obj is None:
    raise SessionError(f"未知天气预设 {preset}")
```
而 `custom` 分支要求 `preset == "custom"` **且** `weather_cfg.get("custom")` 非空：
```python
if preset == "custom" and weather_cfg.get("custom"):
    ...
    return
```
所以只要界面传了 `{"preset": "custom"}` 但 `custom` 参数字典为空/缺失，就会落到 `getattr(carla.WeatherParameters, "custom")` → `None` → 400。

**建议修法**：
1. 后端：`preset == "custom"` 但 `custom` 为空时，给出明确的 400 文案（"自定义天气缺少参数"），不要报"未知天气预设"这种误导信息；
2. 界面：切到"自定义"时必须同时提交完整的 `custom` 字典（9 个键），未填的用 schema 默认值补齐；
3. 顺带核对 `catalog.WEATHER_CUSTOM_KEYS` 的 9 个键名是否都能 `setattr` 到 `carla.WeatherParameters`（`_apply_weather` 里用了 `hasattr` 过滤，静默丢弃不存在的键——这意味着界面能调但后端不理会的键会被静默忽略）。

**影响面**：天气自定义功能完全不可用；A2 任务的前置阻塞。

---

## B2 🟡 路线首次规划全部失败，重试才成功

**现象**：新建会话后，第一次规划结果为空：
```
[session ...] 路线计划：0 段（沿车道 0，跨路 0，失败 47），0 点，0 m，预设航点 48 个
```
几秒后同一会话再次规划才正常：
```
[session ...] 路线计划：47 段（沿车道 24，跨路 23，失败 0），487 点，993.0 m，预设航点 48 个
```

**证据**：用户实跑日志（2026-11-28 19:45 前后）。

**根因（待确认，高概率）**：地图刚 `load_world` 完成时 `self.map` 尚未就绪或 xodr 尚未解析完，`get_waypoint_xodr()` 全部返回 `None`。重试时地图已就绪。

**建议修法**：
1. 在 `_build_plan()` 入口检查 `self.map` 是否可用（`world.get_map()` 能返回且道路数 > 0），不可用时等待/重试而不是直接返回空计划；
2. 或者把"失败 47 段"视为需要重试的信号，内部做有限次重试（例如 3 次、间隔 0.5 s），而不是把空计划当成结果返回；
3. 日志里应区分"地图未就绪"和"航点真的解析不了"。

**影响面**：第一次进预览时路线可能不显示、`/start` 可能拿到空计划；用户会看到"路线没出来"，重试才好。

---

## B3 🟡 同步模式子步参数不匹配

**现象**：
```
WARNING: synchronous mode and substepping are enabled but the values for the simulation are not valid.
The values should fulfil fixed_delta_seconds <= max_substep_delta_time * max_substeps.
Be very careful about that, the time deltas are not guaranteed.
```

**证据**：用户实跑日志。

**根因（待查）**：我们设置 `fixed_delta_seconds = 0.05`，但没有显式设置 `max_substep_delta_time` / `max_substeps`，用的是 CARLA 默认值。若默认 `max_substeps` 偏小，0.05 就超过 `max_substep_delta_time × max_substeps`。

**建议修法**：在 `_set_settings()` 里显式设置 `max_substep_delta_time`（如 0.01）与 `max_substeps`（如 10），使 `0.01 × 10 = 0.1 >= 0.05`；或者把 `fixed_delta_seconds` 提到 0.1 并相应调整 `max_substeps`。

**影响面**：物理时间步不保证准确 → 速度/位置/碰撞的数值可信度下降；也可能是"仿真时钟只有 0.14–0.8× 实时"的成因之一。

---

## B4 ⚪ 客户端与模拟器版本号不完全一致

**现象**：
```
WARNING: Client API version     = 1.0
WARNING: Simulator API version  = 1.0-3508a7ac4-dirty
```

**根因**：同版本号，模拟器侧带 `dirty` 标记（源码构建有未提交改动）。

**建议**：一般无需处理。若后续出现 API 行为不一致再回头查。

**影响面**：无（除非出现具体 API 不兼容）。

---

## B5 🟡 编辑器同一进程内第二次加载地图会挂死

**现象**：在一个编辑器进程里第二次 `load_world` 时，窗口无响应，后端报
`time-out of 30000ms while waiting for the simulator`。已复现两次。

**证据**：`algo-params` 任务记录（2026-11-28 18:xx），已写入 `LOW-QUALITY-LAUNCH.md` 的"已知启动异常"。

**根因**：待查。可能是 CARLA 世界重载与 Slate 面板/相机 rig 的交互问题。

**建议修法**：先确认是否与"面板挂载 + 相机 rig"同时存在有关；若是，考虑换图时先卸载面板、加载完成后再挂回。

**影响面**：用户在一次会话里切换多张地图时会卡死，只能重启编辑器。

---

## B6 🟡 运行中面板整块隐藏，停止后不恢复

**现象**：点"进入 CARLA 世界"后面板消失（这是原设计），但通过 HTTP `stop` 之后**面板不会回来**（代码里有恢复分支，实测未生效）。

**证据**：`town10-e2e` 与 `acceptance-18` 都记录过；`acceptance-18` 用屏幕截图二次确认不是 `PrintWindow` 的假象。

**根因**：待查。`TestPlatformModule.cpp` 里 `stopped` 状态有恢复 UI 的分支，但通过 API 停止时可能走了另一条路径，或闸门在"离开入口流程"后拒绝重新显示。

**建议修法**：区分"面板因运行而隐藏"与"闸门禁止显示"两种状态；运行结束时只撤销前者。

**影响面**：用户跑完一次必须重启客户端才能再配置。

**备注**：用户已明确"运行中面板"属于后续功能开发，此条可并入那一批。

---

## B7 ⚪ 短名地图不被识别为入口图

**现象**：`-Map L_TestPlatformEntry`（短名）不被识别为入口图，面板不出现；而脚本注释与 `architecture.md` 声称可以用短名。

**证据**：`acceptance-17` 记录的非阻塞项。

**建议修法**：启动脚本或 C++ 侧把短名规范化为完整包路径后再比对（C++ 侧已支持，脚本侧已修点号形式，短名形式待补）。

**影响面**：仅影响手动用短名启动的场景。

---

## B8 ⚪ N2 竞态窗口：预览预期可能被旧错误清掉

**现象**：`ExpectedPreviewMap` 在 POST 之前设置，而任何 `state == "error"` 的轮询都会清掉它。若此时存在**上一次会话遗留的 error 状态**，一个落在窗口内的轮询会误清掉本次合法的预览预期。

**证据**：`acceptance-17` 记录，窗口 ≤0.2 s，需要预先存在 error 会话，未能按需复现。

**建议修法**：清掉预期时校验 error 是否属于**当前** session/请求；或给预览预期加一个请求序号，只有同序号的错误才清。

**影响面**：极窄，暂不影响使用。

---

## B9 ✅ 车辆卡片图过曝、取景过小、椭圆遮罩裁掉车头车尾（已修复）

**现象**：18 张车辆卡片图整体过曝——`vehicle.tesla.model3` 几乎纯白、没有漆面细节，
`vehicle.dodge.charger` 暗部压死同时高光炸开；相机高位斜俯、车只占画面宽度约三分之一，
四周全是柏油；`postprocess_vehicle_art.py` 的椭圆 alpha 遮罩比车还小，车头车尾被裁掉
（"车超出椭圆部分看不见"）。

**证据**：修复前素材存于 `acceptance/evidence-20-vehicle-art/before/`；对比图
`acceptance/evidence-20-vehicle-art/after/compare-vehicle.tesla.model3.png` 与
`compare-vehicle.dodge.charger.png`。

**根因（四处，都在采集侧）**：

1. **曝光参数从来没生效过。** 两个渲染脚本都用
   `if camera_bp.has_attribute("exposure_compensation"):` 之类的守卫去设曝光，
   但本 build 的 `sensor.camera.rgb` **根本没有** `exposure_compensation` /
   `exposure_max_bright` / `exposure_min_bright` 这三个属性（实测
   `sorted(a.id for a in bp)` 只有 role_name、fov、image_size_*、lens_*、
   use_ray_tracing、dlss_*、post_process_profile、show_only_* 等）。守卫全为假，
   设置被静默丢弃，曝光完全交给 eye adaptation 自己收敛。
2. **静帧取自曝光尚未收敛的第一帧。** 旧循环 spawn 相机后立刻逐角度抓"下一帧"，
   而 spin 帧 `00` 同时就是卡片静帧。实测：第 00 帧比收敛后暗约 2.5 倍，且直方图分裂
   （p50 43.8 / p95 194.5——暗部压死与高光过曝同时存在），第 04 帧起才稳定正常。
   这正是"静帧白成一片、hover 转台却还能看"的原因。
3. **相机一刀切且太高太远。** 固定偏移 `(6.6, -5.2, 2.6)`：高 2.6 m、距 8.4 m、
   俯角约 12°，属于高位斜俯，画面大部分是地面；且车队从 4.7 m 的 Tesla 到 8.6 m 的
   消防车跨度过大，同一个距离必然要么裁掉大车、要么把小车拍得很小。
4. **椭圆遮罩比车小。** `ELLIPSE_RADII=(0.42, 0.40)`、`ELLIPSE_CENTER=(0.47, 0.62)`
   在车头车尾轮线处只允许约 38 px 半高，而铺满卡片的车需要约 57 px。

**修复**：

- `tools/render_vehicle_turntable.py`：丢弃 `WARMUP_FRAMES = 14` 帧再开始保存，
  每个角度再多等 2 帧，保证每张都是收敛后的曝光；`fit_distance()` 按车辆自身的
  有向包围盒**逐车二分求解**相机距离；相机改为低位四分之三前侧（车头偏 38°、
  约 0.35 倍车高），对准包围盒中心；只把原始帧写进 `vehicle_art_raw/`，
  并记录 `framing.json`（每辆车 16 个角度的最坏投影包络）。
- `tools/postprocess_vehicle_art.py`：椭圆换成**软圆角矩形**（有符号距离场，
  盘面严格 255、画面边缘 0）；读 `framing.json`，**包络未完全落在不透明区就拒绝出图**，
  所以"不裁车"是强制约束而不是口头保证；全部从 `vehicle_art_raw/` 派生，可复现；
  把 alpha=0 处的颜色清零（卡片上不可见），文件因此留在 34–67 KB 而不是 ~76 KB。
- `tools/verify_art.py`（新增）：独立数值复核，判据与渲染端一致。
- `tools/render_vehicle_thumbs.py` 改为 `render_vehicle_turntable.py` 的薄封装
  （`--frames 1 --stills-only`），避免两份渲染器再次跑偏。

**复核数字**：18 张静帧 59–63 KB（共 1,117,996 B）、288 张转台帧 17,698,378 B；
18/18 车辆"实测包络内 alpha 全为 255"；18/18 静帧与 spin 帧 `00` 逐字节相同；
16 帧之间轮廓中心漂移 **0.0 px**；车内最坏帧过曝 1.39%、压暗 2.86%。

**影响面**：仅素材与两个工具脚本；面板 Slate、后端 API、uproject/Config/资产均未改动。

---

## 已修复（备查，避免重复排查）

| 问题 | 修复 commit |
|---|---|
| 面板不接管自启后端 | `df4d52fc6` |
| 同步看门狗误踢活客户端 / 死客户端不恢复 | `128dfcc7b`（双阈值） |
| 入口闸门单向记忆 | `6458a5525` |
| 闸门审计行写错离开地图 | `c31607ef4` |
| PIE 下世界包名前缀未剥离 → 面板不显示 | `92477fb1b` |
| 航点哨兵 `-1` 撞上只带 lane 1 的连接路 | `b5613ab0b` |
| `draw_polyline` 不存在导致路线不可见 | `b5613ab0b` |
| 背景车生成过滤器要求 1500 m 净空导致零生成 | `b5613ab0b` |
| 到终点停车被误判停滞 | `b5613ab0b` |
| 主车用 `set_destination` 丢弃中间航点 | `8ef3a03cb` |
| 算法参数硬编码、`carla.basic` 无控件 | `133d2164e` |
| 参数改动在预览后传不到运行 | `133d2164e` |
| 车辆卡片图过曝 / 取景过小 / 椭圆遮罩裁车 | 见上方 B9 |

---

## B10 🔴 发行版找不到后端（打包设计疏漏）

**现象**：运行 `Carla-1.0-Win64-Shipping` 后，面板弹出：
```
配置后端未运行（http://127.0.0.1:8765）
无法启动后端：找不到 .../Carla-1.0-Win64-Shipping/CarlaUnreal/Source/TestPlatform/Platform/backend/run.py
```

**根因**（已核实）：
1. 面板按 `FPaths::Combine(FPaths::ProjectDir(), "Source/TestPlatform/Platform/backend")` 找后端，但 **cook 不会带 Python 源码**，包里没有 `Source/` 目录
2. ~~即使复制进去，Python 解释器路径硬编码为开发机 conda 路径~~ **已修复**：解释器现在按 `platform.config.json` / 环境变量 / conda 发现解析，源码里已无该开发机路径字面量（`git grep` 核对无命中）。发行版仍需让用户提供可用的 Python 或捆绑 `python-embed`，否则面板拉不起后端——这是本条仍未解决的部分。

**已验证**：面板代码确实编译进了 shipping exe（exe 内含 `TestPlatform` 字符串），所以不是"面板没打包"，是"后端没打包"。

**建议修法**：
1. 打包时把 `Platform/backend`（及 `data/`）stage 进包，例如 `DirectoriesToAlwaysStageAsNonUFS`
2. Python 解释器改为可配置（ini 或命令行），发行版考虑捆绑 `python-embed` + 依赖

**临时绕过**：从源码树跑 `run.py`，面板检测到 8765 有响应会自动接管。

**影响面**：发行版无法独立运行面板；当前只能配合源码树使用。

---

## 结构重构决定（2026-11-29，暂缓）

**问题**：后端（FastAPI + 工具 + 数据）放在 `Unreal/CarlaUnreal/Source/TestPlatform/Platform/`，与上游 CARLA fork 混在同一个 git 仓库。

**三个具体问题**：
1. 后端被当 UE 资产对待，但 cook 不带它、运行时又需要它——两头不靠
2. 后端改动与上游 `ue58-dev` 更新混在一个仓库
3. 发行版没有随包提供 Python（现在按配置/发现解析，但用户机器上未必有可用解释器）

**建议的目标结构**：
```
CarlaUE5/
├── carla/                      ← 上游 fork（尽量少改）
│   └── Unreal/CarlaUnreal/Source/TestPlatform/   ← 只留 UE 侧 Slate 面板
└── ADTestPlatform/             ← 新仓库：backend + tools + data + dist
```

**用户决定：暂不拆，先把功能做完。** 等要真正分发时再动，代价约 2–3 小时。

**拆分前必须先解决**：
- 后端依赖 UE 的 `PythonAPI/carla`（为了 `agents.navigation`），拆出后需要独立提供
- 发行版 Python 解释器方案（捆绑 python-embed / 要求用户安装 / PyInstaller 单文件）

---

## `World::ApplySettings: After 30 attemps`

**状态**：已查明，**不影响功能**，暂不修（修需改 LibCarla，要重编）。

**触发条件**：请求的 `fixed_delta_seconds` 慢于 2.5 Hz（即 delta > 0.4 s）。10/5/3 Hz 不触发，2/1/0.5 Hz 各触发 1 条。

**根因**：引擎每帧报出的 `Timestamp.delta_seconds` 被夹在 0.4 s（2.5 fps 上限，具体代码位置 unverified，`Plugins/Carla/Source/**` 里 grep 不到 0.4 常量），而 `LibCarla/source/carla/client/World.cpp:73-74` 的判据是**绝对相等**（`error < FLT_EPSILON` ≈ 1.19e-7），且 `tics_correct` 要求连续 2 帧命中。1 Hz 的请求值永远不会等于夹后的 0.4，于是重试满 30 帧后报 warning。

**设置其实生效了**（实测 1 Hz）：

| 判据 | 值 |
|---|---|
| `get_settings().synchronous_mode` | `True` |
| `get_settings().fixed_delta_seconds` | `1.0` |
| 引擎 `elapsed_seconds` 推进 | 4 帧 4.0 s → **1.0 s/帧** |
| 面板 `sim_time` / wall | `0.996` |
| 每帧报出的 `Timestamp.delta_seconds` | 0.4（被夹） |

**代价**：`/start` 白等 30 帧（1 Hz 实测 15.77 s、2 Hz 24.78 s，正常 3 Hz 只要 3.98 s）+ 一条刺眼的 WARNING。

**修法（三选一）**：
1. 上游：`LibCarla/source/carla/client/World.cpp:73-74` 改相对容差，或先 `GetSettings()` 回读确认 `fixed_delta_seconds == requested` 就直接返回（因为设置确实生效）。需重编 LibCarla + Python 包。
2. 后端收口：把 `run.fixed_delta_seconds` 下限补成 0.4 s（拒绝或夹取低于 2.5 Hz 的请求）。最省事、不碰上游，但用户就不能设 1 Hz 慢放了。
3. 只在文档/校验层说明引擎报值被夹，不改行为。

**建议**：暂不修。用户只要求 Town10 功能完备，而设置本身正确；如果以后有人真要 1 Hz 慢放，选 1。
