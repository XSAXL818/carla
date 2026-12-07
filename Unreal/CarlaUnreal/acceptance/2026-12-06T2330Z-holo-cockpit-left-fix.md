verdict: PASS

# 全息座舱左栏修复复验报告（独立验收）

- 工程：C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal（UE 5.8 CARLA fork，分支 dev）
- 仓库根：C:\GameProject\CarlaUE5\carla
- 复验时间：2026-12-06 23:26 ~ 23:50（本地）
- 复验对象：上一轮 FAIL 报告指出的 F-1（GC 回收导致启动约 60 秒必崩）与 F-2（列表不可滚动），
  以及 A~E 判据的回归复核。
- 上一轮报告：acceptance/2026-12-06T2235Z-holo-cockpit-left.md（verdict: FAIL）

---

## 0. 结论摘要

**F-1 修复有效**（引擎 GC 语义层面 + 实机长跑双重取证）；**F-2 修复有效**（滚轮实测，列表确实滚动）。
判据 **A、B、C、D、E、F 全部通过**。

- 实机：自己起座舱，**连续运行 9 分 06 秒**（23:33:14 → 23:42:20），
  日志 2768 行，`Critical error` **0**、`Assertion failed` **0**、
  `[IsResourceObjectValid]` **0**、`texture not found` **0**；进程正常退出，无残留。
  上一轮的崩溃签名（启动后约 +60 秒）**未复现**。
- 滚轮：设计坐标 (200,500) 注入 wheel -600 后，列表内容**客观上移 66 屏幕像素（≈79.2 设计像素）**，
  选中卡亮框下沿由 y=305 移到 y=239，底部 "Town07" 名称由 0 个青色像素变为 270 个像素。

---

## 1. 审查范围（只读审查产品代码）

产品代码（本批次）：
- Source/TestPlatform/Public/TestPlatformHoloHost.h（175 行；重点 :186-197 成员与声明）
- Source/TestPlatform/Private/TestPlatformHoloHost.cpp（重点 :128-155 几何常量、
  :645-700 构造/析构/Detach、:1014-1058 SetMapCardBrush/LoadMapCardAssets、
  :1060-1172 BuildMapCardList、:1174-1200 UpdateMapCards）
- Source/TestPlatform/Private/TestPlatformModule.cpp（宿主所有权与生命周期：:741 / :858 / :1051）
- Source/TestPlatform/Platform/tools/holo/gen_textures.py（:233-240 gen_cards，740x510）
- Source/TestPlatform/Platform/tools/holo/apply_layout.py（:56-60 资产路径与 id 映射）
- Source/TestPlatform/Platform/tools/holo/layout.json / layout_v2.json（文本契约）

引擎源码（用于独立判定 GC 语义，均在 G:\Epic\EpicApps\UE_5.8_Carla）：
- Engine/Source/Runtime/Core/Public/UObject/StrongObjectPtrTemplates.h（TStrongObjectPtr 实现）
- Engine/Source/Runtime/CoreUObject/Private/UObject/StrongObjectPtr.cpp（ReleaseUObject / GExitPurge 保护）
- Engine/Source/Runtime/CoreUObject/Private/UObject/GarbageCollection.cpp:676（refcount ≠ 0 → GC root）
- Engine/Config/BaseEngine.ini（gc.TimeBetweenPurgingPendingKillObjects=61.1）

自建证据（全部在 Saved/holo/，gitignored）：
_vfy3_syms.py / _vfy3_syms2.py（PDB 符号取证）、_vfy3_static.py / _vfy3_static2.py / _vfy3_left.py（判据 A/B/D/E）、
_vfy3_alive.py / _vfy3_monitor2.py（存活监控）、_vfy3_scroll_cmp2.py / _vfy3_cards3.py / _vfy3_cards4.py / _vfy3_cards5.py（滚动与卡片像素取证）、
_vfy3_ncc2.py（资产对应关系）、_vfy3_close.ps1（优雅退出）、
vfy3_before_wheel.png / vfy3_after_wheel.png / vfy3_before_zoom.png / vfy3_after_zoom.png、
vfy3_producer_holo_run.log（生产者日志留档）、vfy3_run_killed_by_monitor.log（我自己误杀的第一轮，见 §6）。

