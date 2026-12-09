# 待修 Bug 清单

> 人工跑测期间发现的问题，统一记录、后续一起修。
> 每条格式：**现象 → 证据 → 根因（已知/待查）→ 建议修法 → 影响面**。
> 状态标记：🔴 阻塞核心功能 / 🟡 影响体验或数据准确性 / ⚪ 小问题 / ✅ 已修复（条目保留备查）

---

## B1 ✅ 天气接口返回 400 Bad Request（已修复 · 2026-12-07 对账核实）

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

**已修复（2026-12-07 对账核实）**：原根因描述的是旧代码路径，已不存在。

- **代码现状**：`session_runner.py:1718` 的 `_resolve_weather_params(preset, custom)` 是 **world-free 校验**（模块级、不碰 world），`custom` 走 `:1739` 的 `_custom_weather_params(custom)` —— 空/缺 `custom` 时以 `carla.WeatherParameters.ClearNoon` 为基线逐字段填充，**不再因为 `custom` 为空而落到 `getattr(carla.WeatherParameters, "custom")` → `None` → 400**。未知键与非有限数值改为**报错并点名 offending key**，不再静默丢弃。
- **修复提交**：`4eb2a79fd`（2026-11-30 07:37，"weather writes validated before any session destruction or world apply"）、`1ee27bace`（2026-11-30 03:52，"修复自定义天气空参、首次路线规划未就绪与同步子步参数三处缺陷"）。
- **验收证据**：`acceptance/25-20261129-231723.md`（自定义天气空参 → PASS）、`acceptance/26-20261129-235812.md`（天气非法值的当场拒绝 / 会话不被破坏 / 布尔值拒绝 → PASS）、`acceptance/27-20261130T041811Z.md`（回归 → PASS）、`acceptance/20261201T0926Z-weather-custom.md`（自定义天气独立验收，首行 `verdict: PASS`；实测非法值返回 `HTTP 400 {"detail": "weather.custom.precipitation 应在 0–100 之间，收到 150"}` —— 文案已从"未知天气预设"改为指名 offending key）。
- **原建议修法第 2 条（界面须提交完整 custom 字典）**：已由后端基线化取代，界面不再需要为"空 custom"兜底。
- **影响面**：已消除。

---

## B2 ✅ 路线首次规划全部失败，重试才成功（已修复 · 2026-12-07 对账核实）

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

**已修复（2026-12-07 对账核实）**：

- **代码现状**：`session_runner.py:2434` 已有 `_wait_for_map_ready()` —— 规划前先做**有界等待**：拓扑图非空（`trace_route` 走的边）**且**首个预设航点能解析，才算地图就绪；上限 `MAP_READY_TIMEOUT_S = 30.0`（`:675`），轮询间隔 `MAP_READY_POLL_S`。就绪后仍解析不了的航点就是**真·预设问题**，日志分开报（`map_ready` 通过/等待上限/尝试次数/可解析航点数），不再把两者混为一谈。
- **修复提交**：`1ee27bace`（2026-11-30 03:52，含"首次路线规划未就绪"）。
- **验收证据**：`acceptance/25-20261129-231723.md` §2「三次冷启动的首次进场」（实测三次均 `map_ready: 地图就绪检查：通过，等待上限 30 s，实际 0.00 s，尝试 1 次，航点 24/24 可解析，拓扑 200`）；`acceptance/27-20261130T041811Z.md` 回归 PASS。
- **影响面**：已消除。

---

## B3 ✅ 同步模式子步参数不匹配（已修复 · 2026-12-07 对账核实）

> **编号说明（2026-12-03）**：本条是**后端**的同步模式子步参数问题。用户口头提过的「B3 停止按钮点击不生效」是**面板**问题，不是本条，已另立为下方的 **B13**。两条历史上都被叫过 B3，此后引用一律用编号，不再用「B3」泛指。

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

**已修复（2026-12-07 对账核实）**：

- **代码现状**：`session_runner.py:765` `MAX_SUBSTEPS = 16`（硬上限，引擎要求 `max_substeps ∈ [1,16]`），`:764` `PHYSICS_SUBSTEP_S = 0.01`；写设置处 `:2105-2106` **显式**设 `settings.max_substep_delta_time = substep_dt` 与 `settings.max_substeps = substeps`（`substeps = max(1, min(MAX_SUBSTEPS, ceil(delta / PHYSICS_SUBSTEP_S)))`），**不再依赖 CARLA 默认值**，两条约束（`fixed_delta_seconds ≤ max_substep_delta_time × max_substeps`、`1 ≤ max_substeps ≤ 16`）由构造保证。
- **修复提交**：`1ee27bace`（2026-11-30 03:52，含"同步子步参数"）。
- **验收证据**：`acceptance/24-20261129-201945.md` §3（1–100 Hz 全域两条约束成立：1981 个速率静态复算 0 违规；1/5/20/100 Hz 实跑零警告；并做了控制实验证明警告通道本身是活的，所以"没有警告"是有效证据）、`acceptance/25-20261129-231723.md` §3（1966 个速率 0 违规）、`acceptance/26-20261129-235812.md`（`t5_substeps.py` 静态 1966 个频率 + 三个真实频率全过）、`acceptance/27-20261130T041811Z.md` 回归 PASS。
- **注意（与本条不同的另一件事）**：`Docs/BUGS-PENDING.md` 里另有独立小节「`World::ApplySettings: After 30 attemps`」——那是 1 Hz 慢放时的另一条警告，**不在本条范围**，其边界仍未定位，按该小节的结论暂不修。
- **影响面**：已消除。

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

