# 验收：全息座舱批次（PIE 收尾崩溃 / 序号与标题恢复 / 视口芯片行精简 / 贴图真源修复）

- 验收方：`accept-holo-cockpit-batch`（实现方自验；未改动本文件之外的任何未提交内容）
- 时间：本地 2026-12-08 00:05 (+08)，UTC 20261207T160500Z 起
- 被测构建：`Build.bat CarlaUnrealEditor Win64 Development` → 5 actions（TestPlatformHoloHost.cpp / TestPlatformModule.cpp / UnrealEditor-TestPlatform.lib / .dll / CarlaUnrealEditor.target），`Result: Succeeded`，`BUILD_EXIT=0`，总耗时 13.37 s
- 证据位置：`Unreal/CarlaUnreal/Saved/holo/`（git-ignored，按仓库规则不入库）
- 运行形态：`run-holo-cockpit.ps1 -ResX 1600`（1600×900 客户端），后端 `run.py` 在 127.0.0.1:8765

## 总结论

**整体 PASS。** 本批四项需求逐条实机复现通过：PIE 起停两轮零断言；左栏顶部序号与中文标题在位；视口第二行只剩「路径提示」与「渲染」两个芯片；渲染芯片可在「赛车线 / 线条」之间切换，且后端报出第三种渲染器时座舱会把后端拉回自己提供的两种之一。

过程中发现并修复了一个**先前一直存在的静默故障**：座舱的两张区域贴图（背景、视口）挂在临时副本资产 `T_HoloBg_V2` / `T_HoloViewport_V2` 上，而刷资产脚本导入的是同名正式资产，因此自 2026-12-06 10:41 之后的**所有贴图改动从未进入座舱**。本次已把两张贴图改挂正式资产、删除临时副本，并在刷资产脚本里加了 brush 自检（见 F 节）。

| # | 需求 | 结论 |
|---|---|---|
| A | PIE 关闭时不再触发 `PlayLevel.cpp:553` 断言 | **PASS**（两轮 PIE，`assert_count=0`） |
| B | 左栏顶部序号 `01` 与中文标题「空间数字孪生 · 地图矩阵」在位 | **PASS**（1600×900 与 1280×720 两张实机截图，均为 brush 修复后采集） |
| C | 视口第二行只保留「路径提示」与「渲染」，删掉 `3.5` / 宽度：世界尺寸 / 宽度：按车道比例 | **PASS**（画面只剩两个芯片，空药丸已消失） |
| D | 渲染芯片只提供「线条」与「赛车线」两种，点击可切换（形态已由用户拍板：单芯片，不并列） | **PASS**（点击后标签在两种间翻转，日志同步） |
| E | 后端报出第三种渲染器时，座舱标签不得说谎 | **PASS**（启动日志：`renderer 'mesh' is not one of the two this cockpit offers; switched to 'racing'`） |
| F | 贴图改动必须真的进到座舱 | **PASS**（brush 自检 errors=[]；刷资产后画面与生成器输出一致） |

---

## A. PIE 关闭崩溃

- 症状：结束 PIE 时 `PlayLevel.cpp:553` 断言 `CarlaGameInstance` 仍被引用。
- 根因：`FTestPlatformHoloHost` 用 `TStrongObjectPtr<UUserWidget> HoloWidget` 强引用控件，控件 Outer 是 PIE 的 `CarlaGameInstance`（`CreateWidget<UUserWidget>(GameInstance, WidgetClass)`）；原模块只在关机/换图调 `Detach()`，PIE 收尾没有钩子。
- 修法：订阅 `FWorldDelegates::OnPIEEnded`（在 `CleanupGameViewport()` 与 `MarkAsGarbage()` 之前广播），先用新增的只读 `FTestPlatformHoloHost::BuiltShell()` 把控件从仍存活的视口摘掉，再 `Detach()` + `HoloHost.Reset()` + `UI->ReleaseWorldObjects()`；原生面板天气 UMG 卡原本以 World 作 Outer，一并由 `ReleaseWorldObjects()` 释放。
- 实测：编辑器内连续两轮 PIE（`Saved/pie-verify3.py`，地图 `L_HoloConfigUi`）→ 座舱创建 2 次、钩子收尾 2 次（`CarlaGameInstance_0` / `_1`）、**`assert_count=0`**、`both cycles finished; in PIE = False`。带 `TestPlatform.UiImpl 1`（UMG 天气卡）再跑两轮，`weather UI implementation: UMG` 打两次，断言仍为 0。

## B. 序号与标题恢复