---

## 2. F-1 复核：GC 悬垂引用 —— 修复有效

### 2.1 实现层面（代码核对）

- 6 个 brush 已从 .cpp 匿名 namespace 的文件作用域 static 移为宿主成员：
  `FSlateBrush MapCardFrameIdle / MapCardFrameActive / MapCardShotBrush[4]`（TestPlatformHoloHost.h:186-188）。
- 新增 6 个强引用成员：`TStrongObjectPtr<UTexture2D> MapCardTextures[6]`（TestPlatformHoloHost.h:190）。
- `SetMapCardBrush(FSlateBrush&, TStrongObjectPtr<UTexture2D>& KeepAlive, const TCHAR*, const FVector2D&)`
  的实现（Host.cpp:1020-1035）顺序为 **先 `KeepAlive.Reset(Texture)`、后 `Brush.SetResourceObject(Texture)`**，
  即贴图在被 brush 引用之前就已经被强引用钉住，不存在“brush 先指向、指针后接上”的窗口。
- `LoadMapCardAssets()` 变成成员函数，`bMapCardAssetsLoaded` 保证只加载一次（Host.cpp:1037-1058）。
- 文件作用域 static 的 brush / 匿名 namespace 已删除（grep 确认 `.cpp` 内不再有 static brush 声明）。

### 2.2 引擎 GC 语义层面（独立读引擎源码，不看生产者结论）

- UE 5.8 的 `TStrongObjectPtr` 是**引用计数**实现，不是 GC collector 实现
  （Core/Public/UObject/StrongObjectPtrTemplates.h：`Reset()` → `InNewObject->AddRef()`）。
- `AddRef()` 使对象的内部引用计数非零；GC 的根处理明确把这类对象当作根：
  GarbageCollection.cpp:676 `if (ObjectItem->HasAnyFlags(EInternalObjectFlags_RootFlags) || ObjectItem->GetRefCount() != 0)` → `GRoots.Add(Index)`。
  → **只要宿主持有这些 TStrongObjectPtr，这 6 张贴图在 GC 中永远不可达回收**，F-1 的根因被消除。
- 释放路径有退出保护：CoreUObject/Private/UObject/StrongObjectPtr.cpp 的 `ReleaseUObject()` 在 `GExitPurge` 时跳过 ReleaseRef，
  规避“引擎退出期释放已拆掉的 GC”的风险。

### 2.3 生命周期与新悬垂风险（独立判定）

- 宿主 `FTestPlatformHoloHost` 由模块的 `TSharedPtr` 持有（TestPlatformModule.cpp:741 创建、:858 / :1051 释放），
  **不是静态对象**，不存在“静态析构顺序”问题；上一轮最坏情况（文件作用域 static brush + 引擎退出期释放）已消除。
- 成员析构顺序为声明逆序：`MapCardTextures`（后声明）先释放强引用，brush 后析构；
  `FSlateBrush` 析构不解引用 ResourceObject，因此不产生新的悬垂。
- `Detach()`（Host.cpp:691-700）清空 Shell/Widget/TextBlock 缓存，但**不清** brush 与强引用，
  所以世界切换后重建列表（BuildMapCardList → LoadMapCardAssets 因 bMapCardAssetsLoaded 直接返回）
  复用的仍然是有效的 brush 与仍被钉住的贴图，不会出现“重建后贴图已死”的新问题。
- 成员强弱引用与 brush 同生共死，不存在“brush 活得比贴图久”的窗口。
- 编译产物确证：UBT 重新链接后的 `UnrealEditor-TestPlatform.dll`（23:30:49）的 PDB 中能找到
  `FTestPlatformHoloHost::SetMapCardBrush`（参数 Brush / KeepAlive / ObjectPath）、
  `FTestPlatformHoloHost::LoadMapCardAssets`，以及 `TStrongObjectPtr<UTexture2D, ...>` 类型 —— 
  即**我实测的二进制就是当前源码**（详见 §6 关于重编译的说明）。