## B5 🟡 编辑器同一进程内第二次加载地图会挂死（2026-12-09 `-game` 探针未复现）

**现象**：在一个编辑器进程里第二次 `load_world` 时，窗口无响应，后端报
`time-out of 30000ms while waiting for the simulator`。已复现两次。

**证据**：`algo-params` 任务记录（2026-11-28 18:xx），已写入 `LOW-QUALITY-LAUNCH.md` 的"已知启动异常"。

**根因**：待查。可能是 CARLA 世界重载与 Slate 面板/相机 rig 的交互问题。

**建议修法**：先确认是否与"面板挂载 + 相机 rig"同时存在有关；若是，考虑换图时先卸载面板、加载完成后再挂回。

**影响面**：用户在一次会话里切换多张地图时会卡死，只能重启编辑器。

**2026-12-09 T-018 复现探测记录**：在 `-game` 形态下执行两轮同进程连续 `load_world`（`Town10HD -> Town10HD (0.39s) -> Town01 (25.73s)` 与 `Town10HD -> Town10HD (1.84s)`），均正常完成加载、窗口 `Responding: True`、`/health` `connected: true`，未复现挂死（详见 `acceptance/20261209T070000Z-b5-second-loadworld-hang.md`；真编辑器 PIE 形态未测）。

---

## B6 ✅ 运行中面板整块隐藏，停止后不恢复（已修复）

**现象**（2026-11-26 记录）：点"进入 CARLA 世界"后面板消失（这是原设计），但通过 HTTP `stop` 之后**面板不会回来**（代码里有恢复分支，实测未生效）。

**证据**：`town10-e2e` 与 `acceptance-18` 都记录过；`acceptance-18` 用屏幕截图二次确认不是 `PrintWindow` 的假象。

**根因**（修复后回填，两条，均已修）：
1. **`stopping` 空档**：面板的恢复分支按"上一次轮询状态 ∈ {running, preview}"判断，而 `stop()` 先置 `stopping` 再 join tick 线程，轮询必然看到 `stopping`——既不匹配 running 也不匹配 preview，于是面板停在隐藏态不回来。这正是"通过 HTTP stop 后不恢复"。
2. **硬隐藏 + 门禁过宽**：运行开始时直接 `SetUIVisible(false)`，没有"运行态"这一层状态，能恢复什么全靠零散分支；`error` 还被当成"用户离开了入口流程"而移除面板（那是错误唯一的显示位置）。停止按钮的可见性条件 `IsActive() || IsRunning()` 在 preview 态也成立，所以配置/预览态就出现了停止按钮。

**建议修法**（原提案）：区分"面板因运行而隐藏"与"闸门禁止显示"两种状态；运行结束时只撤销前者。

**已修复（提交 `b256ddb56`，2026-11-29；独立验收 2026-12-01 PASS）**：按"运行态"重做，替代了原提案的隐藏/闸门二分：
- 运行期间不再整块隐藏面板，保留顶栏 + 48 px 运行条（「运行中 · <速度> km/h · <mm:ss> · <n> 事件」），只折叠左右栏与中下配置区；
- 新增 `SetPanelRunMode()` 记录运行态（`stopping` 也算运行态），`stopped`/`finished`/`error` 时退出并恢复配置屏；`error` 不再被当作"离开入口流程"；
- 停止按钮可见性从 `IsActive() || IsRunning()` 收紧为 `IsRunning()`，配置态不再出现。
验收：`acceptance/20261201T050445Z-backlog-panel-0e8a7b550.md` 判定 PASS（实拍 PrintWindow + 后端原始应答双证据）；`Docs/UI-REVIEW.md:361/363` 记 F1/F3 为 done。

**影响面**：已消除。修复前用户跑完一次必须重启客户端才能再配置。

**备注**：本条原先挂着"用户已明确运行中面板属于后续功能开发，可并入那一批"——那一批就是 `b256ddb56`，已随它落地。不要再按未修处理。

---

## B7 ⚪ 短名地图不被识别为入口图

**现象**：`-Map L_TestPlatformEntry`（短名）不被识别为入口图，面板不出现；而脚本注释与 `architecture.md` 声称可以用短名。

**证据**：`acceptance-17` 记录的非阻塞项。

**建议修法**：启动脚本或 C++ 侧把短名规范化为完整包路径后再比对（C++ 侧已支持，脚本侧已修点号形式，短名形式待补）。

**影响面**：仅影响手动用短名启动的场景。

---

## B8 ✅ N2 竞态窗口：预览预期可能被旧错误清掉（已修复 · 2026-12-07 对账核实）

