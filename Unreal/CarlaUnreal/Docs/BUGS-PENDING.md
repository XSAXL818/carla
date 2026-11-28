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
