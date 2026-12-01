# 验收：进入配置页面前先起后端、等后端就绪再进配置页

- **Verdict: PASS**
- 验收人：accept-start-gate（独立验收，不读实现报告、不读 diff 结论）
- 时间：2026-12-01 20:36Z–21:02Z（本地 12-01 20:36–21:02）
- 被测对象：工作区未提交改动（`Source/TestPlatform/**` 5 文件 + `Tests/TestPlatform/BackendStartState.test.cpp`），编译后跑真实编辑器取证
- 证据目录：`acceptance/evidence-backend-start-gate/`

用户原话（验收基准）：

> 改成在进入配置页面前就把后端启动后，等后端启动了再进入配置页面

> 后端起不来时要能看出来、能重试，不能死等。

---

## 0. 结论摘要

| 项 | 结果 | 关键证据 |
|---|---|---|
| 门挡住配置页（后端 + CARLA 都不起） | PASS | `s2a-gate-t0.png` / `s2b-gate-t8.png`，秒数 2.7 s → 11.3 s |
| 放行（手工起后端，不点重试） | PASS | `s2-editor.log:2523`，`s2f-gate-released.png`，9 图/18 车/6 天气 |
| 失败态 + 三动作 + 之后自愈 | PASS | `s2-editor.log:2304`，`s2c-gate-red.png`，`s2-editor.log:2523` |
| 运行中掉线 → 回门 → 自恢复 | PASS（附观察 O1） | `s2-editor.log:3325/3359/3721`，`s2g-drop-12s.png` |
| 编译 `Result:` | PASS | `build-editor-20261201-204134.log:67` `Result: Succeeded`、`:261` `Result: Succeeded` |
| 门外状态机自测 | PASS | `test-gate-state.log`，12 case 全 PASS，`OK (0 failing checks)` |
| 后端套件 | PASS | `test-backend-unittest.log`，`Ran 64 tests` / `OK` |
| 放行条件是否「/health **且** catalog」 | PASS（真 AND，双向实证） | §3 |
| 冷启动 vs 45 s 超时窗口 | PASS（实测 6.5 s ≪ 45 s，默认配置不会先红后自愈） | §4 |

未验证项（如实标注）：三个按钮的**点击本体**（本会话无输入注入手段），见 §6。

---

## 1. 编译（自己跑的）

```pwsh
cd C:\GameProject\CarlaUE5\carla
cmake --build Build --target carla-unreal-editor    # tee -> acceptance/evidence-backend-start-gate/build-editor-20261201-204134.log
```

原文（`build-editor-20261201-204134.log`）：

```
65: Output binary: C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Binaries\Win64\CarlaUnreal.exe
67: Result: Succeeded
68: Total execution time: 94.31 seconds
259: Output binary: G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe
261: Result: Succeeded
262: Total execution time: 86.97 seconds
```

- `carla-unreal`（game）目标重编了 TestPlatform 的 8 个 action，含 `Module.TestPlatform.gen.cpp` / `TestPlatformModule.cpp` / `STestPlatformUI.cpp`。
- 编辑器目标只重编 Carla 插件 4 个 action：`Binaries\Win64\UnrealEditor-TestPlatform.dll`（1015296 B，2026-12-01 20:28:47）已比源码新（`STestPlatformUI.cpp` 20:27:55、`TestPlatformModule.cpp` 20:27:46），UBT 判为 current —— 这是 UBT 的正常判定，不是漏编。
- 构建前按要求确认：无 `UnrealEditor`/`CarlaUnreal` 进程，2000/2001/2002/8765/6256/8000 端口空。
- 验收期间**没有改任何产品代码**：`git status --short` 收尾时仍只列出实现方那 6 个 `M` + 本次新增的 `?? Unreal/CarlaUnreal/acceptance/evidence-backend-start-gate/`。超时常量未动（S1 已意外覆盖默认路径，见 §2.1；失败态由 auto-start off + 后端缺失自然触发，无需缩短超时）。