**现象**：`ExpectedPreviewMap` 在 POST 之前设置，而任何 `state == "error"` 的轮询都会清掉它。若此时存在**上一次会话遗留的 error 状态**，一个落在窗口内的轮询会误清掉本次合法的预览预期。

**证据**：`acceptance-17` 记录，窗口 ≤0.2 s，需要预先存在 error 会话，未能按需复现。

**建议修法**：清掉预期时校验 error 是否属于**当前** session/请求；或给预览预期加一个请求序号，只有同序号的错误才清。

**影响面**：极窄，暂不影响使用。

**已修复（2026-12-07 对账核实）**：按原建议修法实现了——**清掉预期时校验 error 是否属于当前请求**。

- **代码现状**：`Private/TestPlatformModule.cpp:696` 把 `POST /sessions/preview_map` 回执里的**新会话 id** 存进 `PreviewSessionId`；判定处 `:2991-2997` 为 `bIsRequestSession = !PreviewSessionId.IsEmpty() && PolledSessionId == PreviewSessionId` —— **只有属于"这次请求自己创建的会话"的 error 才清期望**，旧会话迟到的 error、别的会话的 error 一律保留。请求在飞行中（回执未到）时 `PreviewSessionId` 为空，同样保留；另有 300 s 时效兜底。
- **修复提交**：`6b05e7678`（2026-12-07 10:20，"全息座舱新界面，并修复闸门竞态与窗口尺寸钉死"）。
- **验收证据**：`acceptance/2026-12-07T0145Z-holo-cockpit-gate-race-and-window-lock.md`（首行 `verdict: PASS`）。该报告用`delay-proxy.ps1` 造出旧竞态时序（`/sessions/current` 压后 6 s），日志实证旧会话 error 被保留（`panel gate: keeping the expected preview Town10HD: the error is from session 20261207-094421-6577c3, which is not the session this request created () (B8)`），并在最终二进制上补验了反向分支（请求自己的会话 error → 期望照旧被清掉）。
- **影响面**：已消除。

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
| 运行中面板整块隐藏、停止后不恢复 | `b256ddb56`（见上方 B6） |

---

## B10 🔴 发行版找不到后端（打包设计疏漏）

> **编号说明（2026-12-03）**：本条曾与"车辆素材过曝/椭圆遮罩"（现 **B9**，已修复）重号，两条都叫过 B9；重号已在 `8d28c720a` 一并清掉，本条固定为 **B10**。旧称「B9 发行版」等于本条，引用请改用 B10。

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
2. 解释器路径解析本身已可配置/可发现（根因第 2 条，已修复）；剩下的是**发行版带上解释器**：捆绑 `python-embed` + 依赖，或在安装说明里要求用户提供 Python 并配置 `platform.config.json`

**临时绕过**：从源码树跑 `run.py`，面板检测到 8765 有响应会自动接管。

**影响面**：发行版无法独立运行面板；当前只能配合源码树使用。

---

## B11 🟡 「tick 中断」判定：哪些卡顿算、哪些不算（已按此规则修，规则本身易回退）

**现象**（修前，独立验收 `2026-12-01T060921Z-health-chip`）：
1. 面板停在配置页、**没有会话**时把编辑器挂起 25.5 s，恢复后顶栏仍是 `健康 · 正常`，日志写
   `tick liveness: 25.5 s game-thread gap with no running session; not a tick interruption`——
   用户要的正是"卡过就得说"，而这恰恰是最常发生的一类卡顿。
2. 杀掉后端进程后，`GET /sessions/current` 的连接失败让游戏线程按 CARLA 的
   `SyncCueGrace` 卡满 60 s；恢复后顶栏留下**永久**的 `健康 · tick 中断 60.1 s`。那是后端没了，
   不是 tick 中断，而且点击清除后会因下一次同样的卡顿再回来。

**根因**：
1. 判定把"有会话在跑"当成了前置条件。挂起发生在空闲/配置页是常态，条件不成立就把证据丢了。
2. `tick 中断` 只用游戏线程两次 `TickRefresh` 的间隔判定，而这个间隔**无法区分**「本地真的卡了」
   与「后端死了，游戏线程卡在等它」（后者是 CARLA 同步模式的 `SyncCueGrace` 等待，属于预期行为）。

**现在的判定规则**（`STestPlatformUI::TickRefresh`，改动前请先读这段）：
- 间隔 ≥ `TickInterruptionMinSeconds`（5 s，与后端 `tick_stall_threshold` 默认值一致）才算候选，**与会话无关**。
- 落在**点名**的加载窗口内 → 不算，日志写明是哪个窗口：
  `a panel map-load window`（面板自己发起的 `load_world`）、`a backend map-load window`
  （后端回调声明 `preview_loading`）、两者重叠时 `panel and backend map-load windows`。
  两个窗口都是**时间区间**，`To == 0` 表示"仍在加载"。**不要**用"引擎忙/启动宽限"这类笼统豁免——
  那会把要报的卡顿一起吞掉。
