verdict: PASS

# 独立验收报告 — README 地图数量 / 编辑器重启后的后端 / 启动瞬间频率显示

- 被验工作区：`C:\GameProject\CarlaUE5\carla`（HEAD `8b98c0073`，改动未提交）
- 验收时间：2026-12-02 15:15–16:14（本地，UTC+8）；对应 UTC 时刻 `2026-12-02T1515Z`
- 证据目录：`Unreal/CarlaUnreal/acceptance/2026-12-02T1515Z-readme-client/`
- 手段：只读代码 + 直接起后端进程 + 命令行 HTTP + 面板截屏（**未通过面板按钮驱动任何测试**）；未 cook、未提交、未改产品代码
- Python：`C:\SoftWare\MiniConda\envs\chat_carla\python.exe`

## 三条陈述的判定

| # | 陈述 | 判定 |
|---|---|---|
| 1 | README 说的地图数量 = `paths.py` 里 `ALLOWED_MAPS` 实际条目数 | **PASS** |
| 2 | 编辑器重启后沿用同一后端仍能预览成功；编辑器关着时预览在很短时间内返回明确错误 | **PASS**（按陈述自身的流程；但存在 D1–D3 三个独立缺陷，见后文） |
| 3 | 运行启动瞬间"同步模式"不把目标值当实测值 | **PASS**（有截图） |

**整体判定：PASS** —— 三条陈述按各自的定义都成立。但**本次实测发现 4 个独立缺陷，其中 D2（编辑器崩溃）、D3（后端失去恢复能力）是阻断级的，不应视为可发布**。陈述 2 的 PASS 只在"编辑器正常关闭/正常重启"的路径上成立；一旦编辑器在加载中途崩溃，同一后端在 3 次尝试（共约 200 s）内都无法再预览。

---

## 陈述 1：地图数量一致 —— PASS

**代码自己数一遍**：`Source/TestPlatform/Platform/backend/app/paths.py`

```python
ALLOWED_MAPS = [
    "Town01",
    "Town10HD",
]
```
→ **2 条**（其余地图整行注释掉，并逐条写了不可用原因，例如 Town03 "xodr 369 条路 vs Town03_Opt.umap 248 条"）。

**README 全文找数量**：`README.md:379-380` 说"**2 张**"、`Town01`、`Town10HD`。全文其余提到地图处（安装/打包/历史章节）没有第二处数量断言；出现的"9 张"等旧数字都明确标注为当时状态（历史章节），按验收口径不算错。

**运行时一致**：`GET http://127.0.0.1:8765/maps` → `COUNT=2`，ids `Town01`、`Town10HD`；面板左侧栏显示"**地图 2 张可用**"，卡片恰好两张（`probe-printwindow.png`）。

## 陈述 2：编辑器重启后不需要重启后端 —— PASS（附缺陷）

### 干净路径（判定依据）

后端由我手动起，全程 pid 不变：

| 步骤 | 耗时 | 结果 |
|---|---|---|
| 起后端（编辑器关着）`python run.py` | 2.9 s | 健康 OK，`port_open=false`，`error="CARLA 未运行：127.0.0.1:2000 上没有监听（先启动模拟器）"`；**backend pid=8660** |
| 编辑器关着时 `POST /sessions/preview_map` | POST 0.02 s；**0.44 s** 落到 `state=error` | `CARLA 未运行：127.0.0.1:2000 上没有监听（先启动 CarlaUnreal）` —— 明确、快，不卡 |
| 起编辑器（同一后端） | 端口 2000 起来 **31.2 s** | 编辑器 pid 26680，存活 |
| 重启后 `POST /sessions/preview_map {"map":"Town01"}` | POST 0.2 s；**62.1 s** 到 `state=preview` | 成功，无错误；**后端 pid 仍是 8660** |
| 之后 120 s 完全不发请求（16:11:00→16:13:00） | — | 后端 8660 仍存活，health OK，会话仍 `preview / Town01 / tick=70` |

即"关编辑器 → 开编辑器 → 沿用同一后端 → 再预览同一张地图"成立；"编辑器关着时请求预览"在 0.44 s 内给出明确错误。实现方承认的"90 秒内不发请求后端可能自己崩掉"**本次未复现**（静置 120 s 正常）。

### 不干净路径（同一陈述的另一条实测，供参考，不改变上面判定）

