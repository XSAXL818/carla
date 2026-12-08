# 验收：清掉视口顶部英文横幅与顶栏左上角「字图标」

- 验收方：`accept-holo-corner-cleanup`（实现方自验；本批改动尚未提交，除本报告外未改动任何已入库内容）
- 时间：本地 2026-12-08 02:15 (+08)，UTC 20261207T180625Z 起
- 被测构建：`Build.bat CarlaUnrealEditor Win64 Development` → `Result: Succeeded`，`BUILD_EXIT=0`（4 actions，23.43 s）
- 运行形态：`run-holo-cockpit.ps1`（1600×900 与 1280×720 两轮），后端 `run.py` 在 127.0.0.1:8765
- 证据位置：`Unreal/CarlaUnreal/Saved/holo/`（git-ignored，按仓库规则不入库）

## 总结论

**整体 PASS。** 视口顶部那条英文横幅连同它的梯形底框整条消失，3D 画面直接顶到框线；顶栏左上角的六边形标志与 CARLA / AD SIMULATION MATRIX / 自动驾驶测试平台三行字按用户口径整块清掉，左边只剩状态药丸与「后端目录实时同步」。

| # | 需求 | 结论 |
|---|---|---|
| A | 图片第二块的 3D 英文与框都去掉 | **PASS**（横幅与其梯形底框都不在了，`rm2_vp_top.png` / `rm2_vp_top_1280.png`） |
| B | 左上角的字图标也去掉（口径：整块全删） | **PASS**（六边形标志 + 三行字全没了，`rm2_hdr_left.png`） |
| C | 横幅拿掉后不留残迹 | **PASS**（视口边框上沿原本给横幅留的下凹台阶一并拉直） |

## 定位

两处都不是「一个控件」，而是**贴图里的形状 + UMG 里的文字**各一半，先用贴图裁切确认了这一点（`probe_hdr_left.png` / `probe_vp_band.png`：贴图里只有六边形和梯形带，字不在贴图里）：

| 目标 | 贴图里的部分 | UMG 里的部分 |
|---|---|---|
| 视口顶部英文横幅 | `gen_viewport()` 的 `trapezoid()`（深色梯形底框） | TextBlock **T030**「3D HOLOGRAPHIC DIGITAL TWIN SIMULATION VIEWPORT」 |
| 顶栏左上角字图标 | `gen_header()` 的三条图元（六边形 + 内三角 + 圆点） | TextBlock **T000**「CARLA」、**T001**「AD SIMULATION MATRIX」、**T002**「自动驾驶测试平台」 |

## 改法

- **美术**（`gen_textures.py`）：删掉梯形底框与六边形的三条图元；四处文本的**登记一条没删**（140 个 TextBlock 是索引契约），只打 `hidden` 标记，由 `apply_layout.py` 收成 `Collapsed`。
- **视口边框**（`gen_viewport()`）：边框上沿原本在中间下沉一格（`outer`/`inner` 多边形里那段 `(290,2)→(306,18)→(694,18)→(710,2)`），那正是英文横幅的槽位。横幅去掉后缺口没有用处，上沿拉直 —— 没有标题的框就是直的。
- **运行时**（`TestPlatformHoloHost.cpp`）：加与左栏同一机制的兜底 —— `SetVisible(false)` for `0, 1, 2, 30`，使资产状态与运行时一致。
- 索引未受影响：`T009`「01」、`T010`「空间数字孪生 · 地图矩阵」等仍在原位，热区矩形一行未动（`TestPlatformHoloGeometry.h` 无 diff）。

## 实测

| 步骤 | 证据 | 结果 |
|---|---|---|
| 生成器 | `gen_textures.py` 输出 | `text sequence guard OK (140 blocks, same order)`、`regions 9 texts 140 hotspots 46` |
| 刷资产 | `apply_layout_report.json` | `changed=140 errors=[] saved_wbp=True`；hidden 由 26 条变 30 条（新增 T000/T001/T002/T030）；9 张 brush 仍全部指向正式资产（`R_Viewport` → `T_HoloViewport` 等） |
| 编译 | Build 输出 | `Result: Succeeded`，`BUILD_EXIT=0` |
| 闸门工具单测 | `pytest Platform/tools/tests -q` | 18 passed |
| 引用核查 | 全 `Source/` 搜索被删字符串 | 只剩生成器与 layout 里的**登记**（必须保留）与原生面板自己的窗口标题（`STestPlatformUI.cpp`，与本座舱无关），无其它依赖 |
| 实机 1600×900 | `rm2_full_1600.png`、`rm2_vp_top.png`、`rm2_hdr_left.png` | 英文横幅与梯形框都没有了；视口上沿是一条直线；顶栏左侧只剩药丸与「● 后端目录实时同步」；路线芯片行与其选中态不受影响 |
| 实机 1280×720 | `rm2_full_1280.png`、`rm2_vp_top_1280.png` | 同一状态在该分辨率下同样成立 |

## 资产变更说明

本次共 16 个 uasset 变更，但只有 3 个是真改动，其余是 `apply_layout.py` 重新导入 9 张贴图带来的重存（字节数完全相同）：

- `T_HoloHeader.uasset`：24917 → 22528 字节（图标去掉，变小）
- `T_HoloViewport.uasset`：34447 → 30995 字节（横幅 + 台阶去掉，变小）
- `WBP_CarlaHoloCockpit.uasset`：340236 → 340788 字节（4 个文本块被置为 Collapsed）
- 其余 13 个（背景、左栏、底座、右栏 04/05/06、天气、地图卡 2 张、地图截图 4 张）**字节数不变**，属重存churn，与本批内容无关。

## 未验证项

本机没有 CARLA 模拟器（127.0.0.1:2000 无监听），面板请求的 preview 会话以 `state error` 结束 —— 这是没有模拟器的既有现象，与本次改动无关；本批改动只涉及静态画面，不触及运行时逻辑。

verdict: PASS
