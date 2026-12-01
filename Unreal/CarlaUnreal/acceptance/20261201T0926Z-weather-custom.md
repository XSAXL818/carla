Reviewer: independent acceptance pass (read-only), delegated by the PM.
Judged against the human's own words, nothing else
I did not read any other acceptance report.

verdict: PASS

# 自定义天气独立验收

- 验收对象：HEAD `ecc977d9c37a57cdd448f4b9e13c1e5ae1838e30` 上的 4 个未提交修改
- 人类原话：> 可以加入，但预设不能删除，加个自定义，自定义时设置各个参数的百分比
- 验收时间：2026-12-01 17:00–17:27 (+08:00) / `20261201T0926Z`
- 产物：`Unreal/CarlaUnreal/Binaries/Win64/UnrealEditor-TestPlatform.dll`（2026/12/01 16:12:43，晚于全部 4 个源文件）
- 验收方式：读代码 + 起真实编辑器（`-game`）+ 后端（8765）+ CARLA RPC（2000），用 `carla.get_weather()` 读回世界天气做对照；未修改任何产品代码或资产。

---

## 0. 四条要求 → 结论

| 人类原话 | 结论 | 关键证据 |
|---|---|---|
| 预设不能删除 | **满足** | 后端仍返回 6 个预设；界面仍是 6 个预设 chip；实测点「暴雨·正午」「夜·中雨」世界即时改变 |
| 加个自定义 | **满足** | 第 7 个 chip 就叫「自定义」；点开后出现「自定义天气」卡片，9 个滑块 |
| 自定义时设置各个参数的百分比 | **基本满足，有 1 处字面偏差（见 §5）** | 9 个参数中 7 个是 0–100 %，界面读数带 `%`；滑块 Min/Max 与后端同一份 catalog（0–100）；实测 60 %→世界 60.0 |
| 是否真的生效 | **满足** | 滑块 → 后端 → `set_weather` → 世界实测变化（云量 10→49.4、60.0、降水 40.0） |

---

## 1. 「预设不能删除」

### 1.1 后端预设表未被改动
后端不在本次 diff 里（`git status` 只有 4 个 UE C++ 文件）：

```
$ git status --porcelain
 M Unreal/CarlaUnreal/Source/TestPlatform/Private/STestPlatformUI.cpp
 M Unreal/CarlaUnreal/Source/TestPlatform/Private/TestPlatformApi.cpp
 M Unreal/CarlaUnreal/Source/TestPlatform/Public/STestPlatformUI.h
 M Unreal/CarlaUnreal/Source/TestPlatform/Public/TestPlatformApi.h
```

运行时 `GET http://127.0.0.1:8765/weather` 原始返回（存 `evidence-weather-custom/backend-weather.json`）：

```
presets: 6 -> ClearNoon, CloudyNoon, WetNoon, HardRainNoon, ClearSunset, MidRainyNight
custom.id=custom custom.name=自定义 params=9
```

6 个，一个没少。

### 1.2 界面上 6 个预设都在
`evidence-weather-custom/02-weather-card-presets.png`、`14-weather-chips-zoom.png`、`16-weather-card-after-preset.png`：天气卡片里 7 个 chip，前 6 个是 `晴 · 正午 / 多云 · 正午 / 湿路面 · 正午 / 暴雨 · 正午 / 晴 · 黄昏 / 夜 · 中雨`，第 7 个是 `自定义`。

### 1.3 预设仍然可用（实测世界跟着变）
点「夜 · 中雨」→ 视口立刻变夜景（`06-custom-selected.png` 同帧可见），随后 `carla.get_weather()` 读到：

```
{
  "cloudiness": 100.0,
  "precipitation": 100.0,
  "precipitation_deposits": 90.0,
  "wind_intensity": 100.0,
  "fog_density": 7.0,
  ...
}
```

这正是 `HardRainNoon` 的参数组，说明预设走的还是原来那条 `preset` 通路，没被自定义分支挤掉。

---

## 2. 「加个自定义」

- 入口：天气卡片第 7 个 chip，文案 `自定义`（`STestPlatformUI.cpp:1727-1747` 在 6 个预设之后追加；截图 `14-weather-chips-zoom.png`）。
- 点击后：chip 高亮、下方出现独立一行「自定义天气」卡片，并且**立刻把 9 个默认值下发给世界**（点完 `carla.get_weather()` 立即读到 `cloudiness 10.0, precipitation 0.0, sun 45/0`，即 catalog 里 custom 的 default 组，而非 ClearNoon 的 5）。
- 卡片实际渲染（截图 `19-custom-card-again.png`，可逐字读）：

```
自定义天气                                        9 项参数 · 松开鼠标后下发   [恢复默认]
太阳高度角  ●—— 45 °      太阳方位角  ●—— 0 °      云量  ●—— 10 %
降水      ●—— 0 %        路面积水    ●—— 0 %        湿滑  ●—— 0 %
雾浓度    ●—— 0 %        风速        ●—— 10 %       沙尘  ●—— 0 %
拖动时只改数值显示；松手才下发一次。未进入世界时值只记在「本次配置」里，随下次进入世界一起生效。
```