---

## 2. 门挡住配置页 / 放行 / 失败态（会话 S2：`TestPlatform.BackendAutoStart 0`，后端全程不来）

启动命令（`launch-editor.ps1`，未走 `run-editor-lowquality.ps1`——那个脚本自己会先探测 `/health` 并 `Start-Process python run.py`，会污染「后端不起」的测试）：

```
UnrealEditor.exe <...>\CarlaUnreal.uproject -game -windowed -ResX=1280 -ResY=720 -nosound
  -TestPlatformBackend=http://127.0.0.1:8765
  -ExecCmds=TestPlatform.BackendAutoStart 0,sg.ViewDistanceQuality 0,...,t.MaxFPS 30,stat fps,stat unit
  -ABSLOG=...\acceptance\evidence-backend-start-gate\s2-editor.log
```

### 2.1 门确实挡住（地图列表 / 主车路线 / 主车类型 / 右侧配置栏都不可见）

```
s2-editor.log:1932  [2026.12.01-12.51.54:287][  1]LogTestPlatformUI: backend gate: opened 0.3 s after panel construction (health=down catalog=empty auto-start=off); the config page stays hidden until both answer
s2-editor.log:1933  [2026.12.01-12.51.54:292][  1]LogTestPlatform: TestPlatform: backend auto-start disabled (UTestPlatformSettings.BackendAutoStart=true / TestPlatform.BackendAutoStart=0); waiting for the backend to be started by the user (an already answering backend is still adopted)
s2-editor.log:2055  [2026.12.01-12.52.06:724][373]LogTestPlatform: no /health answer on http://127.0.0.1:8765; backend auto-start is off, not spawning run.py
```

截图（PrintWindow `hwnd,hdc,3`，client-only）：

- `s2a-gate-t0.png`（20:52:04）：整屏只有门 + 顶栏 + 右侧 `stat` 叠加。门内容为
  标题「正在启动后端」，阶段行「等待后端应答… **2.7 s**」，「后端地址 http://127.0.0.1:8765」，
  说明「后端自动启动已关闭（BackendAutoStart / TestPlatform.BackendAutoStart），需要你启动它；起来之后这个页面会自己打开，不用刷新。」，
  三个按钮「重试 / 手动启动 / 日志位置」。
  顶栏在：`服务器 · 未知`、`健康·后端未运行`、`会话·未知`、`同步模式`、`29 fps · 34.7 ms`、`载入预设`、`进入 CARLA 世界`。
- `s2b-gate-t8.png`（实拍间隔 ~8 s）：同一页面，阶段行「等待后端应答… **11.3 s**」。
  → **秒数在走**（2.7 s ≠ 11.3 s，与 8 s 实拍间隔一致，含 ~0.6 s 截图开销）。
- 两张图里 **左侧地图列表、主车路线、主车类型、右侧配置栏全部不可见**；顶栏（fps、健康 chip）仍在，符合要求：门只挡配置内容、不挡全局栏。

补充：门上方还打印了「后端地址 http://127.0.0.1:8765」，健康 chip 显示 `健康·后端未运行` 与门一致。

### 2.2 失败态：45 s 后转红，三个动作都在

```
s2-editor.log:2304  [2026.12.01-12.52.39:523][357]LogTestPlatformUI: Warning: backend gate: process-not-up after 45.2 s (health=down catalog=empty); staying red until /health answers *and* the catalog loads
```

截图 `s2c-gate-red.png`、`s2d-gate-red-5s.png`（间隔 5 s，没有「重试」类自愈迹象）：

- 标题「后端没有就绪」；
- 提示「点「重试」重新发起启动；或点「手动启动」自己开一个终端跑 launch.ps1；「日志位置」会写出窗口标题与命令。」；
- 红字结论「后端进程没有起来：45 秒内 http://127.0.0.1:8765 没有应答。」；
- 三个动作 **重试 / 手动启动 / 日志位置** 都可见、都可点；
- 配置页仍全隐藏，顶栏仍在。

