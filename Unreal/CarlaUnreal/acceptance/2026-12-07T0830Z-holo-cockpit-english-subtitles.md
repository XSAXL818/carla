verdict: PASS

# 验收：删除编号下的英文副标题（03 / 04 / 05 / 06）

- 工程：C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal（分支 dev）
- 时间：2026-12-07 08:10 ~ 08:35
- 需求原文：「现在的设计理念是每个功能被叫做卡片，同时为卡片分配编号，很显然这个地图把原先的编号和题目都删除，另外把其他编号下对应的英文解释删除」
- 性质：产品代码改动（版式真源 + 导入脚本 + UMG 资产），非纯证据补充

## 需求拆解

「其他编号下对应的英文解释」= 每个区块标题里的英文副标题那一行：

| 区块 | 编号 | 英文副标题 | layout_v2.json 索引 |
|---|---|---|---|
| 天气 | 03 | ENVIRONMENTAL & ATMOSPHERIC SYNTHESIZER | 65 |
| 智驾决策算法 | 04 | AUTONOMOUS BRAIN & AGENTS | 91 |
| 运行设置 | 05 | SIMULATION RUN SETTINGS | 109 |
| 本次配置摘要 | 06 | SIMULATION SUMMARY | 127 |

**保留**：编号（03/04/05/06）与中文标题（环境与气象控制仓 / 智驾决策算法 / 运行设置 / 本次配置摘要）。设计理念是「每个功能是一张带编号的卡片」，这两行正是卡片的标识，不能删。

左栏 01 区块的英文副标题（SPATIAL DIGITAL TWIN · MAP MATRIX，索引 11）已随左栏改版一并隐藏，本轮同法处理以保持一致。

## 实现路径与理由

140 条文本的顺序就是 UMG 里 TextBlock 的索引（T000..T139），删掉任何一条登记都会让后面所有索引整体错位，apply_layout.py 就会把样式刷到错误的控件上。因此**不能删登记**，只能让它不显示。

先确认了这些英文是不是烘焙进贴图的像素——如果贴图里有字，光改 UMG 没用。实测四张区域贴图的标题条裁切（`Saved/holo/probe_T_Holo*.png`，裁切区 (0,0,431,60) / (0,0,460,60)）：

- T_HoloWeather.png：标题区只有面板底色，无字形像素
- T_HoloRight04.png：同
- T_HoloRight05.png：同（右上角只有「世界设置」药丸底框）
- T_HoloRight06.png：同（右上角只有「待确认」药丸底框）

只读探针 `Saved/holo/probe_wbp.py` 导出 WBP 全部 140 个文本块：改动前 **140 个全部是 `SlateVisibility.VISIBLE`**，T065/T091/T109/T127 的文本正是那四条英文。

结论：英文副标题是 UMG 文本块，不是贴图像素。于是走「保留登记 + 资产级隐藏」：

| 文件 | 改动 |
|---|---|
| `Platform/tools/holo/gen_common.py` | `add_text()` 新增 `hidden=False` 参数；为 True 时在登记项里写 `"hidden": true` |
| `Platform/tools/holo/gen_textures.py` | `section_title2()` 给英文副标题那行传 `hidden=True`；预览渲染跳过 hidden 项；`gen_left()` 把左栏整组旧文本（9..29）标记 hidden |
| `Platform/tools/holo/apply_layout.py` | 读到 `hidden` 就把该 TextBlock 的 visibility 置 `COLLAPSED`，否则显式置 `VISIBLE`；报告里记 `hidden` 列表 |
| `Platform/tools/holo/README.md` | 写明「不要删登记，要打 hidden 标记」的约定 |

**没有改 C++**：UMG 资产的 visibility 是资产级状态，座舱启动时直接生效，不需要运行时再藏一遍。
C++ 里原有的 `for (Index = 9; Index <= 29; ++Index) SetVisible(Index, false);` 保留不动，与资产状态同向、互为兜底。

左栏一并纳入 hidden 机制的理由：上一轮左栏改版只在 C++ 里运行时隐藏，版式真源 layout_v2.json 里那 21 条（01 编号、中文标题、搜索框、旧卡片说明）仍登记为可见，预览图因此还画着它们——**真源与画面不一致**。现在统一由生成器打标，preview_v2.png 与实机一致。

## L1 检查（客观）