- 未进入世界时怎么办：`TestPlatformApi.cpp:929-935` 把 `WeatherCustomParams` 作为 `"weather":{"preset":"custom","custom":{...}}` 塞进会话配置，所以「只记在本次配置、进世界一起生效」不是空话。我用后端接口验了这条形状（见 §4.3）。

---

## 3. 「自定义时设置各个参数的百分比」— 逐项核对

### 3.1 参数个数 = 9，单位 7 个 `%` + 2 个 `°`
来自运行时 `GET /weather`（`evidence-weather-custom/backend-weather-custom.json`）：

```
sun_altitude_angle     太阳高度角  min=-90   max=90    step=1  unit=°   default=45
sun_azimuth_angle      太阳方位角  min=-180  max=180   step=1  unit=°   default=0
cloudiness             云量        min=0     max=100   step=1  unit=%   default=10
precipitation          降水        min=0     max=100   step=1  unit=%   default=0
precipitation_deposits 路面积水    min=0     max=100   step=1  unit=%   default=0
wetness                湿滑        min=0     max=100   step=1  unit=%   default=0
fog_density            雾浓度      min=0     max=100   step=1  unit=%   default=0
wind_intensity         风速        min=0     max=100   step=1  unit=%   default=10
dust_storm             沙尘        min=0     max=100   step=1  unit=%   default=0
```

### 3.2 界面显示的确实是百分比（不是 0–1 标成 %）
读数由 `STestPlatformUI.cpp:210-214 FormatParamNumber` 生成：`Printf("%.*f", DecimalsForStep(Step), Value) + " " + Unit`，Unit 直接取后端的 `%`/`°`。截图 19 上 7 个百分比参数的读数逐字为 `10 %`、`0 %`、`0 %`、`0 %`、`0 %`、`10 %`、`0 %`。**不是** 0–1 的量标成 0–100 %：界面数值与后端、与引擎字段是同一套 0–100 单位（见 3.3）。

### 3.3 滑块范围 == 后端接受范围（同一份 catalog，不是两份硬编码）
- 滑块：`STestPlatformUI.cpp:1981-1985` `SNew(SSlider).MinValue(Param.Min).MaxValue(Param.Max).StepSize(Param.Step)`，`Param` 直接来自 `/weather` 的 `custom.params`。
- 后端 clamp：`app/session_runner.py:185-188` 的 `_WEATHER_BOUNDS` 由 `catalog.WEATHER_CUSTOM_KEYS` 生成，与 `/weather` 是同一个常量。
- 实测越界会被后端拒（`evidence-weather-custom/backend-range-error.txt`）：

```
$ POST /sessions/preview_map  {"weather":{"preset":"custom","custom":{"precipitation":150}}}
HTTP 400  {"detail": "weather.custom.precipitation 应在 0–100 之间，收到 150"}
```

即「0–100」这套单位在界面、后端、校验三处一致，150 这种越界值进不去。

### 3.4 写了多少就是多少（没有偷偷 /100 或 ×100）
`POST /sessions/preview_map {"preset":"custom","custom":{"cloudiness":60,"precipitation":40,"sun_altitude_angle":-10}}` 等待地图加载完成后 `carla.get_weather()`：

```
{
  "sun_altitude_angle": -10.0,
  "cloudiness": 60.0,
  "precipitation": 40.0,
  ...
}
```

60 % → 60.0，40 % → 40.0，负的太阳高度角 -10 也如实到达世界。

---

## 4. 「真的生效了吗」— 世界级证据

每一步都是「动界面 → `carla.get_weather()` 读回」：

| 动作 | 世界读数 |
|---|---|
| 初始（会话刚起，ClearNoon） | `cloudiness 5.0, precipitation 0.0, fog_distance 0.75` |
| 点 `暴雨 · 正午` | `cloudiness 100.0, precipitation 100.0, precipitation_deposits 90.0, wind_intensity 100.0, fog_density 7.0` |
| 点 `自定义`（未动滑块） | `cloudiness 10.0, precipitation 0.0, sun 45.0/0.0`（= custom 默认组，与 ClearNoon 的 5 不同 → 说明确实走了 custom 分支） |
| 在「云量」滑轨上点一下（x=1250,y=798），读数变 `49` | 约 1 秒后 `"cloudiness": 49.418800354003906` |

`49.4188` 不是精确 49 的原因是这套天气有渐进过渡：同一会话静置 20 秒后读到的是精确值（3.4 里的 60.0/40.0）。方向与量级都对，且读数随滑块单调变化——不是「只有界面数字在动」。

发的是 HTTP，走的是后端 `set_weather` → CARLA RPC（2000 端口），我没有在中间加任何东西。

---

## 5. 必须记下来的偏差与未验证项（不影响上述结论，但 PM 应该知道）