- 还有一类加载**两个窗口都盖不住**：面板外发起的加载（脚本 `POST /sessions/preview_map`、外壳的
  「进入 CARLA 世界」）。它在游戏线程上 `load_world`，线程在**任何轮询**看到 `preview_loading`
  之前就已经卡住了，窗口来不及打开。它的证据是**会话换了**：间隔前记下会话 id
  （`GapSessionIdBaseline`，在每个普通 tick 结束时取，不依赖请求回来的时机），间隔后比对轮询到的
  `Session.Id` 与 `/health` 的 `carla_rpc.session_id`（任一不同即算，两个来源都可能滞后），
  命中则日志写 `lies inside a backend map-load window (carla session A -> B); not recorded`。
- 其余候选**先挂起、再判定**（`bPendingGap`）：间隔结束时强制打一次 `/health`，用**间隔之后**
  产生的那个答案决定。后端答得出 → 本地卡顿，留 `tick 中断` 痕迹；答不出 → 后端停机，
  不留痕迹（日志 `this is a backend outage, not a tick interruption`）。20 s 内没有新答案时
  按最后一次已知状态兜底并写明 `fallback: no fresh backend answer within 20 s`。
  连接失败（`ConnectionError`）**也算一个答案**——它就是"后端不在了"这份证据。
- 下结论还要**等一个 settle 窗口**（`PendingGapSettleSeconds` = 8 s，只推迟判定、不推迟检测）：
  加载留下的新会话 id 要等下一次会话轮询才回来（ticker 0.2 s，但可能有请求在间隔**之前**就发出去了），
  拿间隔后的第一份 `/health` 答案就判会把加载误判成冻结。代价是痕迹比恢复晚几秒出现——痕迹本来就要留到点击清除，可接受。
- 为什么要挂起而不是当场判定：后端死掉时游戏线程正是被它卡住的，间隔**之前**的最后一个
  答案（`bBackendResponding == true`）不能用来解释间隔**之后**才发生的事。
- 会话的 `seconds_since_last_tick` 走 `RecordTickInterruptionFromBackend()`，**只准更大值覆盖**：
  它是会随恢复缩小的活计数器，用它盖掉面板测到的 25 s 会把真正的冻结抹掉。
- 顶栏显示**最近一次**中断（面板测量会同时更新秒数与时间戳）；最大值另存 `MaxTickInterruptionSeconds()`
  供 tooltip 的 `最大 x.x s（自上次清除）`，`ClearTickInterruption()` 两者都清。

**已修相关项**：`TestPlatformModule.cpp` 的会话轮询超时只在**真的用满预算**（`Elapsed ≥ 0.9 × 预算`）
时才加倍（20 → 40 → 60 s）；提前失败（后端已死、连接被拒）直接回落到 20 s 下限，否则下一次轮询
会白等 60 s，而这段等待本身就会变成上面那个要解释的"卡顿"。

**影响面**：漏报 = 用户看不到真实卡顿（拒绝验收的原始问题）；误报 = 每次杀后端都留一条假的
`tick 中断`，且点击清除后会重现。两者都只在 `-game`／打包运行里有意义，编辑器内无此面板路径。

**改这块时必须做的五个场景**：① 无会话挂起 20 s+ 要报；② 仅预览会话（`POST /sessions/preview_map`）
挂起要报；③ 同步会话下杀后端，60 s `SyncCueGrace` 要显示 `后端未运行` 且**不留**痕迹，后端重启后仍不留；
④ 正常跑 3 min+ 零痕迹，Map 加载日志写 `lies inside a ... map-load window; not recorded`；
⑤ 面板外发起 `POST /sessions/preview_map` 的加载**不挂起**，也要写
`lies inside a backend map-load window (carla session A -> B); not recorded` 且不留痕迹——这一条是
时间窗口盖不住的那种加载，只能靠会话换人认出来。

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

**触发条件**：请求的 `fixed_delta_seconds` 明显偏慢时触发。**实测覆盖范围（独立验收探测，仅此四档）**：`0.0333 / 0.05 / 0.1 s`（30/20/10 Hz）**不触发**；`1.0 s`（1 Hz）**触发 1 条 WARNING**。**边界落在 0.1 s 与 1.0 s 之间，尚未定位。** 本文档早先写的「慢于 2.5 Hz（delta > 0.4 s）」「2/1/0.5 Hz 各触发 1 条」**没有对应的实测记录**，其中的 0.4 与 2.5 Hz 不是已验证的阈值，不要当作已知值引用。

**根因（含未验证部分）**：引擎每帧报出的 `Timestamp.delta_seconds` 与请求值不一致——1 Hz 那次实测每帧报 **0.4 s**（见下表），疑似被引擎夹在某个上限，但**这个上限是否就是 0.4 s、对应代码在哪，均未确认**（`Plugins/Carla/Source/**` 里 grep 不到 0.4 常量；0.4 只是 1 Hz 那一次观测到的值，不能反推边界）。而 `LibCarla/source/carla/client/World.cpp:73-74` 的判据是**绝对相等**（`error < FLT_EPSILON` ≈ 1.19e-7），且 `tics_correct` 要求连续 2 帧命中。1 Hz 的请求值不等于引擎报回的值，于是重试满 30 帧后报 warning。

**设置其实生效了**（实测 1 Hz）：