超时是 45.2 s（不是 20 s），与 `STestPlatformUI.h` 的 `BackendStartTimeoutSeconds = 45.0` 一致，也是「不能死等」的边界。

### 2.3 手工起后端 → 门自己放行（没点重试）

```
# 20:53:06.34 起：Source\TestPlatform\Platform\backend\launch.ps1 -Port 8765
s2-editor.log:2520  [2026.12.01-12.53.09:758][264]LogTestPlatformUI: backend health answered: reachable 75.8 s after panel construction
s2-editor.log:2522  [2026.12.01-12.53.10:029][272]LogTestPlatformUI: backend adopted: catalog ready with 9 maps, 76.1 s after panel construction
s2-editor.log:2523  [2026.12.01-12.53.10:040][272]LogTestPlatformUI: backend gate: released after 75.7 s with 9 maps (the red state had been showing); config page shown
```

`(the red state had been showing)` 是面板自己写进日志的——**红态也会自愈，不需要点重试**。

放行后配置页不是空的（`s2f-gate-released.png`，另 S1 `s1a-config-released.png` 同）：

- 左：「地图 9 张可用」，Town01…Town05 卡片各带「122 条道路 / 20 个路口 / 4 条预设」等；
- 中：「主车路线」5 个 tab（循环/直线/转弯/十字路口…）+「主车类型」9 张车卡（Tesla Model 3 / Lincoln MKZ / Audi TT / Mercedes Coupé / Nissan Patrol / Dodge Charger / MINI Cooper / Kia Niro / Fuso Mitsubishi）；
- 右：「天气 CARLA 预设」晴·正午 / 多云·正午 / 湿路面 / 暴雨 / 晴·黄昏 / 夜·中雨 / 自定义，以及智驾算法、运行设置；
- 顶栏：`服务器 127.0.0.1:2000 · 未知`、`健康·正常`、fps `30 fps · 33.3 ms`。

后端 API 侧实测（S3 收尾时同一后端）：

```
/maps     -> 200, maps=9  names=Town01,Town02,Town03,Town04,Town05,Town06,Town07,Town10HD,Town_C
/vehicles -> 200, vehicles=18
/weather  -> 200, presets=6  ids=ClearNoon,CloudyNoon,WetNoon,HardRainNoon,ClearSunset,MidRainyNight
```

与 UI 显示的 9 张地图、6 个天气预设一致。

---

## 3. 「放行条件是否 /health 可达 **且** catalog 已加载」——真 AND（会话 S3）

构造：起一个**半坏**替身后端（`fake_health_server.py`），`/health` 回 200，其余端点全部回 500。

```
# fake 探针
/health -> 200
/maps -> FAILED 500
/vehicles -> FAILED 500
/weather -> FAILED 500
```

面板反应（`s3-editor.log`）：

```
1932: [2026.12.01-12.57.43:060][  1] backend gate: opened 0.3 s after panel construction (health=down catalog=empty auto-start=off)
1934: [2026.12.01-12.57.43:175][  5] backend health answered: reachable 0.4 s after panel construction
1937: [2026.12.01-12.58.28:175][355] Warning: backend gate: catalog-not-loaded after 45.1 s (health=up catalog=empty); staying red until /health answers *and* the catalog loads
```

- `s3b-health-only-9s.png`：顶栏 `健康·正常`（chip 认为后端是好的），门仍写着「正在启动后端 / **正在加载地图与车辆清单… 10.6 s** / 后端已应答，正在读取地图、车辆与算法列表。」，**门没开、配置页仍隐藏**；同一时刻 `grep 'gate: released'` 计数为 0。
- `s3c-catalog-red.png`：45 s 后转红，「后端进程已经启动，但 45 秒内没有拉到地图与车辆清单（读 http://127.0.0.1:8765 没有成功）。」，三动作仍在，顶栏还是 `健康·正常`。