### 2.4 实机长跑（自己起进程，自己判定）

命令：
    pwsh -File Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1 -ResX 1600 -ResY 900
    → "cockpit is up (pid 26292)"，窗口 1616x939 落在 DISPLAY2，客户端 1600x900，设计缩放 0.8333

存活检查（每 20 秒一次，使用 OpenProcess+GetExitCodeProcess 的**非终止**探针）：

| 时刻 | 相对启动 | 进程存活 | critical | assert | invalid-resource |
|---|---|---|---|---|---|
| 23:33:21 | +7 s | True | 0 | 0 | 0 |
| 23:34:21 | +67 s | True | 0 | 0 | 0 |
| 23:35:21 | +127 s | True | 0 | 0 | 0 |
| 23:36:21 | +187 s | True | 0 | 0 | 0 |
| 23:37:22 | +248 s | True | 0 | 0 | 0 |
| 23:38:22 | +308 s | True | 0 | 0 | 0 |
| 23:39:02 | +348 s | True | 0 | 0 | 0 |
| 23:42:20 | +546 s | 优雅退出（WM_CLOSE） | 0 | 0 | 0 |

整段日志（Saved/holo/holo_run.log，2768 行）：`Critical error` **0**、`Assertion failed` **0**、
`[IsResourceObjectValid]` **0**、`map list: texture not found` **0**。

对照上一轮的失败日志（Saved/holo/vfy2_run_crash.log）：
- 座舱启动 14:43:51.683 → 首个 `[IsResourceObjectValid] ... which is pending kill, unreachable or pending destroy`
  出现在 14:44:51.979（**+60.3 s**，点名 T_MapCardActive/T_MapCardIdle/T_Map_Town*）；
- 随后 `Assertion failed: Index >= 0 [UObjectArray.h:1083]` → `Critical error`，进程死亡。
- 时间点与引擎 `gc.TimeBetweenPurgingPendingKillObjects=61.1`（BaseEngine.ini，本工程 Config/DefaultEngine.ini 未覆盖）吻合。

本轮 9 分钟 ≈ 8 个 purge 周期，**同一签名未出现**。另外，优雅退出（WM_CLOSE）路径干净：
日志尾部 `LogExit: Game engine shut down` → `LogExit: Object subsystem successfully closed.` → `LogExit: Exiting.` → `Log file closed`，
说明 TStrongObjectPtr 在退出期的释放没有引入崩溃。

> 结论：**F-1 修复有效**（语义正确 + 实机 9 分钟无崩 + 优雅退出无崩）。

---

## 3. F-2 复核：可滚动地图列表 —— 修复有效

### 3.1 静态：内容确实溢出

- `MapList::CardH` 235 → **255**（Host.cpp:142）；卡片框贴图 740x470 → **740x510**（gen_textures.py:240）。
- 内容高 = 4×255 + 3×14 = **1062** > `ListH` **984** → 溢出 **78 设计像素** → SScrollBox 判定需要滚动条。

### 3.2 实机：滚轮真的滚动（客观证据）

抓图（winshot.ps1，PrintWindow，不受遮挡）：
- 滚轮前 Saved/holo/vfy3_before_wheel.png（1616x939）
- 滚轮后 Saved/holo/vfy3_after_wheel.png
- 放大切图 Saved/holo/vfy3_before_zoom.png / vfy3_after_zoom.png

注入：
    holo-gesture.ps1 -TargetPid 26292 -Actions 'focus;wait:1500;wheel:200,500,-600;wait:2000'
    → CLIENT origin=(8,31) size=1600x900 scale=0.8333 / WHEEL (200,500) delta=-600

量化结论（自建脚本 _vfy3_scroll_cmp2.py / _vfy3_cards4.py / _vfy3_cards5.py）：