| 判据 | 值 |
|---|---|
| `get_settings().synchronous_mode` | `True` |
| `get_settings().fixed_delta_seconds` | `1.0` |
| 引擎 `elapsed_seconds` 推进 | 4 帧 4.0 s → **1.0 s/帧** |
| 面板 `sim_time` / wall | `0.996` |
| 每帧报出的 `Timestamp.delta_seconds` | 0.4（1 Hz 实测值；是否为夹取上限未验证） |

**代价**：`/start` 白等 30 帧（1 Hz 实测 15.77 s、2 Hz 24.78 s，正常 3 Hz 只要 3.98 s）+ 一条刺眼的 WARNING。

**修法（三选一）**：
1. 上游：`LibCarla/source/carla/client/World.cpp:73-74` 改相对容差，或先 `GetSettings()` 回读确认 `fixed_delta_seconds == requested` 就直接返回（因为设置确实生效）。需重编 LibCarla + Python 包。
2. 后端收口：把 `run.fixed_delta_seconds` 下限补成 0.4 s（拒绝或夹取低于 2.5 Hz 的请求）。最省事、不碰上游，但用户就不能设 1 Hz 慢放了。**注意：0.4 s / 2.5 Hz 这个下限目前是假设，尚未定位真实阈值；采用前先按上面的方法把边界测出来。**
3. 只在文档/校验层说明引擎报值被夹，不改行为。

**建议**：暂不修。用户只要求 Town10 功能完备，而设置本身正确；如果以后有人真要 1 Hz 慢放，选 1。

---

## B12 ✅ 探测每 5 秒重建 CARLA client + 会话轮询无频率上限（已修复 · 2026-12-09 验收 PASS）

**状态**：已修复并验收 PASS（`acceptance/20261209T065600Z-b12-probe-client-and-poll-interval.md`）：`carla_bridge.py` 复用 `_client` 并在失效时重建自愈（5 条单测 `test_probe_client_reuse.py`）；`TestPlatformModule.cpp` 为 `RequestSessionState()` 增加 `kSessionPollMinIntervalSeconds = 0.5`；65 s 实机运行 `Version mismatch detected` 0 行、`GET /sessions/current` 实测 `0.846 req/s`（≤ 2 次/秒）。

### B12a 探测 client 不复用

**现象**：后端日志每约 5 秒一行 `WARNING: Version mismatch detected`，偶尔一行
`ERROR: failed to update the lights for the new snapshot: time-out of 1500ms`。

**根因**：`Platform/backend/app/carla_bridge.py` 的 `_probe()` 在 `:137` **无条件**新建
`carla.Client(...)`：

```python
client = carla.Client(paths.CARLA_HOST, paths.CARLA_PORT)   # :137 每次都新建
client.set_timeout(WORLD_PROBE_TIMEOUT_S)                   # 1.5 秒
client.get_world()
_client = client                                            # :178 存进全局
```

但 `_probe()` 开头**不检查 `_client` 是否已存在**，下次进来又新建一个，`:178` 覆盖旧的。
全文件 `global _client` 声明在 `:107`，赋值三处（`:171` 失败置 None、`:178` 成功存下、
`:181` 异常置 None），**读取零处**——`_client` 是只写不读的死变量。

代价：每 5 秒付一次「分配 C++ 对象 + 起内部 IO 线程 + 建 TCP + 打那条警告 + 拉一次世界快照」。
节奏由三处常量卡在同一个节拍上：`WATCH_PROBE_INTERVAL_S = 5.0`（`:46`）、`_TTL = 5.0`（`:34`）、
面板 `HealthInterval = (bReady && bReachable) ? 5.0 : 2.0`（`STestPlatformUI.cpp:4040`）。

**那条 WARNING 本身是误报**：`Client API version = 1.0` vs
`Simulator API version = 1.0-a3d22b5f7-dirty`，后者是引擎把 git 短哈希 + `-dirty` 拼进版本串，
主版本相同。我们自己的 `version_check` 比主版本故不误报；这是 CARLA 客户端库按完整字符串比较打的。

**建议修法**（用户已同意，**不要加"主动轮换"**——检测即修复，预防性轮换没有独立性）：

```python
def _probe() -> dict:
    global _client
    if _client is not None:
        try:
            _client.get_world()      # 复用，只问一句
            return ok()
        except Exception:
            _client = None           # 挂了才重建
    ...现有新建逻辑...
```

保留 `port_open()` 前置（`:120-134`，别对关着的端口调 libcarla——pybind11 不释放 GIL）。

**GIL 风险不增加**：复用与新建都调 `client.get_world()`，最坏都是被 `WORLD_PROBE_TIMEOUT_S = 1.5`
打断；`status_bounded()`（`:295-323`）已经把它丢进 daemon 线程并给 1.5 秒预算。

### B12b `/sessions/current` 无最小间隔

**现象**：后端访问日志里 `GET /sessions/current` 每秒 3–5 次，连成几十行。

**根因**：`Private/TestPlatformModule.cpp:2255` 的 `RequestSessionState()` 每 tick 调用，
`bPollInFlight` 只防并发、**不控频率**；后端本地答一次十几毫秒，于是轮询跟着后端速度跑。

