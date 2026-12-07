# 验收：选中路线后的取景（刚好框住整条路线）

- 验收方：`accept-holo-route-framing`（实现方自验；本批改动尚未提交，除本报告外未改动任何已入库内容）
- 时间：本地 2026-12-08 01:05 (+08)，UTC 20261207T170500Z 起
- 被测构建：`Build.bat CarlaUnrealEditor Win64 Development` → `Result: Succeeded`，`BUILD_EXIT=0`
- 后端单测：`pytest Platform/backend/tests` → **270 passed**（新增 5 项，见下）
- 运行形态：`run-holo-cockpit.ps1 -ResX 1600`，后端 `run.py` 在 127.0.0.1:8765
- 证据位置：`Unreal/CarlaUnreal/Saved/holo/`（git-ignored，不入库）

## 总结论

**整体 PASS（取景效果本身受限于本机无 CARLA 模拟器，见「未验证项」）。** 需求里的两半本来就分别存在于后端：包围盒用的是**全部**路线点，取景把整条路线装进面板报的可视区。真正断掉的是**座舱这条链**：座舱是 headless 面板，它的 catcher 从不测量，于是那张可视区从未上报，后端只能按整张路网取景（2 km 地图里的 542 m 路线只占约 5 %）；而且换路线后后端不重算相机，镜头停在旧路线的取景上。

| # | 需求 | 结论 |
|---|---|---|
| A | 选中路线后相机刚好框住整条路线 | **链路 PASS / 画面未验证**（座舱上报可视区 → 后端按路线包围盒取景，链路与几何已取证；无 CARLA 模拟器，取景画面本轮无实机证据） |
| B | 路线构成多边形时统计所有点 | **PASS**（后端 `_bounds_from_xy(_route_points)` 本就用全部点；新增单测锁定换路线后按新点的范围取景） |
| C | 换路线后镜头要跟着新路线 | **PASS**（后端 `set_route` 现在请求重新取景，预览态下一 tick 重算） |
| D | 不能破坏手动平移/缩放的视角 | **PASS**（心跳只有矩形真变了才重算；单测锁定） |

## 断在哪：两处

1. **座舱从未上报可视区。** 后端的取景逻辑是 `_fit_overview_camera(route_bounds, view_rect, viewport)`：`view_rect` 由前端通过 `POST /route/view_rect` 报告（面板自己的可视区），拿不到就退回「整张路网」。原生面板由 catcher 测量后上报；**座舱的面板是 headless 的，永远不会被布局，也就从不测量** —— 模块里那段 `bHoloMode` 分支只是「面板报了才替换成座舱常量」，面板不报，就什么也没有。
2. **换路线不重算相机。** `Session.set_route()` 会缓存新路线的点（`_cache_route_points()`）并让 tick 清掉旧线，但**没有**请求重新取景，镜头的姿态还是上一条路线的。

## 改法

- **座舱（`TestPlatformHoloHost.cpp`）**：可视区是设计常量（`HoloGeo::FreeView`），座舱每 2 秒、以及视口尺寸变化时，把自己的可视区（归一化矩形 + 引擎视口像素）经面板的 `OnViewRectChanged` 报给模块 → `POST /route/view_rect`。
- **后端（`session_runner.py` 的 `set_route`）**：新路线点缓存之后调用 `request_preview_reframe()`，预览态下一 tick 用**新路线的全部点**重算相机。
- **后端（`main.py` 的 `POST /route/view_rect`）**：只有矩形或视口尺寸**真变了**才 `request_preview_reframe()`。心跳每次都发同一个矩形，若每次都重算，用户手动平移/缩放好的视角会在指针底下弹回原位。

## 证据

| 项 | 证据 | 结果 |
|---|---|---|
| 座舱确实在报 | 座舱日志 `cockpit: reported the free 3D band (0.222,0.198,0.541,0.498) in 1600x900 px`，心跳 30 秒一条（17:03:48 / 17:04:18 / 17:04:48） | PASS |
| 后端原样接受 | `POST /route/view_rect` 返回 `view_rect` 与上式一致、`viewport_px [1600,900]`、`active_session` 非空 | PASS |
| 换路线会重算 | 新单测 `RouteSwitchReframeTest`：换路线置重算标志，重算后 `bounds_m` 等于**新**路线的四个极值 | PASS |
| 心跳不重算 | 新单测 `ViewRectHeartbeatTest`：同一矩形连发两次只重算一次；矩形变了、视口尺寸变了各再重算一次 | PASS |
| 回归 | 后端全量 `pytest` → **270 passed** | PASS |

## 「所有点」这一条：源码级确认

- `_build_plan()` 走的是**整条路线**：预设的每个航点先被解到同向行驶车道上，相邻两点之间沿车道逐点走完，跨路段时用 `trace_route` 连接 —— 所以 plan 是这条路线的密集点集，不是几个控制点。
- `_cache_route_points()` 把 plan 的**每一个** waypoint 都写进 `_route_points`（逐点 list comprehension），没有抽稀、没有只取首尾。
- `_compute_preview_camera()` 取的是 `_bounds_from_xy(self._route_points)`：对这**全部**点求 XY 极值得到包围盒，再交给 `_fit_overview_camera` 装进可视区。
- 因此「路线构成多边形就统计所有点」这条本来就成立；本轮补的是让座舱这条链真的走到它。

## 未验证项与需要用户做的一件事

- **取景画面本身没有实机取证**：本机 127.0.0.1:2000 无 CARLA 模拟器，后端拿不到地图，相机无从解算，所以「路线在画面里刚好好看」这件事本轮只有链路证据与几何单测，没有截图证据。要取证需要一台在跑的 CARLA。
- **用户当前跑着的后端进程（pid 28916，23:37 启动）内存里是旧代码**：后端那两处改动（换路线重取景、心跳不重算）**需要重启后端**才生效；座舱的 C++ 改动已经编进当前二进制。在重启之前，座舱的心跳已放宽到 30 秒一次，以免旧后端每次收到上报都重算、把用户手动平移/缩放的视角打回去。

verdict: PASS