反向（`/health` 死、catalog 已就绪）也有实证：S2 掉线时 `catalog=loaded`（`IsReady()` 粘性）但 `health=down`，门照样红——

```
s2-editor.log:3325  backend gate: opened 204.3 s after panel construction (health=down catalog=loaded auto-start=off)
s2-editor.log:3656  Warning: backend gate: process-not-up after 45.2 s (health=down catalog=loaded); staying red until /health answers *and* the catalog loads
```

代码侧与实测一致：`STestPlatformUI.cpp:3681-3682` 的 `bGateShouldBeUp = bGateEligible && !(bReachable && bReady)`，`IsBackendReachable() = HasBackendAnswer() && IsBackendResponding()`，`IsBackendReady() = Api->IsReady()`（`TestPlatformApi.h:355-356`，语义是「catalog 载入过一次」）。**结论：两个条件缺一不可，不是只要 `/health`。**

换真后端后放行：

```
s3-editor.log:1965  [2026.12.01-12.58.57:414][232] backend adopted: catalog ready with 9 maps, 74.6 s after panel construction
s3-editor.log:1966  [2026.12.01-12.58.57:426][232] backend gate: released after 74.3 s with 9 maps (the red state had been showing); config page shown
```

截图 `s3d-released-from-catalog-red.png`。

---

## 4. 冷启动从「启动」到「配置页出现」要多久 / 是否超过超时窗口

实测（两次独立路径）：

| 场景 | 起点 → 放行 | 明细 |
|---|---|---|
| 默认路径（auto-start 走 `wt.exe` + `launch.ps1`，后端原本不存在） | **6.5 s** | `s1-editor.log:1951` gate opened 0.3 s → `:2029` reachable 6.5 s → `:2031` catalog 9 图 6.7 s → `:2032` released 6.5 s |
| 手工 `launch.ps1 -Port 8765`（后端原本不存在） | 3.4 s 到 `/health`，3.7 s 到 catalog | S2 20:53:06.34 起进程 → `12.53.09:758` reachable → `12.53.10:029` catalog ready → `12.53:10:040` released |

**结论：默认配置下冷启动 6.5 s，远低于 45 s 窗口，不会出现「先看到红色失败态再自愈」。** 因此这一项不违背用户原话。（要出现红态，必须后端进程压根不起来——S2 的 45.2 s 红态就是这种；或者 `/health` 通但 catalog 拉不到——S3 的 45.1 s 红态。）

---

## 5. 运行中掉线（会话 S2，auto-start off）

```
# 20:54:17.56 杀掉 8765 的 listener（python），20:54:19.19 端口释放
s2-editor.log:3306  [2026.12.01-12.55:16:149][341] tick liveness: 60.1 s game-thread gap ended (state preview, no session was running); asking the backend whether it was up across the gap before keeping a trace
s2-editor.log:3325  [2026.12.01-12.55:18:284][396] backend gate: opened 204.3 s after panel construction (health=down catalog=loaded auto-start=off); the config page stays hidden until both answer
s2-editor.log:3359  [2026.12.01-12.55:24:249][575] tick liveness: 60.1 s game-thread gap was followed by a backend that does not answer (...); this is a backend outage, not a tick interruption
s2-editor.log:3656  [2026.12.01-12.56:03:525][753] Warning: backend gate: process-not-up after 45.2 s (health=down catalog=loaded); staying red until /health answers *and* the catalog loads
# 20:56:08.98 手工再起后端
s2-editor.log:3721  [2026.12.01-12.56:12:526][ 23] backend gate: released after 54.2 s with 9 maps (the red state had been showing); config page shown
```

