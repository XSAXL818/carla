# 全息座舱：区域术语统一

- 时间：2026-12-08（UTC）
- 范围：「Source/TestPlatform」（座舱宿主 C++、美术生成器、版式基线）、「Content/TestPlatform/UI/Holo」（9 张区域贴图、WBP）
- 运营方要求：把界面各区域的叫法统一成一套术语
- 座舱窗口：1600x900 与 1280x720 两档实机取证

## 一、统一后的术语表

| 区域 | 改之前 | 改之后 |
|---|---|---|
| 左侧（地图卡列表） | 「01 空间数字孪生 · 地图矩阵」 | **01 地图卡片** |
| 中间上方（3D 视口） | 无标题（原来只有一条被删掉的英文横幅） | **地图预览口** |
| 中间下方（车辆台） | 无标题 | **02 车辆模型选中** |
| 中间下方（气象卡） | 「03 环境与气象控制仓」 | 03 环境与气象控制仓（不变） |
| 右上（决策卡） | 「04 智驾决策算法」 | **04 智驾决策** |
| 右中（运行设置） | 「05 运行设置」 | 05 运行设置（不变） |
| 右下（摘要卡） | 「06 本次配置摘要」 | **06 配置摘要** |

运营方列区域时写了「环境与气象控制仓卡片」「智驾决策卡片」，问过之后确认：**标题里不带「卡片」二字**（「卡片」是口语里的量词），取上面这一列的文案。

英文副标题跟着对齐（它们是登记但隐藏的文本，界面上不出现，只是保持登记语义一致）：
「SPATIAL DIGITAL TWIN · MAP MATRIX」 → 「MAP CARDS」；「AUTONOMOUS BRAIN & AGENTS」 → 「AUTONOMOUS DRIVING DECISION」；「ENVIRONMENTAL & ATMOSPHERIC SYNTHESIZER」 → 「ENVIRONMENT & WEATHER CONTROL」。

## 二、140 条文本索引契约：一个没破，也没多一条

- **视口标题「地图预览口」**：复用原来那条被删掉的英文横幅登记（**T030**），就地改内容并去掉 hidden。C++ 里那条 「for (const int32 Index : { 30 }) SetVisible(Index, false)」 同步删掉，两边对「什么不见了」的认知保持一致。
- **车辆台标题「02 车辆模型选中」**：复用两条已经空着的登记 —— **T046**（原本是烤死的 「Selected」 徽章文本，徽章现在由运行时用 Slate 控件画）和 **T047**（第 0 格的 「3D SLOT」 占位药丸文本，真车图现在由运行时贴 flipbook）。T046 改成编号 「02」，T047 改成 「车辆模型选中」。
- **没有新增登记**：UE 5.8 的 Python 没有暴露 「WidgetTree.all_widgets」/「widget_blueprint.widget_tree」，在 WBP 里新建 TextBlock 这条路走不通（见上一批报告），所以两个新标题都只能就地复用已有的空登记。
- 车名索引 「Text::VehicleName0 = 48」（步长 2，48/50/…/62）不受影响：车辆台那段的登记顺序没变。
- 生成器 guard 仍然通过：「text sequence guard OK (140 blocks, same order)」，「regions 9 texts 140 hotspots 68」。
- 版式基线 「layout.json」（入库文件，140 条顺序基准）同步改了对应的 9 条文案，diff 只有 9 行。

## 三、两个落位上的取舍

**1. 视口标题要有底板。** 视口上沿那一块压着的是 3D 画面（白天是亮天空），白字直接摆上去几乎读不出来 —— 第一版就是这么做的，实机截图里「地图预览口」白字压亮天空，几乎看不见。所以底板烤进贴图：跟芯片同款的深底 + 暗边（`pill(..., muted=True)`），任何背景下都读得清；为此把路线芯片那三行整体下移 5/4/3 像素（热区跟着重新生成），给标题腾出一档 H3 的位置。

**2. 车辆台没有标题栏位。** 车辆台是一排展台，左边就是第 1 台车，没有标题的位置。所以「02 车辆模型选中」放在视口下沿与展台斜切边之间那条空档里（设计坐标 436,807 起），青绿编号 + 白色标题，与其它卡片标题同一套配色。它比其它卡片标题小一档（B2 = 14 设计像素，别的卡片是 H2 = 22）—— 那条空档只有十几像素高，再大就压到展台边或第 1 台车的 「Selected」 徽章上。这是位置限制，不是遗漏。