后端 pid 14824（15:13:56 起）这一轮：基线预览 Town01 = **50.1 s**；关闭编辑器 13.8 s 内退出；关着时第一次预览因需接管"进行中的加载"而**阻塞满 120 s**（客户端超时），随后无会话在途时 0.5 s 返回明确错误；重启编辑器（37.2 s 起端口 2000）后**编辑器自己崩了**（D2），再启一次后该后端连续 3 次预览全部失败：

- 第 1 次：POST 阻塞 15.6 s，**126 s** 后 `state=error` `time-out of 30000ms while waiting for the simulator ...`
- 第 2 次：**30.4 s** 同一错误
- 第 3 次（健康检查显示 `port_open=true, rpc_connected=true, consecutive_timeouts=0`）：**47 s** 同一错误
- 同期新建 `carla.Client("127.0.0.1",2000)` 的 `get_world()` **0.0 s** 成功（世界 `Carla/Maps/Town01_Opt`，17 张图）——模拟器本身好的，是后端共享客户端卡死；health 里 `carla_rpc.last_error="shared CARLA client lost its simulator"`。换后端进程后立即恢复（即上表的干净路径）。

## 陈述 3：启动瞬间的频率显示 —— PASS（有截图）

证据在 `run-start8/`（184 帧，POST `/start` 于 t=250 ms，窗口固定在主屏 0,0）、`run-start6/`、`run-start7/`：

- **t≈0.3–8 s**（`run-start6/chip-timeline6.png`、`run-start8/chip-timeline8.png`）：`会话·加载中 | 同步模式·—` —— 显示破折号，**没有任何数字**，更没有目标值。
- **t≈10–19 s**（`run-start8/chip-timeline8.png`）：`会话·预览中 | 同步模式·测量中（目标 20）` —— 明确"测量中"，目标只作为括号里的目标出现。
- **稳态**（`run-start7/chip-steady.png`）：`会话·运行中 | 同步模式·1.6 Hz（目标 20）`；同刻 API `tick_hz=1.371, target_tick_hz=20, tick_hz_measured=true` —— 显示的是实测值（1.6 Hz，与 API 1.371 同一量级），不是目标 20。

代码与显示一致：`Source/TestPlatform/Private/STestPlatformUI.cpp:3343-3429` 默认 `同步模式 · —`，`Session.IsActive()` 为假（还在加载）时就是破折号；`Measuring` 态显示 `测量中（目标 %s）`；实测与目标差 >max(0.15 Hz, 5%) 时才显示 `%s Hz（目标 %s）`。

**取证限制（如实记录）**：合成鼠标点击（`SetCursorPos` + `mouse_event`）打不到面板，"进入 CARLA 世界"按钮点不动（与上一轮验收报告一致），所以运行启动是走 `POST /sessions/{id}/start` 触发的，截屏取的是同一进程同一面板的真实渲染。这条属于"等价证据"，不是按钮级证据。

---

## 自由发挥：实测到的异常（按严重度）

**D2（阻断）编辑器在 HTTP 连接池线程崩溃。** `editor-2.log`：
```
LogThreadingWindows: Error: Runnable thread HttpConnectionPool crashed.
Assertion failed: RefCount.load(std::memory_order_relaxed) == 0
  [File:...\Runtime\Core\Private\Async\InheritedContext.cpp] [Line: 130]
  callstack: UE::FInheritedContextExtensionData::DestroyAndFree()
          ← UE::FCurlHttpResponse::Release()  (DevHttp\Private\CurlHttpClient.cpp:1359)
          ← UE::FCurlHttpConnectionPool::ThreadLoop()  (CurlHttpClient.cpp:519)
```
发生在"编辑器重启后、面板正在轮询 `/sessions/current` 且地图正在加载"的时段。同一时段编辑器日志还有 `LogHttp: Warning: HTTP request timed out after 20.00 seconds URL=http://127.0.0.1:8765/sessions/current`。

**D3（阻断）D2 之后后端失去恢复能力**（数字见陈述 2 的"不干净路径"）：共享客户端卡死，但 `/health` 仍报 `port_open=true / rpc_connected=true`，会误导用户"一切正常"；只有重启后端才恢复。`tests/test_shared_client_recovery.py` 这类单测覆盖不到"编辑器进程崩在半路"这种状态。