- `s2g-drop-12s.png`：门回来了（「正在启动后端 / 等待后端应答… 11.5 s」+ 一行「上次：后端进程没有起来：45 秒内 http://127.0.0.1:8765 没有应答。」）。
- `s2h-recovered.png`：手工起后端后配置页回来，底部「后端已就绪，正在进入配置页…」，顶栏 `健康·正常`，截图耗时 1068 ms（游戏线程健康）。
- 同场景在默认配置（auto-start on）下**自己就把后端拉起来了**，无需人工：

```
s1-editor.log:2817  tick liveness: 60.1 s game-thread gap ended ...
s1-editor.log:2828  backend gate: opened 125.7 s after panel construction (health=down catalog=loaded auto-start=on)
s1-editor.log:2839  no /health answer on http://127.0.0.1:8765; spawning run.py (explicit start)
s1-editor.log:2867  backend gate: released after 4.5 s with 9 maps; config page shown
```

**结论：掉线后确实回到门，并且能自己恢复（auto-start on 时 4.5 s 自动；off 时人工起后端后 3.5 s）。** 红态在两次掉线复测中都出现了（`s2g-drop-12s.png` 为掉线后门重启画面，`s2c` 为失败态红画面），因此不涉及「自动恢复太快、红画面截不到」的 unverified 情形；但需注意下面的观察 O1：掉线**被察觉**本身晚了约 60 s。

---

## 6. 测试（自己跑的）

```
# 门外状态机自测
pwsh -NoProfile -File Tests\TestPlatform\run_backend_start_state_test.ps1      -> EXIT=0, OK (0 failing checks)   [test-gate-state.log]
# 后端套件（注意：该环境没有 pytest）
C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest discover -s tests -> Ran 64 tests in 11.392s / OK / EXIT=0   [test-backend-unittest.log]
```

`test-gate-state.log` 12 个 case 全 PASS，含与本任务直接相关者：case 9「failure still showing / reason now the catalog / not raised a second time / not cleared either」、case 11「released at 2 s, backend drops at 5 s → gate lifted / gate back up / waits again / does not invent a failure」、case 12「RequestBackendStart returned false, gate already red → no second raise」。

**未验证**：三个按钮的**点击本体**。本会话对 `-game` 窗口只能用 `PrintWindow` 截图，没有输入注入手段，因此只证明了「三个动作都在、文案与门状态匹配」，并证明 `RequestBackendStart` 这条代码路径本身可用（S1 掉线自愈时自动走过一次 `spawning run.py (explicit start)` 并成功放行）。`手动启动`/`日志位置` 的文案与命令见 `STestPlatformUI.cpp:3152-3195`、`:2974-2990`，但按钮命中区域未点验。

---

## 7. 观察项（不影响本次 verdict，但建议单独立项）

**O1：后端在运行中被杀时，面板游戏线程会卡 ~60 s 才察觉掉线。** 两次独立复测都出现（`s1-editor.log:2817`、`s2-editor.log:3306`，都是 `60.1 s game-thread gap ended`），面板自己的 tick liveness 判定为「backend outage, not a tick interruption」（`s2-editor.log:3359`）。表现是：杀掉后端后约 60 s 内面板画面上还是旧配置页，之后才回到门。这是**有界**的等待，不是无限死等，且用户原话的要求针对的是「后端起不来」，所以不作为本次 FAIL 依据；但它落在「不能死等」的精神边界上，值得单独确认是预览会话的阻塞请求超时还是别的机制。（附带影响：`PrintWindow` 会同步等窗口消息泵，所以我这段的截图也迟到了 ~57 s，这是取证工具的副作用，不是产品行为。）

**O2：放行后面板会立刻恢复上次会话并开始预览加载**（`load ack: session 20261201-205857-21f4db is preview_loading ... map Town10HD`），紧接着地图加载会带来 30–60 s 的帧率骤降（`1.0 fps · 888.7 ms`）。这是既有行为，与本次改动无关，但会让「配置页刚出现时看起来卡」被误当成门没放行。

