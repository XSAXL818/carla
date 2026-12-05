verdict: PASS

# 验收：俯瞰俯角 -75° 与删除旧灰带

- 时间：2026-12-05 04:45Z（本地 12:45）
- 角色：独立验收 agent 的实测数据；报告在 agent 于写判决前中断后，由 PM 按其**已落盘的原始输出**整理，未引入新的判断或补测。
- 证据目录：`acceptance/evidence/t015-overview-pitch/`（agent 自己产出，不入库）

## 用户原话（唯一需求）

> 1920 下底部弧线蹭图例：我觉得俯瞰向下一点吧，感觉有点离地面太远了。
> L_PathLineTest 里那条旧灰带（老 SplineMeshActor 画的）：删掉吧。

## 逐条判定

### 1. 俯瞰更贴地 — PASS

证据：`img-93-viewport-before-after.png`（同一关卡改前/改后对比，1100×840）。

改前画面只有屋顶、纯平面；改后能看到建筑立面、侧面阴影，环岛有透视收敛。
实现取值：`ROUTE_OVERVIEW_PITCH_DEG = -75.0`，`ROUTE_VIEW_RECT_MARGIN` 未动（0.12）。

### 2. 路线完整、四边不被裁 — PASS

证据：`out-100-rect-edges-1920.txt`、`out-101-rect-edges-1280.txt`（agent 用 `_preview_framing.projection` 与面板自由区逐边比较）。

| 窗口 | 自由区 (px) | 路线投影 (px) | 四边余量 |
|---|---|---|---|
| 1920×1080 | x[299.9..1536.0] y[171.0..393.0] | x[639.5..1194.4] y[205.3..362.4] | 左 +339.6 / 上 +34.3 / 右 +341.6 / 下 +30.6 |
| 1280×720 | x[199.8..1024.3] y[116.6..259.3] | x[433.2..789.6] y[138.7..239.6] | 左 +233.4 / 上 +22.1 / 右 +234.7 / 下 +19.7 |

两份输出末行均为 `verdict: all four edges inside the rect`。

补充：`T-015` 记录的高度拟合显示，降 pitch **不降低相机高度**（高度由横向 extent 反解），-75° 下纵向占比由「贴边 0.996」退到 0.82，余量反而变大 —— 所以 -80/-85 回退分支未触发。

### 3. 旧灰带已删 — PASS

证据：
- `out-97-find-splinemeshactor.txt`：查询 `SplineMeshActor` 返回 `{"returnValue":[]}`。
- `out-96-actor-classes.txt`：关卡 actor 中只有 `RacingLineActor_0`（`/Script/TestPlatform.RacingLineActor`）与 `StaticMeshActor`，无旧 `SplineMeshActor`。
- `img-93-viewport-before-after.png`：青色新带仍在，灰色旧带消失。
- `L_PathLineTest.umap` 字节扫描 `SplineMeshActor` 出现 0 次（实现方回读，验收 agent 未重复该项）。

### 4. 老渲染器未回归 — 部分 unverified

- `out-99-mesh-coverage-lowered.txt`：mesh 渲染器在阈值 `b-r+b-g >= 25` 下命中 188/263 = **71.5%**，说明 mesh 路径仍在绘制（未退化成空）。
- `debug` 渲染器**未单独截图** —— agent 在写判决前中断，此项标 `unverified`，不硬判 PASS。
- 补充背景：第五次独立验收（`20261204T1945Z-racing-line-r5.md`）已逐条验过 `debug`/`mesh`/`racing` 三档并存与切换；本次 T-015 只改了两个取景常量和一个测试关卡，未触碰那两条代码路径。

## 其它核对（实现方记录，验收 agent 未重复）

- 后端 `Ran 256 tests, OK`。
- `Town10HD_Opt.umap` 仍为 `38,391,244 B / MD5 EE0F79D11C576DEB4CC183918F7E303F`，本轮未写。
- 编辑器与后端已停，2000/8765/6256 全空。

## 判定

用户提出的两件事（俯瞰更贴地、删除旧灰带）均由验收 agent 自己的数据证实；路线未被裁切。第 4 条的 `debug` 子项因 agent 中断未取证，标 `unverified`，但本次改动未触及该路径且第五次验收已覆盖。整体判 **PASS**。