**建议修法**：加最小间隔 0.5 s（同一个文件，`TickModule` 里记 `LastSessionPollAt`）。

### 不做什么

- 不加时间轮换 / 复用上限。`get_world()` 能答就是好的、不答就当场换掉，没有中间态。
- 不动 `CARLA` 版本比较逻辑（引擎侧字符串，改了会与上游冲突）。

**影响面**：功能全部正常，只是白耗 CPU/网络/日志。B12a 改后 `Version mismatch` 应归零。

---

## B13 🟡 停止按钮点击不生效（面板；用户口述，未复现）

> **编号说明（2026-12-03）**：用户口头提过「B3 停止按钮点击不生效」，指的是**面板**这条，不是上方的后端 B3（同步模式子步参数）。两条重名过，面板这条自本条起固定为 **B13**；引用时用编号，不要再用「B3」指停止按钮。

**现象**（用户口述；未记时间，2026-12-03 写计划时转述）：运行中点面板的「停止」，界面没有反应，会话继续跑，只能重启客户端。

**证据**：只有用户口述，没有留下时间戳、截图或后端日志。2026-12-03 在 `Docs/`、`Unreal/CarlaUnreal/acceptance/`、`Source/TestPlatform/acceptance/` 里检索「点击不生效 / 没反应 / 停止按钮」，没有找到对应的验收报告或记录，**未复现**。下方所有根因候选都是待验证的假设。

**根因（待查）**，按可能性排两条：

1. **两次点击被当成失效**（口径问题，最可能）。`b256ddb56` 之后停止是"按钮即对话框"：第一次点击只把按钮文案换成「确认停止？」，并写状态条「再点一次「确认停止？」结束本次运行（3 秒内有效）」，3 秒内再点一次才真的 `StopSessionNow()`（`Private/STestPlatformUI.cpp:755-773`、`:741-753`，`StopConfirmSeconds = 3.0` 见 `Public/STestPlatformUI.h:638`）。只点一次、或两次间隔超过 3 秒，会话都不会停——表现就是"没反应"。判据：第一次点击后按钮文案有没有变。
2. **Slate 命中/禁用**（真缺陷）。若文案也不变，则点击没进 `OnStopClicked()`：可能是按钮被某层 `IsEnabled(false)` 的容器截断（Slate 的命中测试在第一个 disabled 祖先处截断，`b256ddb56` 正是用这招锁住运行期的配置区），或被别的控件盖住。

**建议修法**：先按上面两条判据实机复现再改，不要先动停止逻辑。
- 复现必须用真实鼠标点击：`PostMessage`/`mouse_event` 打不进 `-game` 窗口的面板（`Docs/UE-PLAYBOOK.md:33`），用自动化点击测出来的"不生效"是假的。
- 若确认是第 1 条：不改行为，改文案/交互提示（例如把 3 s 改成 5 s，或在状态条之外再给按钮一个明显的待确认态）。
- 若确认是第 2 条：修容器启用条件与点击区域，补一条"运行态下停止按钮可点且两次点击能停"的回归检查。

**影响面**：只影响运行中**手动停止**。HTTP `POST /sessions/{id}/stop`（`Platform/backend/app/sessions_api.py:186`）与自动结束（`max_duration_s`、`arrived`）不走这条 UI 路径，不受影响。

---

## B14 🔴 编辑器 MCP 端口被占时静默失效，且不重试绑定（2026-12-07 T-016 取证实测）

**现象**：编辑器的 MCP 目标端口（本项目 = 6256）被别的进程占住时，编辑器照常启动、照常打「MCP server started」类日志，**但 MCP 实际不通**；释放端口后同一个编辑器实例**永远不会恢复**，必须重启编辑器。

**证据**（2026-12-07 T-016 取证，原始目录 `Unreal/CarlaUnreal/Saved/port-check/20261207T060005Z/`，取证报告 `acceptance/2026-12-07T0635Z-port-mcp-verification.md`）：

| 阶段 | 日志行 | 内容 |
|---|---|---|
| 成功 | `editor-a.log:2164` | `LogHttpListener: Created new HttpListener on 127.0.0.1:6256` |
| 被占 | `editor-b.log:2144/2146/2147/2148` | 2144 `Starting MCP server on port 6256`（照打）、2146 `Starting all listeners...`、**2147 `LogHttpListener: Error: HttpListener unable to bind to 127.0.0.1:6256`**、2148 `All listeners started`（**紧跟失败照打**） |
| 恢复 | `editor-c.log:2149/2150` | 重启编辑器后 `Created new HttpListener on 127.0.0.1:6256` + `All listeners started` |

握手对照：被占时 `GET /mcp` 被重置（WinError 10054）、`initialize` 被中止（10053）；释放端口后同一实例 `ConnectionRefusedError`（10061）；重启编辑器后全通（405 / 200 + session-id / 202 / tools-list 三 meta-tool / tools/call 有返回）。

**根因（已定位到引擎源码路径）**：