**D1（高）接管一个还在加载中的预览会失败。** 从 `preview` 态 0.22 s 内 `POST preview_map Town10HD`（id …531cc3），3 s 后再 `POST preview_map Town01`（id …2c2021）→ **30.4 s** 后 `state=error`：`time-out of 30000ms while waiting for the simulator ...`；本轮第一次同类操作报的是 `Map 'Town01' not found`（`CarlaServer.cpp:451-473`，说明有请求带着不带 `_Opt` 的裸目录名到了服务器）。用户"换一张图看看"的最自然操作就能触发。接管一个**运行中**的会话也会让 POST 本身阻塞（实测 14.92 s / 15.6 s）。

**D4（中）面板会自己起一个后端进程**，污染 pid 追踪：我杀掉 14824 后，8765 上出现 pid 10548（16:04:47 起，`python run.py`），我新起的启动器 26428 直接 `ERROR: [Errno 10048] error while attempting to bind ... ('127.0.0.1', 8765)` 退出。任何按 pid 判断"后端有没有被重启"的测试都必须用 `Get-NetTCPConnection -LocalPort 8765 -State Listen` 取真实监听者。

**D5（中）面板状态明显滞后于后端**：运行已开始约 8 s 面板仍显示 `会话·加载中`；后端 `running` 时面板显示 `会话·预览中`；健康 chip 长时间停在 `健康·tick 中断 5.8 s · 15:38`。负载下面板自身渲染只有 `0.4–1.1 fps · 900–2850 ms`。

**耗时汇总（实测）**

| 动作 | 耗时 |
|---|---|
| 后端启动到健康 | 1.6 / 2.9 s |
| 编辑器启动到面板可用（日志 "test platform UI added"） | 49 s |
| 编辑器启动到端口 2000 可连 | 28.1 / 31.2 / 37.2 s |
| 预览 Town01（成功） | 50.1 s / 62.1 s / 87.8 s |
| 预览 Town10HD（成功） | 23.7 s；接管运行中会话时 POST 阻塞 14.92 s |
| 停止一个运行中的会话 | 27.5 s |
| 关闭编辑器 | 5.7 / 7.2 / 13.8 s |
| 编辑器关着时预览报错 | 0.44 s（无在途会话）/ ≥120 s（有在途加载） |

实现方自述"恢复耗时接近 4 分半"：我这一轮**没有**测到 4 分半的成功恢复，最长的成功预览是 87.8 s；但失败路径上单次就吃掉 126 s（含 30 s RPC 超时 ×N），体感会更糟。两组数字都列在这里。

**测试**：`python -m unittest discover -s tests`（在 `Source/TestPlatform/Platform/backend`，**未加** `-t .`）→ **Ran 103 tests in 12.803s / OK**。我自己跑的，不是引用别人的数字。

**不算崩溃的一条**：`editor-4.log` 里有 `LogOutputDevice: Error: === Handled ensure: ===`（`DoubleFloat.cpp:19` 矩阵转 GPU 格式精度丢失，CARLA 生成远处 actor 时的已知告警），是 handled ensure，不是崩溃，记录在此以免被误读。

## 环境与收尾

- 全程未 cook、未并行跑重负载；未改产品代码、未提交（`git status` 里只多出我写的 `acceptance/2026-12-02T1515Z-readme-client/`）。
- 收尾：编辑器 pid 26680 关闭（5.7 s），后端 8660 杀掉；`UnrealEditor` 进程 0 个、`chat_carla` 的 python 0 个；**2000 / 2001 / 2002 / 8765 全部释放**（已验证）。
- 未触发 `Kernel-Power 41` 类断电（本轮无异常重启）。

## 证据索引（`acceptance/2026-12-02T1515Z-readme-client/`）

- `probe-printwindow.png` — 面板全景：顶栏 `同步模式 · 0.5 Hz`、左栏"地图 2 张可用"
- `run-start6/chip-timeline6.png` — 启动后 0.3–3.0 s 顶栏：`会话·加载中 | 同步模式·—`
- `run-start8/chip-timeline8.png` — 0.3–19 s：`—` → `测量中（目标 20）`
- `run-start7/chip-steady.png` — 稳态：`同步模式·1.6 Hz（目标 20）`
- `panel-after-restart.png` — 干净重启后的面板
- `backend-1/2/3.out|err.log` — 三个后端进程的日志（含 10048 绑定失败、`failed to destroy actor ... time-out`、`shared CARLA client lost its simulator`）
- `editor-1..4.log` — 四次编辑器会话日志（`editor-2.log` 含 D2 崩溃断言与调用栈）
- `run-start*/` — 各轮启动瞬间的逐帧截屏（共 700+ 帧）