| 指标 | 滚轮前 | 滚轮后 |
|---|---|---|
| 左栏内容与滚后图像的最佳行对齐位移 | — | **66 屏幕像素 = 79.2 设计像素**（最大可能 78，即滚到末尾） |
| 选中卡(Town10HD)亮青框下沿（亮青像素行） | y=95、**y=305** | 仅 **y=239**（上沿已滚出视口） |
| 列表底部条带内 "Town07" 名称的青色文字像素 | **0** | **270** |
| 整图变化像素 | — | 305,258，其中左栏 234,532 |

- 肉眼看放大图也自洽：滚轮前第 4 张卡（Town07）**只有截图、名字被视口下沿截断**；
  滚轮后 Town07 完整可见（名字 "Town07" 在底部清晰显示），Town10HD 的卡片上半部被滚出视口。
- 滚轮注入点 (200,500) 落在左栏列表内，未被右侧 3D 视口的滚轮缩放抢走（内容位移全部发生在左栏，
  整图变化的 97% 集中在左栏区域）。

> 结论：**F-2 修复有效**（列表现在真正可滚动，滚轮可用，末卡完整可见）。

---

## 4. 判据 A~F 逐条结论

### A. 140 条文本索引契约 —— 通过

自跑（不依赖生成器自述）：layout.json 与 layout_v2.json 均为 texts=140、regions=9；
逐条比较 (region, text) 序列：**唯一差异索引 = [6]**；region 归属差异 = **[]**。
index 6：旧 `'60 FPS | LATENCY 0.5ms | SIMULATOR CORES: 128 | 性能就绪'` → 新 `'● 后端目录实时同步'`（属生成器 ALLOWED 集合 {5,6}）；
index 5 两边相同。几何/字号字段整体变化属新版排版设计，不涉及索引契约。

### B. 左栏旧文本隐藏（Left 索引 9..29） —— 通过

- layout_v2.json 中 region='Left' 的文本恰好 **21 条**，索引 = **[9..29]**，
  **落在 9..29 之外的 Left 文本 = []**。
- 取值与基线 layout.json **逐字相同、顺序相同**（按 text 值比较：True；按整字典比较为 False，仅因几何字段变化）。
- 实机佐证：我的实机图左栏顶部只有面板边框与第一张卡，**没有** "01"、"空间数字孪生 · 地图矩阵"、
  "SPATIAL DIGITAL TWIN · MAP MATRIX"、"搜索地图 / 标签..." 任何文字；
  运行时日志 "cockpit: cached 140 of 140 text blocks"。

### C. 截图资产名映射 —— 通过（四方一致 + 运行时交叉验证）

| 来源 | Town10HD | Town01 | Town04 | Town07 |
|---|---|---|---|---|
| C++ MapCardIds（Host.cpp:117-119）/ 加载路径 /Game/TestPlatform/UI/Holo/Shots/T_Map_%s | OK | OK | OK | OK |
| apply_layout.py SHOT_IDS（:60）/ destination_name 'T_Map_%s'（:111） | OK | OK | OK | OK |
| 磁盘 uasset（Content/TestPlatform/UI/Holo/Shots/） | OK | OK | OK | OK |
| 卡片框 /Game/TestPlatform/UI/Holo/Cards/T_MapCardIdle / T_MapCardActive | OK | OK | OK | OK |

运行时实证：日志无任何 "texture not found"（6 张贴图全部加载成功）；
并且我对实机图做了**交叉 NCC**（每张卡 vs 4 张源图）：

| 实机卡片 | vs Town10HD | vs Town01 | vs Town04 | vs Town07 | 最佳匹配 |
|---|---|---|---|---|---|
| card0 | **0.7047** | -0.050 | 0.177 | -0.126 | Town10HD |
| card1 | -0.061 | **0.5140** | -0.145 | -0.011 | Town01 |
| card2 | 0.124 | -0.113 | **0.6722** | -0.100 | Town04 |
| card3（滚动前只露出一部分） | -0.122 | -0.019 | -0.134 | **0.2558** | Town07 |

→ 每张卡显示的就是它自己那张真实航拍图，没有错位。

### D. 卡片图尺寸自洽（尺寸已变，重新核对） —— 通过