| 检查 | 命令/工具 | 原始结果 | 通过 |
|---|---|---|---|
| 生成器顺序 guard | `gen_textures.py` | `text sequence guard OK (140 blocks, same order)` / `regions 9 texts 140 hotspots 49` | 是 |
| 隐藏标记落盘 | 读 layout_v2.json | total=140 hidden=25，索引 9..29 / 65 / 91 / 109 / 127 | 是 |
| 几何头未被改动 | 生成器写到 `Saved/holo/hdr_check2.h` 后与仓库内头文件比 sha256 | 两边均为 `a852e737c51280b0f6bd4016c8ac924a92436437a78b1d9acb1a9a9d11134513`（IDENTICAL） | 是 |
| 资产导入 | `UnrealEditor-Cmd.exe -run=pythonscript -script=apply_layout.py` | `APPLY_DONE changed=140 errors=0` | 是 |
| 导入报告 | `Saved/holo/apply_layout_report.json` | `changed=140 errors=[] saved_wbp=True hidden=['T009'...'T029','T065','T091','T109','T127']` | 是 |
| 资产可见性（改后复查） | `Saved/holo/probe_wbp.py` | `{VISIBLE: 115, COLLAPSED: 25}`；collapsed 索引恰为 9..29/65/91/109/127，抽查可见项（0..8、30、31、32 等）正常 | 是 |
| 设计预览图 | `Saved/holo/preview_v2.png` | 左栏已无 01 编号/标题/搜索框/旧卡片说明；03/04/05/06 只有编号+中文标题 | 是 |
| 编译 | — | 本轮未改 C++，无需重编（上一轮已 `Result: Succeeded`） | 不适用 |

## L2 检查（视觉）

实机截图：`Saved/holo/en_final_full.png`（1616x939 外框，客户端 1600x900，原点 (8,31)），
裁出客户端区 `Saved/holo/en_final_client.png`。

四处英文副标题所在行的亮像素统计（阈值 RGB 均值 > 110），
改动前基线 `Saved/holo/click_after.png` vs 改动后 `Saved/holo/en_after_full.png`，
坐标按设计稿 1920x1080 -> 客户端 1600x900（缩放 0.8333）换算：

| 区块 | 截取框（客户端坐标） | 改前亮像素 | 改后亮像素 | 缩略图 |
|---|---|---|---|---|
| 04 Right04 | (1267,110)-(1430,127) | 413 | 47 | en_Right04_before.png / en_Right04_after.png |
| 05 Right05 | (1267,429)-(1418,446) | 388 | 66 | en_Right05_before.png / en_Right05_after.png |
| 06 Right06 | (1267,691)-(1389,708) | 332 | 62 | en_Right06_before.png / en_Right06_after.png |
| 03 Weather | (392,821)-(636,838) | 648 | 76 | en_Weather_before.png / en_Weather_after.png |

改前缩略图里能清楚读出那行等宽英文；改后同一位置只剩面板底色。
逐张查看改后缩略图（en_Right04_after.png / en_Right05_after.png / en_Right06_after.png），
残留的 47~76 个亮像素集中在上沿，是**中文标题（「智驾决策算法」等）的下缘笔画**，不是英文行。

| 截图 | 检视内容 | 观察 | 不确定性 |
|---|---|---|---|
| en_final_client.png | 整屏 1600x900 | 右栏 04/05/06 与底部 03 均只见「编号 + 中文标题」；左栏四张地图卡片、Town10HD 选中态与 ACTIVE 徽标未受影响；视口与基座正常 | 无 |
| preview_v2.png | 生成器预览 | 与实机一致 | 无 |

## 结论

四条英文副标题已从界面上消失，编号与中文标题保留；左栏旧文本的隐藏也从
「C++ 运行时兜底」升级为「版式真源打标」，真源与画面不再不一致。
**PASS**。

## 证据清单

| 证据 | 路径 | 证明什么 |
|---|---|---|
| 改后整屏 | `Saved/holo/en_final_full.png` / `en_final_client.png` | 四处英文行消失、编号与中文标题保留、左栏卡片不受影响 |
| 改前基线 | `Saved/holo/click_after.png` | 改动前英文行确实在画面上 |
| 像素对比 | `Saved/holo/en_<region>_before.png` / `_after.png` | 逐区块的同行对比 |
| 对比脚本 | `Saved/holo/cmp_en.py` | 亮像素统计与裁切，可重跑 |
| 贴图探针 | `Saved/holo/probe_T_HoloRight05.png` 等 | 四张区域贴图标题区无字形像素，佐证英文不在贴图里 |
| 资产探针 | `Saved/holo/probe_wbp.py` / `wbp_probe.json` | 140 个文本块的可见性原始读数 |
| 导入报告 | `Saved/holo/apply_layout_report.json` | changed=140 errors=0，hidden 列表 |
| 设计预览 | `Saved/holo/preview_v2.png` | 生成器侧与实机一致 |

（`Saved/` 已被 gitignore，证据不入库。）

## 未做 / 未验

- 本轮未提交、未推送（用户尚未授权）。
- 模拟器（2000 端口）未运行，卡片点选链路沿用上一轮的验收结论，本轮未重验。