## 四、改动清单

- 「Source/TestPlatform/Platform/tools/holo/gen_textures.py」：六处标题文案 + 视口标题（带底板、芯片下移）+ 车辆台两条登记的复用
- 「Source/TestPlatform/Platform/tools/holo/layout.json」（版式基线）、「layout_v2.json」（生成物）
- 「Source/TestPlatform/Private/TestPlatformHoloHost.cpp」：视口标题从运行时隐藏清单里放出来
- 「Source/TestPlatform/Private/TestPlatformHoloGeometry.h」（生成物）：芯片热区随之下移
- 「Content/TestPlatform/UI/Holo/Tex/*.uasset」（9 张区域贴图）、「Content/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit.uasset」

## 五、实机取证

- 1600x900：「Saved/holo/term2_1600.png」 —— 六个区域标题 + 视口标题全部到位；「Saved/holo/term2_vp_title.png」（视口标题 + 底板放大）、「Saved/holo/term2_02.png」（车辆台标题放大）。
- 1280x720：「Saved/holo/term2_1280.png」 —— 窄窗口下同样清晰，没有压线或出界。
- **带后端再验一次**（座舱 PID 9080 @1600，后端在 8765 回答）：「Saved/holo/term3_1600.png」。这一轮能看见两个只有选中态才出现的东西，都对得上：
  - 路线芯片的名字回来了（「城市环线 0.40 km」等），运行时画的青框严丝合缝地套在烤死的芯片上 —— 芯片下移 5/4/3 像素后，热区与贴图是同一套坐标，没有漂移（「Saved/holo/term3_chips.png」）。
  - 第 1 台车的琥珀「Selected」徽章（运行时画，设计坐标 485,826,76,15）落在「02 车辆模型选中」标题（设计坐标 436..552 × 807..824）**下方**，两者上下分行、留 1.6px，不重叠（「Saved/holo/term3_badge.png」）。
  - 车辆转台图在刷资产后仍然全部渲染正常 —— 上一批那 8 张贴图这次被导入脚本重写了一遍（内容相同），提交前用 `git checkout` 还原成入库版本，这一轮截图就是还原后的版本。
- 编译：`Build.bat CarlaUnrealEditor Win64 Development` → 「Result: Succeeded」。
- 刷资产：`UnrealEditor-Cmd -run=pythonscript apply_layout.py` → 「errors: 0」、「changed: 140」、`compiled: true`、`saved_wbp: True」；隐藏清单里 T030 / T046 / T047 都不在了。
- 闸门：`delivery_gate.py` 单测 18 passed；车辆素材闸门 8 台车 「TOTAL occluded frames: 0」。

## 六、没有验证到的部分

- **需要 CARLA 模拟器配合的效果依旧没法取证**（本机 127.0.0.1:2000 没有模拟器监听）：相机取景框图、天气/车辆在 CARLA 世界里的实际生效。这次改的只是界面文案与标题落位，不涉及这些路径。
- 视口标题底板在**夜景/强光**下的对比度没有分别取证（这次两轮实机都是白天亮天空的采样）。

## 七、工作台状态

- 刷资产必须没有编辑器在跑，所以**运营方当时正在 PIE 里跑的座舱会话被这次关编辑器中断了**（运营方明确授权「我来关，导入完再开回来」）。关之前 PID 30584 的编辑器在 PIE 里跑 「L_HoloConfigUi」，CARLA RPC 占着 2000 端口；关掉后重新打开的是新进程（PID 39848），**PIE 会话需要运营方自己再起一次**。
- 座舱（PID 42084 @1600、43340 @1280、9080 @1600 带后端复核）与它们自动拉起的后端都由我停掉，端口 8765/8000/2000/2020 全部释放。为了最后那次复核我手工起过一次后端（`launch.ps1 -Host 127.0.0.1 -Port 8765`），取证后也停掉了。
- 生成器 guard、闸门、车辆素材闸门都在改完之后重跑过，全绿。

## 八、仍然待拍板（与上一批同一张清单）

问题2 的「后端」措辞、问题3 预留页签点击行为、问题4 帧数/分辨率、是否一并清扫同类「选中态烤死」（04 算法行 / 驾驶风格分段 / 背景车分段 / 04-05 勾选框外观）、老关卡原生面板那两行字是否删。这些都按保守默认实现并写在这里，改任何一项都是小改动。