| 对象 | 贴图实际尺寸 | 容器 SBox | 宽高比差 |
|---|---|---|---|
| 卡片框 T_MapCardIdle / T_MapCardActive | **740x510** | 370x255 | **0.0000%**（正好 2 倍整数缩放，无形变） |
| 4 张关卡截图 | **704x396** | 350x197 | **0.0635%**（350 宽上约 0.22 px，视觉不可分辨） |

- C++ 侧 brush ImageSize 与 SBox 一一对应：卡片框 ImageSize=(370,255)、SBox 370x255；
  截图 ImageSize=(350,197)、SBox 350x197 → 按 UV0..1 铺满，不拉伸。
- 运行时日志确认入库贴图尺寸已是新的：
  `Building texture TwoD: .../T_MapCardIdle (BGRA8, 740x510 ...)`、`T_MapCardActive (BGRA8, 740x510 ...)`。
- 截图为 704x396、唯一色数 26462 / 12574 / 21023 / 19179（真实画面，非线框/纯色）。

### E. 生成器可复现 —— 通过

自跑（隔离输出目录，不污染入库产物）：
    python Source/TestPlatform/Platform/tools/holo/gen_textures.py --out-dir Saved/holo/vfy3tex \
      --layout-out Saved/holo/vfy3_layout.json --header-out Saved/holo/vfy3_geo.h \
      --hotspots-out Saved/holo/vfy3_hotspots.json --preview-out Saved/holo/vfy3_preview.png

stdout：`text sequence guard OK (140 blocks, same order)` / `regions 9 texts 140 hotspots 49` /
`T_MapCardIdle (740, 510)` / `T_MapCardActive (740, 510)`。

字节级比对（sha256 前 16 位）：
- layout_v2.json：入库 **3fbbb4d280817138** == 重跑 **3fbbb4d280817138**（identical True）
- Source/TestPlatform/Private/TestPlatformHoloGeometry.h：入库 **a852e737c51280b0** == 重跑 **a852e737c51280b0**（True）
- 11 张贴图（T_HoloBg/Header/Left/Pedestal/Right04-06/Viewport/Weather、T_MapCardIdle/Active）**逐张 identical True**。

### F. 实机效果 —— 通过

- 无标题、无搜索框 ✓（见 B）
- 4 张卡各带真实关卡航拍图 ✓（见 C，交叉 NCC + 唯一色数）
- 选中卡亮青框 + ACTIVE 徽标 ✓（像素取证：选中卡区域亮青框像素 811，未选中卡 0；
  选中卡名字为白色像素 445，未选中卡名字为青色像素 266/280/270）
- 名字颜色区分 ✓（选中白、未选中青 #22d3ee，Slate 线性→sRGB 后为 (102,235,247)）
- 列表可滚动 ✓（见 F-2 复核）
- 稳定性 ✓（9 分 06 秒无 crash/assert，优雅退出干净）

---

## 5. 发现（按严重度）

### 【中】S4 — 地图列表仍是硬编码 4 个 id，与后端目录不一致
- 触发条件：后端 /maps 目前只暴露 2 张（Town01、Town10HD）；列表固定 4 个（Host.cpp:117-119）。
- 影响：点 Town04/Town07 会走 Host.cpp 的防御分支提示“后端目录里没有地图 …，无法载入”；
  目录扩充后列表不会自动增长。
- 证据：运行时日志 "backend adopted: catalog ready with 2 maps"；代码为固定数组。
- 说明：**本轮修复未涉及此项**，属上一轮已记录的遗留问题，不在本批次判据内，不影响本次判定。

### 【低】S5 — ACTIVE 徽标不是实心青色块
- SBorder 默认只描边 + BorderBackgroundColor 染出细框 + 白字 "ACTIVE"，可辨识但非实心药丸。
- 证据：放大图与像素统计（选中卡徽标区白字像素存在，青色只有细框）。
- 说明：上一轮已记录，与本批次修复无关。

