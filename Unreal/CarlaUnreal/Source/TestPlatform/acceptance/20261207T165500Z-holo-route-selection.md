# 验收：路线选项的选中态（互斥 + 可读）

- 验收方：`accept-holo-route-selection`（实现方自验；本批改动尚未提交，除本报告外未改动任何已入库内容）
- 时间：本地 2026-12-08 00:55 (+08)，UTC 20261207T165500Z 起
- 被测构建：`Build.bat CarlaUnrealEditor Win64 Development` → `Result: Succeeded`，`BUILD_EXIT=0`（4 actions，7.14 s）
- 运行形态：`run-holo-cockpit.ps1 -ResX 1600`（1600×900 客户端），后端 `run.py` 在 127.0.0.1:8765
- 证据位置：`Unreal/CarlaUnreal/Saved/holo/`（git-ignored，按仓库规则不入库）

## 总结论

**整体 PASS。** 路线一行的四个选项现在共用同一个深色底，选中项由**青色描边框 + 亮青粗体字**双重标出，并且两者来自同一次比较，因此四个选项严格互斥；未选中项是白/淡蓝灰常规字，在深底上清晰可读。

| # | 需求 | 结论 |
|---|---|---|
| A | 路线四个选项的选中状态互斥 | **PASS**（连点 chip1 → chip2 → chip4，边框与亮青字每次只出现在一个 chip 上） |
| B | 选中状态太浅、看不清字体 | **PASS**（选中项 = 亮青粗体字 + 青色描边框；未选中项白/淡蓝灰常规字） |
| C | 「渲染：赛车线」同样太浅、字与底色相近 | **PASS**（改用同一套选中标记：亮青粗体 + 青框；切换渲染器时标记留在原位，只有文字变） |

## 根因

选中态之前是**烤进区域贴图**的：`gen_textures.py` 把第一行的第 0 个 chip 画成 active 样式（`#4022d3ee`，青色 25% alpha 的浅底 + 白字），其余三个是 idle（`#d1061322`，深底）。于是有两个问题：

1. **看不清**：选中 chip 是浅青底配白字，对比度不足。
2. **不互斥**：底色高亮固定画在第 0 个 chip 上，而运行时的选中标记（`SetEmphasis`）只改文字颜色、按 `RoutePresetId` 匹配当前项。切换路线时亮字移到新的 chip，浅底却留在第 0 个 —— 两个标记各说各话。

## 改法

- **美术**（`gen_textures.py`）：路线一行四个 chip 统一用 idle 深底，选中态不再烘焙进画面；第二行的「路径提示」与「渲染：赛车线」同样改为深底（它们之前也是浅青底配白字）。文字登记与索引一条未动（`text sequence guard OK (140 blocks, same order)`）。
- **运行时**（`TestPlatformHoloHost.cpp`）：
  - 新增 `EEmphasis::Chosen`（亮青 `#22d3ee` + Bold），只用于路线 chip。
  - `RefreshTexts()` 里用**同一次比较**得出选中项（`Presets[i].Id == P->Config.RoutePresetId`），既设文字也记下标 → `UpdateRouteChipFrames(ChosenIndex)`。
  - 覆盖层（Slate，UMG 之上）为四个 chip 各建一个**青色描边框**（四条 1.5 px 边，`HitTestInvisible` 不吃点击），可见性严格由上面那个下标决定 → 永远只有一个框。
  - `Muted` 色从 `(0.337,0.451,0.549)` 提到 `(0.451,0.573,0.686)`：深底之后原来的暗灰几乎读不出来。

## 实测

| 步骤 | 证据 | 结果 |
|---|---|---|
| 初始 | `selrow_a.png` | chip1「城市环线 0.40 km」亮青粗体 + 青色边框，其余三个常规字 |
| 点 chip2（干道直行） | `selrow_b.png` | 边框与亮青字整体移到 chip2，chip1 恢复常规字 |
| 点 chip4（路口穿行） | `selrow_c.png` | 边框与亮青字整体移到 chip4，其余三个恢复常规字 |
| 联动 | `summary_c.png`（右栏 06 配置摘要） | 「路线：路口穿行 0.91 km」——选择真的下发到后端并回读，不是只改了画面 |
| 1280×720 复跑 | `selrow_1280.png`、`header_1280.png` | 同一选中态在该分辨率下同样成立；头部「SERVER … · 未连接」一行因 `Muted` 提亮而更清楚 |

## G. 渲染 chip 的选中标记（追加）

「渲染：赛车线」这一枚芯片同样属于「选中态太浅」的受害者：它显示的是当前生效的渲染器（赛车线 / 线条 两者互斥），但字是白 regular、底是深色，视觉上既不像选中、也容易读成普通说明文字。

- **改法**：文字从 `EEmphasis::ActiveRegular`（白 regular）换成 `EEmphasis::Chosen`（亮青 Bold），并在覆盖层给 `HoloGeo::RouteRenderer` 加同样的青色描边框。这枚芯片与路线选中项用**同一套**选中标记，视觉语言一致。
- **实测**：初始「渲染：赛车线」为亮青粗体 + 青框；点击后切到「渲染：线条」，青框与亮青粗体保持在原位、只有文字变化（`rendrow_a.png` / `rendrow_b.png`），证明标记属于「当前渲染器」这一枚芯片，而不是残留的静态底色。
- 「路径提示」芯片不是选中态（它表示路线提示的显示/隐藏），保持灰字 regular；深底 + 提亮后的 muted 色已足够可读。

## 实现期踩坑（如实记录）

第一版把 tint 后的 brush 副本放进 lambda 捕获里，座舱**启动即崩**（`Fatal error! Unhandled Exception: EXCEPTION_ACCESS_VIOLATION`，栈在 `SlateCore!IsResourceObjectValid()` ← `ShouldCull()` ← `MakeBox()` ← `SBorder::OnPaint()`）。原因是 `SBorder` 只保存 brush 的**裸指针**，brush 随 lambda 一起被释放，边框指向已释放内存。改为进程级 static brush 后正常：1600×900 与 1280×720 两次独立启动都未再复现。编译期另外修正了三处 API 误用：`SBorder` 没有 `BorderImageTint`（要 tint brush 本身）、`SCanvas::FSlot` 的链式 `.Position()` 不返回 `FSlot&`、`BorderImage` 收 `const FSlateBrush*`。

## 未验证项

本机没有 CARLA 模拟器在跑（127.0.0.1:2000 无监听），因此**路线在 3D 场景里的实际绘制效果**本轮无从取证，只有交互与状态级证据。

verdict: PASS