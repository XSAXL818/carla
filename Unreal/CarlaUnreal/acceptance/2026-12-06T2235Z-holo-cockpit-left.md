verdict: FAIL

# 全息座舱左栏改版验收报告

- 工程：C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal（UE 5.8 CARLA fork，分支 dev）
- 仓库根：C:\GameProject\CarlaUE5\carla
- 验收时间：2026-12-06 22:35 ~ 23:10（本地）
- 审查方式：独立取证。只读审查产品代码；自建脚本/截图一律放在 Saved/holo/（gitignored）。
- 未修改任何产品代码，未编译，未提交，未 push，未写 Content/Carla/**。

---

## 0. 结论摘要

判据 **A、B、C、D、E 全部通过**（有强证据）。
判据 **F 不通过**：左栏的四条视觉要求在实机上确实实现了，但**这套实机一启动后约 60 秒必定崩溃**，
崩溃点正是本批次新引入的地图卡贴图加载代码。崩溃可复现两次（其中一次**零交互**），
且同一崩溃在生产者自己的 3 份历史日志里同样存在。

用户提的 4 条要求（去标题/搜索框、可滚动列表、卡片缩小、真实关卡截图）在**渲染层面**都做到了；
失败的是**交付物的存活能力**：功能不是"能跑就行"，是"跑起来 60 秒后进程死掉"。

另有一条次级问题：判据 2 的"可滚动"**只做到了结构上可滚动，功能上当前永远滚不动**（详见 §2 F-2）。

---

## 1. 审查范围

产品代码：
- Source/TestPlatform/Private/TestPlatformHoloHost.cpp（1878 行）
- Source/TestPlatform/Public/TestPlatformHoloHost.h（175 行）
- Source/TestPlatform/Private/TestPlatformHoloGeometry.h（41 行，生成物）

工具（delivery gate 豁免路径，但支撑产品行为）：
- Source/TestPlatform/Platform/tools/holo/gen_textures.py
- Source/TestPlatform/Platform/tools/holo/apply_layout.py
- Source/TestPlatform/Platform/tools/holo/render_map_shots.py
- Source/TestPlatform/Platform/tools/holo/prep_map_shots.py
- Source/TestPlatform/Platform/tools/holo/README.md
- Source/TestPlatform/Platform/tools/holo/layout.json、layout_v2.json

证据目录：Saved/holo/（gitignored）。本轮新增自建证据：
vfy2_layouts.py / vfy2_cmp.py / vfy2_d.py / vfy2_f.py / vfy2_g.py / vfy2_h.py / vfy2_i.py /
vfy2_j.py / vfy2_k.py / vfy2_l.py / vfy2_m.py / vfy2_n.py / vfy2_o.py / vfy2_p.py / vfy2_q.py、
vfy2_layout.json、vfy2_geo.h、vfy2tex/、vfy2_cockpit.png、vfy2_card0.png、vfy2_badge.png、
vfy2_topstrip.png、vfy2_idle.png、vfy2_active.png、vfy2_run_crash.log。

---

## 2. 判据 A~F 逐条结论

### A. 140 条文本索引契约 —— 通过

独立验证（不依赖生成器自述，重跑后自己 diff）：

命令：
    & 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' Saved/holo/_vfy2_layouts.py

证据：
- layout.json 与 layout_v2.json 的 texts 均为 **140** 条，regions 均为 9 条。
- 用 (region, text) 组成的**序列**逐条对比，脚本 stdout 原文：
      "indices with different text value: [6]"
      "== r (region) diffs =="
      "[]"
      "== a/align diffs =="
      "[6]"
  即 **唯一差异条目是 index 6**，落在 ALLOWED 允许集合 {5, 6} 内；
  region 归属零差异，对齐差异也仅 index 6。
- index 6 的实际取值（直接 dump 两份 JSON 复核）：
      OLD idx6 t = '60 FPS | LATENCY 0.5ms | SIMULATOR CORES: 128 | 性能就绪'
      NEW idx6 t = '● 后端目录实时同步'
  这正是 gen_textures.py 的 ALLOWED 里登记的那一条（假的性能行 → 中性的"后端目录实时同步"）。
  index 5 两边相同（'● SERVER — · 未连接'），无差异。
- Left 区域取值与顺序：old/new 完全一致（脚本输出 "Left sequence identical old vs new? True"）。
- 生成器自带的 guard 也独立跑通（stdout）：
      text sequence guard OK (140 blocks, same order)
      regions 9 texts 140 hotspots 49

补充说明（避免误读）：layout.json → layout_v2.json 中**所有** 140 条的
x/y/w/h/px 等几何与字号字段都变了（新 6 级字号 H1=24 / H2=20 / H3=16 / B1=14 / B2=13 / C=12，
旧的是 16/12/10/9/8）。这是新版排版的既定设计，不是索引契约的破坏；
契约约束的是 140 个 TextBlock 的**序号↔控件**对应关系，即 (r, t) 序列，已如上验证。

### B. 左栏旧文本运行时隐藏 —— 通过

- layout_v2.json 中 region='Left' 的文本：**恰好 21 条**，
  index = **[9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29]**，
  **没有任何 Left 文本落在 9..29 之外**（脚本输出 "Left outside 9..29: []"）。
- 取值与旧 layout.json 的 21 条**逐字相同、顺序相同**（"Left sequence identical old vs new? True"）。
- C++ 侧对应：TestPlatformHoloHost.cpp:808-813 在 BuildWidget() 里对 9..29 逐个 SetVisible(false)，
  SetVisible 走 ESlateVisibility::Collapsed（:934-936）。
- 实机佐证：
  - 运行日志 "cockpit: cached 140 of 140 text blocks"（140 个 TextBlock 全部命中）。
  - 我自己抓的实机图 Saved/holo/vfy2_cockpit.png，把左栏顶部放大裁切
    （Saved/holo/vfy2_topstrip.png，design 区域 (14,60)-(416,92)）：**只有面板边框和第一张卡的
    亮青边框**，看不到 "01" 序号、"空间数字孪生 · 地图矩阵" 标题、
    "SPATIAL DIGITAL TWIN · MAP MATRIX" 副标题、"搜索地图 / 标签..." 搜索框。
  - 顺带核对了新贴图 T_HoloLeft.png：**只剩一个空的斜角玻璃面板**，
    标题/搜索框/卡片美术全部不再烘焙进贴图。
  - 生成的 T_HoloLeft.png 与 Saved/holo/tex/T_HoloLeft.png **字节完全一致**
    （sha 9961508dc4611ad6），说明入库贴图就是当前生成器产物。

### C. 截图资产名映射 —— 通过

三方对齐，逐字核对：

| 来源 | Town10HD | Town01 | Town04 | Town07 |
|---|---|---|---|---|
| C++ MapCardIds（Host.cpp:118-119） | OK | OK | OK | OK |
| apply_layout.py SHOT_IDS（:57） | OK | OK | OK | OK |
| 磁盘 uasset（Content/TestPlatform/UI/Holo/Shots/） | OK | OK | OK | OK |

- C++ 加载路径：/Game/TestPlatform/UI/Holo/Shots/T_Map_%s.T_Map_%s（:199-200）
  → 实际 asset 名 T_Map_Town10HD / T_Map_Town01 / T_Map_Town04 / T_Map_Town07。
- apply_layout.py 写入：destination_path=SHOTSROOT='/Game/TestPlatform/UI/Holo/Shots'，
  destination_name='T_Map_%s'（:110-124）。大小写完全一致。
- 卡片框：/Game/TestPlatform/UI/Holo/Cards/T_MapCardIdle / T_MapCardActive（:192-196）
  对应 apply_layout.py CARDS_TEX=['T_MapCardIdle','T_MapCardActive'] → CARDSROOT。
  两个 uasset 均存在于 Content/TestPlatform/UI/Holo/Cards/。
- Saved/holo/apply_layout_report.json（导入报告）记录 shots=4 条、cards=2 条，
  路径与上表逐字相符，errors=[]，changed=140。
- 实机佐证：运行日志中**没有**任何 "map list: texture not found" 警告
  （该告警串在 Host.cpp:174），说明 6 张贴图全部在运行时成功加载。

### D. 卡片图尺寸自洽 —— 通过

自建脚本 _vfy2_d.py 实测：

- 卡片框贴图：T_MapCardIdle / T_MapCardActive 均为 **740x470**，宽高比 **1.57447**。
  设计稿 SBox 370x235，宽高比 **1.57447** = 740/470。
  → 740x470 正好是 370x235 的 **2 倍整数缩放，零形变**。
- 截图贴图：4 张均为 **704x396**，宽高比 **1.77778**。
  设计稿截图区 SBox 350x197，宽高比 **1.77665**，
  两者相差 **0.0635%**（350 宽度上约 0.22 px）→ 视觉不可分辨，不构成拉伸。
- C++ 的 Brush.ImageSize 与 SBox 完全对应：
  卡片框 brush ImageSize=(370,235)（:193/:196），SBox WidthOverride/HeightOverride=370/235（:1097-1098）；
  截图 brush ImageSize=(350,197)（:202），SBox=350/197（:1124-1125）。
  → brush 与容器尺寸一一对应，贴图按 UV0..1 铺满，不会变形。
- 卡片框贴图内部是**空心**的（中心 145800 个像素全为同一种底色：
  idle (6,15,29,208) / active (10,31,55,224)），所以中间的关卡截图能透出来。
- 边框实测：idle 描边 (33,221,250) **alpha=54**（暗），
  active 描边 (35,218,245) **alpha=255**（亮青）→ 与"选中亮青框 / 未选中暗框"的设计一致。

### E. 生成器可复现 —— 通过

命令（按题目要求，另加隔离的输出目录以免污染入库产物）：
    $env:UE_ENGINE_ROOT='G:\Epic\EpicApps\UE_5.8_Carla'
    & 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'       Source/TestPlatform/Platform/tools/holo/gen_textures.py       --layout-out Saved/holo/vfy2_layout.json --header-out Saved/holo/vfy2_geo.h       --out-dir Saved/holo/vfy2tex --hotspots-out Saved/holo/vfy2_hotspots.json       --preview-out Saved/holo/vfy2_preview.png

证据（自建脚本 _vfy2_cmp.py 实测 sha256 前 16 位）：
- layout_v2.json：入库 **3fbbb4d280817138** == 重跑 **3fbbb4d280817138**，
  且 **byte identical: True**（JSON 也 ==）。
- TestPlatformHoloGeometry.h：入库 **a852e737c51280b0** == 重跑 **a852e737c51280b0**，
  byte identical: True。
- 贴图逐张字节比对：T_HoloLeft / T_MapCardIdle / T_MapCardActive / T_HoloBg / T_HoloHeader
  **全部 identical=True**（sha 分别 9961508d… / c1119849… / d3dd1a92… / 5a9a639e… / 598a24d6…）。
- 生成器 stdout：guard 通过、regions 9 texts 140 hotspots 49、
  贴图尺寸 T_HoloLeft(402,1004)、T_MapCardIdle(740,470)、T_MapCardActive(740,470)。

### F. 实机效果 —— 不通过

#### F-1（严重）实机在启动后约 60 秒必定崩溃，崩溃点就是本批次新代码

我**自己起实机**验证，没有沿用前人脚本的结论：

    pwsh -File Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1 -ResX 1600 -ResY 900
    → "cockpit is up (pid 20176)" / 窗口 1616x939 落在 DISPLAY2

两次独立运行（含一次**完全无交互**的复现）：

| 运行 | 座舱启动 | 首个资源告警 | Critical error | 交互 |
|---|---|---|---|---|
| 第一次 (pid 20176) | 14:43:51.683 | 14:44:51.979（+60.3 s） | 14:44:55.709 | 无 |
| 第二次 (pid 17620) | 15:06:52.047 | 15:07:52.288（+60.2 s） | 15:07:56.588 | 无（纯 idle） |

两次跑完 Get-CimInstance Win32_Process -Filter "Name='UnrealEditor.exe'" 返回 **0 个进程**
——进程确实死了，不是我没看见窗口。第二次 249 条告警后 Critical error。

崩溃栈（Saved/holo/holo_run.log / vfy2_run_crash.log 原样）：
    Error: Assertion failed: Index >= 0 [UObjectArray.h:1083]
    Callstack: FUObjectArray::IndexToObject()            UObjectArray.h:1083
               IsResourceObjectValid()                    DrawElementTypes.cpp:52
               ShouldCull()                               DrawElementTypes.cpp:155
               FSlateDrawElement::MakeBox()               DrawElementTypes.cpp:352
               SImage::OnPaint()                          SImage.cpp:70
               SOverlay::OnPaint() → SButton::OnPaint() → SBox::OnPaint()

告警里出现的资产，**恰好且仅有**本批次新增的这 6 张：
    T_MapCardActive, T_MapCardIdle,
    T_Map_Town10HD, T_Map_Town01, T_Map_Town04, T_Map_Town07
统计："T_Holo*" 区域贴图被点名 **0 次**（它们由 UMG Widget 持有，GC 不会回收）。

**根因**（读代码 + 引擎源码）：
Host.cpp:163-166 把 6 个 brush 声明为**匿名 namespace 的文件作用域 static**：
    FSlateBrush MapCardFrameIdle;  FSlateBrush MapCardFrameActive;
    FSlateBrush MapCardShotBrush[4];
LoadMapCardAssets()（:184-205）用 LoadObject<UTexture2D> 拿贴图后
Brush.SetResourceObject(Texture)（:178）。
FSlateBrush::ResourceObject 是 TObjectPtr<UObject>，**只有当 brush 被某个 UObject 通过
AddReferencedObjects() 上报给 GC 时才会被保活**（SlateBrush.h:433-436、474）；
一个裸的 static brush 永远不会被上报 → 贴图在 GC 轮次里被回收，
随后 Slate 绘制路径解引用已回收对象 → 断言崩溃。
代码注释 "they live as long as the process does" 对 brush 成立，对 texture 不成立。

时间点吻合：引擎 BaseEngine.ini gc.TimeBetweenPurgingPendingKillObjects=61.1
（本工程 Config/DefaultEngine.ini 未覆盖）→ 正是启动后约 60 秒。

**本批次引入的判定**（有对照证据）：
- 本仓库同一模式 elsewhere 是**做对**的：STestPlatformUI.h:534
  TArray<TStrongObjectPtr<UTexture2D>> ThumbTextures; 用强引用保活缩略图贴图；
  TestPlatformHoloHost.h:157 也用 TStrongObjectPtr<UUserWidget> 保活 widget。
  新增的地图卡 brush 两样都没做。
- 历史日志对照（同一台机、同一工程）：
  - 崩溃签名出现于本批次之后的 4 份日志：
    holo_run-backup-13.19.12（125 告警 / 1 critical）、
    holo_run-backup-13.25.25（681 / 1）、
    holo_run-backup-13.37.00（153 / 1）、
    holo_run.log（145 / 1）——均在座舱启动后约 55~61 秒崩溃。
  - 本批次之前的 8 份日志（08.19 / 08.44 / 09.00 / 09.31 / 09.39 / 09.48 / 10.02 / 13.45）
    **告警 0、critical 0**；其中 10.01.39 → 11.08.41 那次连续跑了 **67 分钟**也不崩。
  - 旧几何头（Saved/holo/_check_header.h）里还有 MapCards[4] / ActiveBadgeOffsetX/Y，
    说明旧卡片是**画进 UMG 贴图**的（由 WBP 持有，GC 安全）；
    本批次把卡片改成 Slate 实时控件 + LoadObject 贴图，才引入这个悬垂引用。
  - 编译产物时效：Host.cpp 21:20:22、几何头 21:21:04、DLL 21:21:21 → DLL 晚于源码，
    且 DLL 内含 "T_MapCardIdle"/"T_MapCardActive"/"Shots/T_Map" 而**不含** "ActiveBadge"
    → 我跑的实机确为当前源码版本。

#### F-2（次级）"可滚动"只做到结构上，功能上当前永远滚不动

- 结构上确实用了 SScrollBox（Host.cpp:1145-1160，Orientation=Vertical），
  语义也正确：ScrollBarVisibility(Visible) + ScrollBarAlwaysVisible(false)。
  引擎源码 SScrollBar.cpp:335-355 ShouldBeVisible() 表明：非 always-visible 时，
  只有 Track->IsNeeded()（内容超出可视区）才显示滚动条；
  SScrollBox.cpp:1158-1180 OnMouseWheel() 也只在 ScrollBar->IsNeeded() 时吞掉滚轮。
- 但内容高度 = 4×235 + 3×14 = **982**，而 ListH = **984** → **不溢出**
  → 滚动条不出现，悬停左栏滚轮**什么都不会发生**。
- 也就是说：加了第 5 张卡（或卡片再高一点）才会开始滚。
  用户提的"做成可滚动的地图列表"，在当前 4 张卡的内容下**用户无法感知到"可滚动"**。
- 另外：地图列表是**硬编码 4 个 id**（MapCardIds），不是由后端目录驱动；
  而后端 /maps 目前只暴露 **2 张**（Town01、Town10HD）。
  点 Town04/Town07 会走 Host.cpp:1495-1499 的防御分支，提示
  "后端目录里没有地图 Town04，无法载入"——处理是妥当的，但列表与目录不一致的问题仍在。

#### F-3 通过的部分（渲染层面，4 条要求都确实实现了）

我自己抓的实机图 Saved/holo/vfy2_cockpit.png（1616x939，客户端原点 (8,31)，
1600x900，设计稿 1920x1080，缩放 0.8333）客观像素证据：

1) **无标题、无搜索框** —— 左栏顶部裁切（vfy2_topstrip.png）只见面板边框和第一张卡的亮青框；
   入库贴图 T_HoloLeft.png 本身也只是空面板。

2) **4 张卡各带一张真实关卡航拍图** —— 不是 OpenDRIVE 线框缩略图：
   - 与源 PNG 的归一化互相关（NCC，我自建 _vfy2_m.py，把实机卡内区域缩回 704x396 对比）：
       Town10HD 0.9996 / Town01 0.9910 / Town04 0.9997 / Town07 0.9995
     → 实机里贴的就是入库的那 4 张图，比例无拉伸。
   - 4 张 PNG 尺寸均 704x396；unique color 数 **26462 / 12574 / 21023 / 19179**
     （远高于纯色/线框，说明是真实画面）。
   - 我肉眼看了 T_Map_Town10HD.png（城市街区俯拍，含楼群/环路/树木）、
     T_Map_Town01.png（低密度街区俯拍）、T_Map_Town04.png（岛屿+海面+道路），
     都是真实关卡渲染画面。
   - 渲染来源可追溯：Saved/holo/sim_shots.log 尾部有
     "UActorDispatcher::Destroying actor: 'sensor.camera.rgb'" + Town07 的相机销毁记录
     → 由 render_map_shots.py 起模拟器 + RGB 相机实拍产生，不是手工拼图。

3) **选中卡亮青框 + ACTIVE 徽标** —— 逐卡统计"接近 #22d3ee"的像素：
       card0 Town10HD **993** / card1 0 / card2 0 / card3 0
   即只有选中卡有亮青框，未选中卡的描边 alpha=54（暗）在像素统计上不命中。
   徽标：card0 徽标区白色文字像素 **103**，card1/2/3 均为 **0**；
   放大图 Saved/holo/vfy2_badge.png 可见白字 "ACTIVE"（小瑕疵：SBorder 默认是描边而非实心块，
   所以不是实心青色药丸，而是深底+细青框+白字，仍可辨识）。

4) **名字颜色区分** —— 每张卡底部名字区最亮文字像素：
       Town10HD (255,255,255) 白   ← 选中
       Town01 (102,235,247) 青    ← 未选中
       Town04 (102,235,247) 青
       Town07 (102,235,247) 青
   (102,235,247) 正是 #22d3ee 的 sRGB 值，与 MapTeal() (0.133,0.827,0.933) 对应。

5) **几何与设计稿对得上** —— 实机卡框窗口 y 区间实测 94-290 / 302-498 / 509-705 / 717-913，
   与按 0.8333 缩放的设计预测 94.3-290.2 / 301.8-497.7 / 509.3-705.2 / 716.8-912.7 一致；
   实测卡内图区 unique color 15355 / 7282 / 10791 / 10090（真实影像）。

6) **卡片确实变小了** —— 旧激活大卡 382x400（见 Saved/holo/_check_header.h 的 MapCards[0]），
   新卡 370x235 → 高度为旧的 **58.75%**（题目所说"高度约为旧的 59%"吻合），
   宽度基本不变。全部 4 张统一紧凑行。

---

## 3. 发现（按严重度）

### 【严重】S1 — 地图卡贴图被 GC 回收 → 实机启动约 60 秒必崩
- 触发条件：启动座舱后静置约 60 秒（引擎 GC purge 周期 gc.TimeBetweenPurgingPendingKillObjects=61.1），
  无需任何用户交互。
- 影响：进程崩溃退出（Critical error → RequestExit(1)）。座舱不可用于任何超过 1 分钟的场景。
- 证据：见 §F-1 表格与崩溃栈；两次自跑复现（其中一次纯 idle）；生产者 3 份历史日志同签名；
  本批次之前 8 份日志（含一次连续 67 分钟）零告警零崩溃。
- 定位：Source/TestPlatform/Private/TestPlatformHoloHost.cpp:163-166（文件作用域 static brush）
  与 :169-205（LoadObject + SetResourceObject，无强引用保活）。
- 修复方向（供参考，本次未改代码）：把 6 个 brush 改为成员级并在宿主里用
  TStrongObjectPtr<UTexture2D>（或 FGCObject / AddToRoot）保活 texture；
  仓库内既有正确范式见 STestPlatformUI.h:534 的 ThumbTextures。

### 【中】S2 — "可滚动地图列表"功能上不可感知
- 触发条件：当前 4 张卡的内容高度 982 ≤ ListH 984，永远不溢出。
- 影响：滚动条不出现、左栏滚轮无反应，用户无法感知"可滚动"；列表也不会随后端目录增长
  （硬编码 4 个 id，后端目前只有 2 张）。
- 证据：§F-2；引擎 SScrollBar.cpp:335-355 / SScrollBox.cpp:1158-1180 的语义。
- 说明：这是"结构满足、功能不满足"，与用户原始要求 2 有出入。

### 【低】S3 — ACTIVE 徽标不是实心青色块
- SBorder 默认 brush 是细描边，BorderBackgroundColor(青) 只染出细框，
  实测呈现为深底 + 细青框 + 白字 "ACTIVE"。
- 影响：可辨识，不影响功能判定；仅与"青色徽标"的字面预期略有出入。

---

## 4. 我**没有**验证的部分（明确列出）

1. **点击卡片 → ACTIVE 切换的端到端交互**：未验证。第一次点击尝试时座舱已崩溃，
   点击脚本返回 NOT_FOUND（进程已死）。
   我只做了静态代码核对（UpdateMapCards 用 P->Config.MapId 与 MapCardIds 比较，
   Host.cpp:1167-1189）与初始态视觉验证，**没有**证明点击后徽标/亮框会正确移动。
2. **左栏滚轮手势实测**：未做手势注入。理由是内容 982 ≤ 984，本来也滚不动，
   手势只会得到"无变化"这一可从算术推出的结论；但"真机上滚轮是否被
   SHoloViewportCatcher 抢走"这一交互优先级问题因此**未被实测**。
3. **没有重新编译**：未执行 UBT/编译。依据是 DLL 时间戳（21:21:21）晚于全部相关源码
   （最新 21:21:04 几何头 / 21:20:22 Host.cpp），且 DLL 字符串含新符号不含旧符号；
   但"从当前源码干净重建能过编译"未被证明。
4. **没有重跑 apply_layout.py**：该脚本会写 UMG 资产（Content/ 下），
   超出只读审查范围。我依据的是已入库的 Saved/holo/apply_layout_report.json
   （changed=140, errors=[]）、磁盘 uasset 的存在性与 mtime（21:35:06）、
   以及实机运行日志无 "texture not found"。
5. **没有重跑 render_map_shots.py / prep_map_shots.py**：
   - shots_raw/ 目录为空，说明本次 4 张图**不是**走人工截图路径 prep_map_shots.py 产出的；
     它们是 render_map_shots.py 的产物（sim_shots.log 佐证）。
   - 我验证了产物的真实性（视觉 + unique color + NCC + 模拟器日志），
     但**未重跑渲染器**，因此取景数学"本轮修了取景"是否真的修好，只能从产物反推，未直接验证。
   - prep_map_shots.py 这条人工路径整体未被执行验证（其 TARGET_RATIO=350/197 与
     OUT 704x396 存在 0.06% 的比例不一致，属同一量级的可忽略瑕疵）。
6. **UMG 资产内部结构未逐项核对**：只确认了 140 个 TextBlock 全部命中
   （日志 "cached 140 of 140"）与左栏 21 条被隐藏，没有逐个 dump WBP 的控件树属性。
7. **未验证"地图卡缩到 2/3"的字面含义**：旧激活卡 382x400、新卡 370x235，
   高度比 58.75%、宽度比 96.9%，严格说不等于"宽高都变成 2/3"。
   本批次采取的是"取消独大 + 全部统一紧凑行 + 亮青框/ACTIVE 徽标区分"的落地方式
   （与本批次说明一致），我按该落地方式验收，未按字面 2/3 判定。

---

## 5. 环境与副作用说明

- 本轮启动过后端（127.0.0.1:8765，Saved/holo/start-backend.ps1）用于连通性验证。
- 两次座舱实例均由我启动，**均已因上述崩溃自行退出**；当前无遗留 UnrealEditor 进程。
- 未写入 Content/Carla/**；未触碰任何已跟踪文件；git status 与验收前一致
  （新增的只有 Saved/holo/ 下的证据文件与本报告）。