- 被删的两条登记：`T009` = `01`（编号）、`T010` = `空间数字孪生 · 地图矩阵`；`T011` = 英文副标题按用户口径不恢复。
- 删除的两个来源同源：`gen_textures.py:237-243` 一刀切把 Left 全部文本标 hidden；`TestPlatformHoloHost.cpp` 里 `for (Index=9; Index<=29; ++Index) SetVisible(false)`。两处均随 `6b05e7678` 入库，修复走新提交、不改历史。
- 恢复方式：`gen_left()` 只隐藏「编号 + 中文标题以外」的条目；UMG 侧隐藏范围收窄到 `11..29`；140 条文本的**登记一条没删**（索引契约），只打 hidden 标记。
- 几何冲突与处理：标题带占设计 y=76..100，地图列表原从 y=76 起 → `MapList::ListY 76→108`、`ListH 984→952`（底边仍 1060）。
- 实测（brush 修复之后采集，见 \`Saved/holo/accept_chip_1600.png\` 与 \`Saved/holo/accept_chip_1280.png\`）：1600×900 与 1280×720 两种分辨率下标题带均在位、首个卡片不与标题重叠，第二行同样只剩两个芯片。

## C. 视口第二行芯片精简

- 需求：第二行只保留「路径提示」；「渲染」一栏只保留「线条」与「赛车线」；`3.5`、宽度：世界尺寸、宽度：按车道比例 三个芯片全部去掉。
- 实现：`gen_textures.py` 的 `row()` 支持 `('text', {}, 'hidden')` 条目（登记保留、不画药丸、不占位）；第二行只剩 `路径提示` 与 `渲染：赛车线`；几何头生成器删掉 `RacingWidth/WidthWorld/WidthLane` 三行矩形。
- 索引契约核对：`layout_v2.json` hidden = 26 条（`11..29, 36, 38, 39, 65, 91, 109, 127`），索引 35..39 的顺序与内容不变；生成器自检 `text sequence guard OK (140 blocks, same order)`、`regions 9 texts 140 hotspots 46`（原 49）。
- 实测画面（1600×900 整窗截图）：第二行自左至右为「● 路径提示 · 已隐藏」与「渲染：赛车线」，两个药丸之间与右侧不再有空白药丸。

## D / E. 渲染器只有两种，且不撒谎

- `RendererIds[2] = { racing, debug }`；`RendererLabel()` 返回「渲染：赛车线」/「渲染：线条」。
- 交互实测：点击该芯片 → 标签变为「渲染：线条」，日志 `route hint: renderer is not racing, the racing line stays hidden`；再点一次 → 回到「渲染：赛车线」，日志 `renderer is racing, the racing line paints`。
- 形态口径（用户确认，2026-12-08）：渲染一栏保留**单个芯片 + 点击切换**，不改成两个并列芯片。即该栏只承载「线条 / 赛车线」这两种可选渲染器，芯片上的字始终是当前生效的那一种。
- 状态收口：后端默认上报 `mesh`（几何带）时，座舱每秒最多拉回一次：启动日志 `cockpit: renderer 'mesh' is not one of the two this cockpit offers; switched to 'racing'`。因此芯片上的名字始终对应座舱真能画的那两种。
- 未验证项：无 CARLA 模拟器在跑（本机 `127.0.0.1:2000` 无监听），因此**赛道线的实际绘制效果**本轮无从取证，只有状态与日志级证据；「路径提示」也因无路线数据恒为「已隐藏」，这与本次改动无关。

## F. 贴图真源修复（本轮的关键发现）

- 症状：刷完资产、编译通过、座舱也起来了，但视口第二行右侧仍留着三个空药丸，与「三个芯片已删」的设计对不上。
- 排查：从 WBP 二进制里读出资源引用路径，发现 `R_Bg` 与 `R_Viewport` 的 brush 指向 `/Game/TestPlatform/UI/Holo/Tex/T_HoloBg_V2` 与 `T_HoloViewport_V2`，而 `apply_layout.py` 导入的是同名**无后缀**的正式资产 —— 即 2026-12-06 10:41 那次临时改名（`Saved/holo/fix_v2tex.py`）之后，座舱一直显示旧贴图，后续所有贴图改动从未生效。
- 修复：把两个 brush 改挂回 `T_HoloBg` / `T_HoloViewport`（`Saved/holo/fix_brush.py`，保存 WBP 成功），并用回收站删除两个临时副本资产。
- 删除前的引用面核查（三层）：① `git grep -a` 全仓跟踪文件，唯一命中是一份历史验收报告里的文字描述，不是资源引用；② `Content/TestPlatform` 目录逐个 uasset 二进制扫描，命中只有 WBP 自身与两个临时资产自己；③ 全 `Content` 目录 **534,296** 个 uasset 的二进制扫描，删除后复扫 **hits = 0**，即没有任何资产再指向 `_V2`。
- 护栏：`apply_layout.py` 增加 2b 步 —— 导入后逐张核对 `R_<Region>` 的 brush 实际贴图，与导入目标不一致就记入 `errors`。重跑结果：`changed=140 errors=[] hidden=26 saved_wbp=True`，9 张贴图的 brush 全部指向正式资产。
- 顺带说明：本批之前"序号与标题恢复"的贴图部分此前同样没进座舱（只有 UMG 文本块生效），现已一并生效。

## 构建与工具口径（如实记录）

- `Build.bat`：`Result: Succeeded`，`BUILD_EXIT=0`，编译期有既有的 `Warning: Plugin 'Carla' does not list plugin 'PCG' as a dependency, but module 'Carla' depends on module 'PCG'`。
- 命令行编辑器（刷资产）：`Success - 0 error(s), 7 warning(s)`；这 7 条为既有的引擎/插件告警（cvar 优先级、VelocityOutputPass 枚举字符串、世界上下文为空、ModelContextProtocol 许可提示等），本批未新增。
- 美术生成器：`text sequence guard OK (140 blocks, same order)`。
- 证据产物全部落在 `Saved/`（git-ignored），按仓库规则不入库；本文件是本批唯一的入库验收记录。

verdict: PASS