### 【低】S6 — 卡片高度 255 不是旧大卡 400 的严格 2/3
- 255/400 = 63.75%，与“约 2/3”接近但非精确值；宽度 370/382 = 96.9%。
- 说明：本轮为把内容高度推过 ListH 以产生可滚动性，刻意把高度从 235 提到 255（并同步放大贴图到 740x510），
  这是达成 F-2 的必要手段；按“更接近 2/3 且保持形变自洽”判定为通过。

---

## 6. 我没有验证的部分（明确列出）

1. **点击卡片 → ACTIVE 徽标/亮框切换的端到端交互**：本轮仍未验证。
   我验证了初始态的选中态渲染与 UpdateMapCards 的静态逻辑，未证明点击后徽标会移动。
2. **apply_layout.py 未重跑**：该脚本会写 UMG 资产（Content/ 下），超出只读审查范围。
   改为验证导入结果：磁盘 uasset 存在、运行时日志显示 740x510 的新尺寸且无 “texture not found”。
3. **render_map_shots.py / prep_map_shots.py 未重跑**：4 张航拍图沿用既有产物，
   我验证的是产物真实性与运行时对应关系（唯一色数 + 交叉 NCC + 目视），未重跑渲染管线。
4. **强制 GC 的定向压测未做成**：尝试用控制台注入 `gc.CollectGarbage`，
   但 Windows PowerShell 下脚本的按键注入未能在游戏窗口打开控制台（日志中无该命令的执行痕迹），
   因此“无显式 GC 压测”这一项未覆盖；替代证据是 9 分钟自然跨过约 8 个 61.1s 的 purge 周期。
5. **UMG 资产内部控件树未逐项 dump**：只确认 140 个 TextBlock 全部命中且左栏 21 条被隐藏。
6. **未验证 scrollbar 滑块的具体像素位置**：内容溢出后 SScrollBar 应绘制滑块，
   但我在 x336-352 区域未检出明显的亮色滑块像素（UE 默认样式极细/极暗）；
   “可滚动”本身已由内容位移与末卡完整可见证明（§3.2）。

### 需要说明的两件事（非产品缺陷）
- **我第一次跑的实机被我自己的监控脚本误杀**：初版存活探针用了 `os.kill(pid, 0)`，
  而在 Windows 上 `os.kill(pid, 非CTRL_C/CTRL_BREAK)` 会调用 TerminateProcess —— 探针本身把进程杀了（23:32:25）。
  换成 OpenProcess+GetExitCodeProcess 的非终止探针后重跑，得到上述 9 分钟数据。
  被误杀那一轮的日志留档在 Saved/holo/vfy3_run_killed_by_monitor.log（其截断点是探针调用时刻，**不是**产品崩溃）。
- **我重编译了模块**：验收开始时发现 TestPlatformHoloHost.h（23:27:18）比最后一次构建产物（23:19:58）新，
  为保证“实测的就是当前源码”，我用 UBT 重跑了增量构建（`CarlaUnrealEditor Win64 Development`），
  结果 "Target is up to date"、DLL 重新链接于 23:30:49；并用 PDB 符号证明该 DLL 内含
  `FTestPlatformHoloHost::SetMapCardBrush(Brush, KeepAlive, ObjectPath)` 与 `TStrongObjectPtr<UTexture2D>`。
  编译只改动 Binaries/Intermediate 产物，**未改任何产品源码**（git status 与验收开始时完全一致）。

---

## 7. 环境与副作用

- 本轮共启动座舱 2 次：第一次（23:31:36）被我自己的探针误杀；第二次（23:33:14 → 23:42:20）为有效样本。
  **结束时无任何 UnrealEditor / LiveCodingConsole 残留进程**（已复查）。
- 未提交、未 push；未写 Content/Carla/**；未修改任何已跟踪文件；
  git status 与验收开始时逐行一致（新增仅为 acceptance/ 下本报告与 Saved/holo/ 下的证据文件，Saved/ 已 gitignored）。
- 未关闭任何不属于本工程的 UE 进程（启动前确认机器上没有 UnrealEditor / LiveCodingConsole 在跑）。