- 插件在 `ModelContextProtocolServer.cpp:432` 调 `GetHttpRouter(ActiveServerPort)`，此刻 `HttpServerModule.cpp:15` 的 `bHttpListenersEnabled` 仍为 false，于是 `HttpServerModule.cpp:158` 的「立即 StartListening」分支被跳过、**`HttpServerModule.cpp:162` 的 `failed to start listening` Warning 分支根本走不到** —— 任务书原先指定的判读信号行**在成功与失败两种场景下都不出现**，用它判会误判为「监听成立」。
- 真正的 bind 发生在随后的 `StartAllListeners()`（`HttpServerModule.cpp:52-68`），该循环调 `Listener.Value->StartListening()` 并**忽略返回值**；失败只由 `HttpListener.cpp:102` 打一行 `LogHttpListener: Error`，外加 `HttpServerModule.cpp:67` 照打 `All listeners started`。
- **不重试**：绑定失败后监听器不重建，释放端口也不重试，只有重启进程才恢复。

**建议修法**（待用户/PM 拍板后开工）：

1. **判读信号换成**「有 `LogHttpListener: Created new HttpListener on <addr>` 行」＋「有 `LogHttpListener: Error: HttpListener unable to bind to` 行」这一对，不要再用 `failed to start listening`。
2. 在项目侧加可见性：启动器 `run-editor-lowquality.ps1` 起来后做一次 6256 归属自检（`Get-NetTCPConnection -LocalPort 6256` 的 OwningProcess 是不是本编辑器进程），属主不对就**报错退出**，别让用户对着一个不通的 MCP 干等。
3. （可选）让插件/引擎在 bind 失败时打一条**明确的**失败日志，而不是照打 `All listeners started`。

**影响面**：MCP 工具（场景查询、Actor 操作、关卡读取）在端口被占的机器上**静默不可用**；症状是「编辑器正常但 MCP 工具没反应」，排查成本高。当前 6256 由项目配置固定、被占概率低；但 per-user ini 今天上午曾把端口顶到 8000，**端口漂移有复发可能** —— 一旦漂到 8000（TrafficManager 默认端口）就会与后端抢端口，故本条按 🔴 记。只影响 MCP 可用性，不影响编辑器本体与后端。

---

## B15 ✅ `run-editor-lowquality.ps1` 在 Windows PowerShell 5.1 下解析失败（已修复 · 2026-12-09 T-020 PASS）

**现象**：用 `powershell`（Windows PowerShell 5.1）执行 `Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1` 立即报 ParserError：

```
位置 ...\run-editor-lowquality.ps1:397 字符: 1
+ }
+ ~
表达式或语句中包含意外的标记“}”。
位置 ...\run-editor-lowquality.ps1:601 字符: 1
+ }
```

**证据**：`Saved/port-check/20261207T060005Z/01-editor-launch.stderr.txt`（2026-12-07 14:00 实测）；PM 复核：`[Parser]::ParseFile` 在 **PS 5.1 下 errors=2**（397、601 行），在 **pwsh 7 下 errors=0**。

**根因**：该脚本是 **UTF-8 无 BOM**（首字节 `23 20 4c 61` = `# La`）且含中文注释。**Windows PowerShell 5.1 按 ANSI（本机码页 gb2312/936）读 .ps1**，中文注释被读坏后把后续代码解析崩了。pwsh 7 默认 UTF-8，无此问题。

**补充证据（2026-12-07 T-016 补充单实测）**：`ParseFile` 对照 —— pwsh 7.7.0 **errors=0**、powershell 5.1 **errors=2**（line 397、601），与 PM 复核一致；**绕法已实测跑通**：`pwsh -NoProfile -ExecutionPolicy Bypass -File` 调用即成功（`launching CARLA (editor/game path) 1280x720 screen=70 monitor=DISPLAY2` → `window placement attempt 1 ... inside DISPLAY2? True` → `UI is up (pid 33524); session state: preview_loading map: Town10HD`，**stderr 空**）。**故「不改编码、不删中文注释、一律用 pwsh」这条路径是已验证可行的**。证据：`Saved/port-check/20261207T060005Z/14-launcher-pwsh-resolveonly.txt`、`15-launcher-pwsh-real-launch.txt` + `.stdout/.stderr`。

**建议修法**（三选一，待拍板）：

1. 保持 UTF-8 无 BOM，但**所有文档与脚本调用处写明「用 `pwsh` 跑」**，并在脚本首行加一条自检（检测到 PS 5.1 时直接报错退出并提示改用 `pwsh`）。
2. 存成 **UTF-8 with BOM**（PS 5.1 与 pwsh 都能正确识别），代价是仓库里该文件的 diff 会变。
3. 把中文注释改写为英文（不推荐，会丢注释）。

**影响面**：任何按「Windows 默认 shell」调用这些脚本的人（自动化、计划任务、旧文档）都会直接失败。本轮已发生一次（T-016 取证首跑即被它打断，改用 `pwsh` 后才跑通）。同类脚本（`run-holo-cockpit.ps1`、`ensure-rider.ps1` 等含中文注释者）需一并核查。只影响脚本调用方式，不影响编辑器功能。

---

## B16 ✅ 文档点名的 `SceneTools.get_current_level` 在本引擎不存在（已核实口径 · 2026-12-09）