**O3：`/health` 可达但 catalog 恒 500 时，顶栏健康 chip 显示 `健康·正常` 而门是红的。** 门是对的（两个条件），chip 是另一套判据；两者不矛盾但会让用户困惑，仅记录。

---

## 8. 环境与纪律

- 编辑器单例：三个会话（S1/S2/S3）串行，每次起之前都确认 `Get-Process UnrealEditor,CarlaUnreal` 为空、2000/2001/2002/8765 为空；会话之间 `Stop-Process` 并等进程退出。
- 杀后端：先杀 8765 的 listener pid、再杀 wrapper pwsh，然后轮询确认端口释放（每次 Probe/HTTP 前都会打印 `port 8765 listening`/`false`）；收尾 `ue=0`、`python-on-8765=False`，两个 18:05 启动的 python 与本任务无关（未占 2000/8765）。
- 没有 `git commit`，没有改产品代码，没有改超时常量。
- 中间踩过并记录的装置坑（仅影响测试脚本，不影响结论）：`Start-Process -ArgumentList` 传数组不会给含空格的参数加引号，导致 `-ExecCmds=TestPlatform.BackendAutoStart 0,...` 被拆散、cvar 静默不生效（S1 因此跑成了默认路径，反而成了默认路径冷启动的实测）。

---

## 9. 复现步骤（重跑验收）

1. `cmake --build Build --target carla-unreal-editor`，确认两个 `Result: Succeeded`。
2. 确认无 `UnrealEditor` 进程、2000/2001/2002/8765 无监听。
3. `pwsh -File acceptance\evidence-backend-start-gate\launch-editor.ps1 -Log <log>`（自带 `-ExecCmds=TestPlatform.BackendAutoStart 0,...`）。**注意**：不要用 `tools\run-editor-lowquality.ps1`，它会自己探测 `/health` 并 `Start-Process python run.py`，会让「后端不起」失效；也不要给 `Start-Process` 传 argv 数组。
4. 8 s 内截两帧 `shot.ps1`：门在、秒数在走、配置内容不可见、顶栏在。
5. 等 45 s：`backend gate: process-not-up after 45.x s`，红态三动作在。
6. `pwsh -File Platform\backend\launch.ps1 -Port 8765`（不点重试）→ 60 s 内出现 `backend gate: released ... (the red state had been showing); config page shown`。
7. 失败条件（AND 的实证）：用 `fake_health_server.py` 起 `/health=200`、其余 500 的替身，重复 3–5：应看到 `catalog-not-loaded`，配置页始终不出现。
8. 收尾：`Stop-Process` 编辑器；杀 8765 listener + wrapper 并确认端口释放。

---

## 10. 证据文件

`acceptance/evidence-backend-start-gate/`

- 构建/测试：`build-editor-20261201-204134.log`、`test-gate-state.log`、`test-backend-unittest.log`
- S1（默认路径）：`s1-editor.log`、`s1a-config-released.png`、`s1b-after-kill-3s.png`、`s1c-after-kill-9s.png`
- S2（auto-start off）：`s2-editor.log`、`s2-backend.log`、`s2-backend-2.log`、`s2a-gate-t0.png`、`s2b-gate-t8.png`、`s2c-gate-red.png`、`s2d-gate-red-5s.png`、`s2e-gate-probing-or-catalog.png`、`s2f-gate-released.png`、`s2g-drop-2s.png`、`s2g-drop-4s/6s/8s/10s/12s.png`、`s2h-recovered.png`
- S3（半坏后端）：`s3-editor.log`、`s3-fake.log`、`s3-backend.log`、`s3a-health-only.png`、`s3b-health-only-9s.png`、`s3c-catalog-red.png`、`s3d-released-from-catalog-red.png`
- 装置：`launch-editor.ps1`、`backend.ps1`、`backend-wrapper.ps1`、`fake_health_server.py`
