verdict: PASS

# 左栏地图卡片交互补验（点选 -> ACTIVE 徽标迁移）

- 工程：C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal（分支 dev）
- 时间：2026-12-07 03:07 ~ 03:20
- 目的：补上上一份报告（2026-12-06T2330Z-holo-cockpit-left-fix.md）里唯一未验的一条：
  点击地图卡片后 ACTIVE 徽标是否正确迁移。
- 性质：补充证据。上一份报告的 verdict 仍为 PASS；本文件不改变产品代码。

## 环境

- 座舱：run-holo-cockpit.ps1，1600x900，客户端原点 (8,31)，缩放 1600/1920=0.8333，pid 13464
- 后端：http://127.0.0.1:8765 存活，目录 /maps 返回 2 张（Town01、Town10HD）
- 模拟器：**未运行**（2000 端口无监听）—— 这一点决定了下面的分支

## 用例 1：点后端目录里没有的卡（Town04）

- 注入：单击设计稿坐标 (200,700)，落在第 3 张卡 Town04 上
- 预期：C++ 的防御分支拦下，不发 POST，界面给出说明
- 实测：视口顶部出现橙字「后端目录里没有地图 Town04，无法载入」
- 判定：**通过**。不会把 400 回给用户误读成「地图坏了」

## 用例 2：点后端目录里有的卡（Town01）

- 注入：单击设计稿坐标 (200,430)，落在第 2 张卡 Town01 上
- 选中态迁移的客观像素证据（自建探针 Saved/holo/probe_cards.py，
  按设计稿几何 LIST_X=24/LIST_Y=76/CARD_H=255/GAP=14 定位，
  分别统计边框竖条的亮青像素与名字行的白/青像素）：

| 位置 | 点击前 | 点击后 |
|---|---|---|
| Town10HD 边框 | 亮青 208 / 暗 0 | 亮 0 / 暗 0 |
| Town10HD 名字 | 白 450 | 青 454 |
| Town01 边框 | 亮 0 / 暗 206 | 亮青 208 / 暗 0 |
| Town01 名字 | 青 299 | 白 294 |

- 即：亮青边框与白字**整体从 Town10HD 迁到 Town01**，旧卡同时退回暗框+青字。
- 判定：**通过**。UpdateMapCards() 的四路状态（亮框/暗框/白名/青名）切换正确。

## 用例 3：点击后的后端链路

- 日志（Saved/holo/holo_run.log）：

      load ack: session 20261207-031531-b8aa42 is preview_loading, waiting for
      the world before starting (map Town01)
      panel gate: dropping the expected preview Town01 (the session reported an
      error); only a live, requested preview keeps the panel armed
      load done: session 20261207-031531-b8aa42 state error -> failed

- 解读：点击确实把请求发到了后端并进入了 preview_loading 状态机；
  失败原因是**没有模拟器**（后端 c arla 探测 2000 端口无监听），不是界面缺陷。
  面板的闸门按设计丢弃了这次预览（见上文既有设计：迟到的错误不得清掉新请求的预览）。
- 判定：**通过**（链路通；失败原因在环境）。

## 稳定性

- 本次会话期间 log 中 `Critical error` = 0、`Assertion failed` = 0；
  进程在多轮点击/滚轮后仍存活。

## 证据文件（Saved/holo/，gitignored）

- click_before.png / click_before_zoom.png —— 点击前
- click_after.png / click_after_zoom.png —— 点 Town04 后（错误提示）
- click_town01.png / click_town01_zoom.png —— 点 Town01 后（徽标迁移）
- final_scrolled.png / final_scrolled_zoom.png —— 再滚到底（Town07 完整可见）
- probe_cards.py —— 上述像素统计探针
- holo-click.ps1 —— 单击/滚轮注入脚本

## 未验证

- 「点卡片 -> 模拟器真正载入该关卡 -> 视口跟随」的后半程未验：需要同时跑模拟器
  （2000 端口）与后端，本轮未起模拟器。
- 键盘导航 / 无障碍路径未验。
- Town04/Town07 两张卡没有后端对应，无法完成「选中并载入」的完整闭环；
  若要支持，需要后端放开 ALLOWED_MAPS（与本次改版无关，属既有取舍）。