**2026-12-09 复核**：`list_toolsets` 实际存在 `editor_toolset.toolsets.scene.SceneTools`（须传全名作为 `toolset_name`，`tool_name` 用短名）与 `EditorToolset.EditorAppToolset`（短名 `GetCameraTransform` 已实机调用返回 `200`）；活跃文档排查中仅 `Docs/HANDOFF-2026-12-07-minimax-bot.md:22` 历史实测行与第 74 行记录过该命名，第 74 行已标注 `editor_toolset.toolsets.scene.SceneTools` + `get_current_level`。

**现象**：T-016 判读要点要求用 `tools/call SceneTools.get_current_level` 验证 MCP 可用，但本引擎 `list_toolsets` 返回的 26 个 toolset 里**没有 `SceneTools`**。

**证据**：`Saved/port-check/20261207T060005Z/04b-mcp-tools-call.txt`（`tools in EditorToolset.EditorAppToolset = 21`，`matching tool names:` 为空）与 `09`/`12` 号探针输出。

**替代**：改用实际存在的 `EditorToolset.EditorAppToolset.GetCameraTransform`（实测返回 `{"returnValue":{"location":{...},"rotation":{...}}}`）。另注：`call_tool` 的参数名是 `toolset_name` + `tool_name`，工具名需带全前缀。

**建议修法**：把文档/任务书里的工具名改成实际存在的那个；或补一份「本引擎 MCP 可用工具清单」到 `Docs/`，避免以后再按旧名单写判据。

**影响面**：仅影响判据可执行性（会误判 MCP 不通），不影响产品功能。

---

## B17 ✅ `run-editor-lowquality.ps1` 硬编码 `-game`，起不出带 MCP server 的真编辑器（已修复 · 2026-12-09 T-020 PASS）

**现象**：该脚本启动的进程是 `-game` 模式（脚本第 538 行 `$arguments = @( $project, '-game', '-windowed, ... )`），**不是真编辑器**。而项目侧凡是需要 MCP server 的场景（验 `http://127.0.0.1:6256/mcp`、用 MCP 工具查场景）都要求真编辑器 —— `-game` 与打包版**不起 MCP server**。

**证据**（2026-12-07 T-016 取证，原始目录 `Unreal/CarlaUnreal/Saved/port-check/20261207T060005Z/`）：

- 脚本源码：`Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1:537-540` 硬编码 `-game`。
- T-016 项 b 要起「真编辑器（不带 `-game`）」验证 MCP 端口占用行为，**用该脚本起不来带 MCP 的进程**；dev 改用引擎 exe + 同款低画质 cvars 起真编辑器绕过（**未改仓库任何文件**）。
- 同一轮实测的 `editor-a/b/c.log` 是**真编辑器**进程的日志（MCP 有 `Starting MCP server on port 6256` 与 `Created new HttpListener`），并非该脚本产出的 `-game` 进程日志。

**根因**：脚本定位是「低画质起一个带后端地址的游戏窗口」，没有「起真编辑器」的形态；两者的能力边界不同（真编辑器才有 MCP server 与 Slate 编辑 UI）。

**补充证据（2026-12-07 T-016 补充单实测）**：用 `pwsh` 把启动器跑通后，**仍起不到本件要的真编辑器** —— 该 `-game` 实例的日志只有 `LogModelContextProtocol: Registered FEngineAnalytics proxy as the default MCP analytics provider.`（无 `Starting MCP server on port`、无 `HttpListener` 行），6256 为 FREE、裸 TCP 探针 `ConnectionRefusedError (10061)`；进程命令行实测含 `-game -windowed -ResX=1280 -ResY=720 ... -TestPlatformBackend=http://127.0.0.1:8765 -ExecCmds=sg.*Quality 0,... r.ScreenPercentage 70`。另：**`-EngineArg` 只能追加、无法去掉 `-game`**；且**启动器会自启后端**（脚本 `:493-503` 探测不到健康后端就 `Start-Process run.py`，本次自动拉起后端 pid 7596 占 8765），收尾清理必须把后端纳入。证据：`Saved/port-check/20261207T060005Z/16-launcher-game-mode-no-mcp.txt`、`17-supplement-teardown.txt`。

**建议修法**（待拍板后开工）：

1. **给脚本加一个**模式开关**

1. 给脚本加一个**模式开关**（例如 `-RealEditor` / `-Editor`）：默认行为**保持现状不变**（`-game`，向后兼容）；带开关时**去掉 `-game`** 并按真编辑器起（保留低画质 cvars、entry level、窗口夹紧与 `-Monitor` 逻辑）。
2. 起真编辑器时**不要**带 `-TestPlatformBackend=$backendUrl` 之类只对 game 模式有意义的参数；或明确该参数在真编辑器下被忽略。
3. 端口归属自检（见 B14 建议修法第 2 条）在真编辑器模式下才有意义。

**影响面**：只影响「用这个脚本起带 MCP 的真编辑器」这一个能力。当前 MCP 相关验证只能手工用引擎 exe + cvars 起（可行但绕开了脚本的窗口夹紧/低画质/进程清理逻辑）。不影响 `-game` 模式的既有用途（面板、preview、后端联调）。