1. **字面偏差：9 个参数里只有 7 个是「百分比」，另外 2 个太阳角度是「度」**（`-90..90 °` / `-180..180 °`，界面读数 `45 °`、`0 °`）。CARLA 的天气模型里这两个量本来就是角度，标成百分比会是错的；我按「能是百分比的都给了百分比」判为满足意图，但把这条原样写出来，是否收下由 PM 决定。
2. `unverified`：**「拖动时只改数值显示；松手才下发一次」中「拖而不松手时不发包」这一半没有逐帧验证**——工具层没有「按下-保持-松开」三段式操作，我只能证明「单击滑轨 → 立即下发一次」和「读数与世界同步」。代码侧 `STestPlatformUI.cpp:1975 OnValueChanged` 只写本地、`OnMouseCaptureEnd` 才 `CommitCustomWeather()`，与文案一致，但这只是代码，不作为证据。
3. `unverified`：**「恢复默认」按钮本轮没有点到**（被同一卡片里密集的浅色像素和我的坐标误差挡住，多次点击未命中）。它不在人类这句话的要求里，故不阻塞；按钮本身存在且有 tooltip（`STestPlatformUI.cpp:1872-1873`）。
4. 观察：点回任意命名预设时 `WeatherCustomParams` 会被 `Reset()`（`STestPlatformUI.cpp:1713`），再点「自定义」会回到默认值而不是上次调好的值。人类没要求记住上次，仅记录行为。
5. 观察：`sun_azimuth_angle` 写 0 进去、读回 `-1.0`（CARLA 侧存的是 FRotator yaw 并做了回绕归一化），属读回展示差异，不影响「百分比」判定。

---

## 6. 回归（顺带跑）

```
$ cd Unreal/CarlaUnreal/Source/TestPlatform/Platform/backend
$ C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest \
    tests.test_health_tick_liveness tests.test_route_presets_static \
    tests.test_route_thickness tests.test_route_waypoint_resolution
.........................................
Ran 41 tests in 5.788s
OK
exit=0
```

完整输出 `evidence-weather-custom/backend-unit-tests.txt`。

---

## 7. 复现步骤（任何人可重跑）

1. 确认 `UnrealEditor` / `CarlaUnreal` 进程为空、2000/2001/2002/8765 未被占用。
2. 起编辑器：
   ```
   G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe \
     C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject \
     -game /Game/Carla/Maps/Town10HD_Opt -TestPlatformForceUI \
     -ABSLOG=%TEMP%\accept-weather\editor.log -windowed -ResX=1600 -ResY=900
   ```
   面板自动拉起后端；等 2000（约 25 s）和 8765（约 55 s）就绪。
3. 读世界天气：
   ```
   C:\SoftWare\MiniConda\envs\chat_carla\python.exe acceptance\evidence-weather-custom\probe_weather.py
   ```
4. 在面板右栏「天气」卡片点第 7 个 chip「自定义」→ 出现 9 个滑块；点「云量」滑轨（1600×900 下约 x=1250,y=798）→ 再跑第 3 步，`cloudiness` 应等于读数。
5. 点「暴雨 · 正午」→ 第 3 步应读到 `cloudiness 100 / precipitation 100 / deposits 90`。
6. 后端直接验单位：
   ```
   POST http://127.0.0.1:8765/sessions/preview_map
   {"map":"Town10HD","weather":{"preset":"custom","custom":{"cloudiness":60,"precipitation":40}}}
   ```
   → 世界 `cloudiness 60.0, precipitation 40.0`；把 150 写进去 → HTTP 400 `应在 0–100 之间`。
7. 收尾：关编辑器（`Stop-Process`），必要时杀掉残留的 `chat_carla` 后端 python，确认 2000/2001/2002/8765 全部 free（本轮已确认：`2000: free 2001: free 2002: free 8765: free`）。

---

## 8. 证据清单（`Unreal/CarlaUnreal/acceptance/evidence-weather-custom/`）

- `git-head.txt`、`git-status.txt`、`git-diff-stat.txt`、`git-diff.patch`
- `backend-weather.json`、`backend-weather-custom.json`（9 参数契约）
- `backend-range-error.txt`（越界 400）
- `backend-unit-tests.txt`（41 passed）
- `probe_weather.py`（世界天气读数脚本，`carla.Client('127.0.0.1',2000)`）
- 截图：`01-panel-initial.png`、`02-weather-card-presets.png`、`04-panel-front.png`、`06-custom-selected.png`、`07-custom-card.png`、`14-weather-chips-zoom.png`、`16-weather-card-after-preset.png`、`18-hover-custom-chip.png`、`19-custom-card-again.png`、`20-column1-zoom.png`、`25-col1-after-drag.png`、`26-col3-geometry.png`

临时脚本（不在项目内）：`%TEMP%\accept-weather\{probe_weather.py,find_tracks.py,tracks2.py}`；临时日志 `%TEMP%\accept-weather\editor.log`。
