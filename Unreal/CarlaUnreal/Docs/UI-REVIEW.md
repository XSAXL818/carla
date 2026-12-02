# UI 优化方案（评审结论）

> 来源：资深 UI/UX 评审（2026-11-29），基于 6 张实拍截图 + 通读 `STestPlatformUI.cpp` / `TestPlatformModule.cpp` / `catalog.py` / `session_runner.py`。
> **只讨论方案，未修改任何代码。** 所有条目都指到具体常量或行号。
> 技术约束：纯 Slate C++、1600×900、中间透明遮罩透出引擎画面、左栏 300px / 右栏 384px、深色主题、无图标资产。

---

## 一、三个「先别改 UI，先改这个」

这三条优先级高于所有视觉问题——它们是**功能缺陷**，不是外观问题。

### F1 运行中面板整块 Collapsed，界面上没有任何「停止」入口

**证据**：`Construct()` 的 `SVerticalBox` 用 `bUIVisible` 控制；`StartSessionNow()` 里 `SetUIVisible(false)`。底栏「停止」按钮就在这个 box 内。全项目 `EKeys::` 只出现在鼠标事件里，也没有 stop 控制台命令。

**后果**：跑起来之后唯一能停的方式是调 API——**这正是用户"必须重启客户端"的直接原因**。

### F2 车型目录 18 个，界面硬编码只显示前 9 个

**证据**：`RebuildVehicles()` 里 `if (... || Shown >= 9) continue;`

**后果**：被砍掉的恰好是出租车 / 救护车 / 警车 / 消防车 / 货车 / 厢货——**最有个性的 9 个永远看不到**，且界面无任何"还有更多"提示。

### F3 「停止」在配置态（preview）就可见

**证据**：底栏可见性用 `Session.IsActive() || Session.IsRunning()`，preview 也算 active。

**后果**：截图右下角「停止」和「进入 CARLA 世界」并排——**这就是用户说的"三者层级不清"的根源**。

### 附带纠正：Tesla Model 3 是 3 种漆色，不是 5 种

数据源 `Content/Carla/Config/VehicleParameters.json`。完整分布：

| 色数 | 车型 |
|---|---|
| 7 | Dodge Charger、Kia Niro |
| 6 | Nissan Patrol、Fuso Mitsubishi |
| 5 | Sprinter、Mustang、Audi TT、Impala |
| 4 | MINI Cooper、Mercedes Coupé |
| 3 | Tesla Model 3 |
| 1 | Lincoln MKZ、救护车、消防车、出租车、警车、可乐卡车、皇冠 |

**8 个车型只有 1 种颜色**——给它们显示色板是纯噪声。

---

## 二、信息架构

### 编号顺序是错的

区块编号 1→6 的实际视觉落点是：左 1、中上 3、中下 2、中下右 4、右栏上 5、右栏下 6。眼睛扫描路径是 1→3→2→4→5→6，**编号在 2/3 之间打结**。

**改法**（5 个字符串）：地图 `1`、主车路线 `2`、主车类型 `3`、天气 `4`、智驾算法 `5`、运行设置 `6`。摘要卡的 `=` 改成 `✓`。

### 「本次配置」摘要卡位置和职责都不对

**问题**：
1. 躺在右栏 `SScrollBox` 最底部——**需要滚动才能看到，恰恰在最需要确认的时刻不可见**
2. 内容是已可见的 5 个选择再抄一遍，唯一新增信息是算法 id 和一段 xodr 警告
3. **它会说谎**：截图里 `主车 —`，而 `BuildConfigJson()` 在 `EgoBlueprint` 为空时静默回落到 `vehicle.tesla.model3`——界面显示"—"、实际会生成 Tesla
4. 那段 xodr 警告是开发注释，占掉摘要卡 40% 面积

**改法**：
1. 从 `SScrollBox` 搬出来，做成右栏**固定底块**（`SVerticalBox` = 可滚动的[算法+运行] + 固定的[摘要+主按钮]）
2. 摘要行改成 6 行全量（补"背景车"），每行加"未选"红色标记
3. xodr 警告移出，改成 `?` 悬浮提示挂在路线区标题上
4. 主按钮「进入 CARLA 世界」放进摘要卡底部，顶栏那个删掉

---

## 三、按钮与状态机

### 当前权重是误导的

| 按钮 | 位置 | 样式 | 实际行为 | 问题 |
|---|---|---|---|---|
| 进入 CARLA 世界 → | 顶栏 | 实心青绿 Primary | `OnPrimaryClicked()` | 与底栏**完全重复**，同一个函数 |
| 进入 CARLA 世界 → | 底栏 | 实心青绿 Primary（更大） | 同上 | 两个"唯一主操作"等于没有主操作 |
| 载入预设 | 顶栏 | Ghost | **`ReloadCatalog()`** | 名字与行为完全不符，它不载入任何预设 |
| 停止 | 底栏 | Ghost | `StopSessionNow()` | 配置态就可见 |
| 隐藏路线 | 路线行 | **选中态青绿** | 切换叠加显示 | 和"城市环线"并列且同样青绿，看起来像两个都被选中 |

### 建议的分层

```
顶栏：品牌 | 服务器/会话/同步 chips | 刷新目录(Ghost, 小)
右栏固定底块：
  ┌ 本次配置 ─────────────┐
  │ 地图 / 主车 / 路线 …    │
  │ [ 进入 CARLA 世界 → ]   │  ← 唯一 Primary，全宽
  └───────────────────────┘
底栏：状态文字 | [停止](仅 running 时可见)
```

- 「载入预设」→ 改名**「刷新目录」**，移出主操作簇
- 顶栏主按钮**删除**；顶栏是状态区，底栏是运行控制区，主操作归右栏摘要卡
- 底栏「停止」可见性从 `IsActive() || IsRunning()` 改成 **`IsRunning()`**

### 最危险的语义错误

```cpp
// OnPrimaryClicked()
if (Session.IsRunning()) StopSessionNow();   // 动作 = 销毁会话
```

而 `UpdateChrome()` 在 running 时把按钮文案改成**「运行中 · 返回配置」**。

**文案说"返回"，动作是"销毁"。** 现在因面板被 Collapsed 而不可达，但一旦按 F1 的方案让面板在运行中可见，**这立刻变成数据丢失陷阱**。

**正确设计**：`返回配置` 和 `停止` 必须是两个动词。
- `返回配置` = 只 `SetUIVisible(true)`，会话继续跑，3D 中间照常显示跟随视角
- 此时六项配置全部**只读**（`IsEnabled(false)` + 顶部"运行中 · 配置已锁定"），否则用户会在跑的时候点地图触发 `preview_map` 把世界换掉
- `停止` = `StopSessionNow()`，加**二次确认**（同一按钮 3 秒内变"确认停止？"，不弹模态框）

### 缺陷 F1（跑完不恢复）的两个根因

1. **`stopping` 空档**：`stop()` 先置 `state="stopping"` 再 join 线程（最长 5 s）。`HandleSessionState()` 的恢复条件是 `Previous ∈ {running, preview}`——0.2 s 的轮询很可能正好看到 `stopping`，于是 `stopped` 到来时 `Previous=="stopping"`，**不恢复**。
   **改法**：记住最后一次隐藏面板时的状态，或把 `stopping` 也算作 running。
2. **`error` 会拆掉整个门禁**：`HandleSessionState()` 在 `State=="error"` 时先调 `ClearExpectedPreview()`，后者把 `bEntryMapArmed=false; bEntryFlowLeft=true`。随后 `TickRuntime()` 里 `bAllowed = bForceUI || bEntryMapArmed || bPanelManuallyShown` 三者全假 → **`RemovePanelFromViewport()`，本次运行剩余时间内面板彻底消失**。
   **改法**：会话报错不该被当作"用户离开了入口流程"。

### 运行不会自己结束

`run.max_duration_s`（前端发的是 300）在 `session_runner.py` 里**从未被读取**，`ego_arrived` 只记事件不停会话。所以跑完的车会永远停在那儿。

**建议**：到达终点 + N 秒静置后自动 `stop()`，让面板自己回来——**这比任何 UI 修补都更解决用户的实际痛点**。

---

## 四、车型选择区

### 颜色放哪一层：卡片内联，只在 >1 色时出现

```
┌──────────────────┐
│ [缩略图 288×162] │  ← 单色，不重新渲染（无美术管线）
│            [SUV] │  ← 类别徽标移到缩略图右上角
│ Tesla Model 3    │
│ ●●●○             │  ← 3 个 14px 色点，选中者加 2px 白环
└──────────────────┘
   ▔▔▔▔▔▔▔▔▔▔        ← 卡片底边 2px 该色条（远景一眼可辨）
```

- 色点用 `SButton` + `FSlateColorBrush`，**零资产**。颜色值来自 `VehicleParameters.json` 的 `RecommendedColors`（后端 `/vehicles` 加 `colors: [[r,g,b],…]` 字段）
- 缩略图**不重新渲染**（否则 18×7=126 张，违反无美术约束）
- 后端在 `_spawn_ego()` 里给 `bp` 设 `color` 属性，`BuildConfigJson` 加 `ego.color`

### 网格密度：9 → 18 的硬约束

评审当时 4 列 × 3 行 = 9 张（历史口径：这是**车型区**评审时的快照，车型目录 18 个而界面只显示前 9 个；与地图数量无关），占约 490 px 高，**3D 透明区只剩约 320 px（占屏高 36%）**——核心设计被挤成窄条。若放开到 18 张，5 行 ≈ 780 px，**3D 区会被压到 0**。

**推荐方案 A**：缩略图 208×117 → **160×90，5 列 × 2 行 = 10 张可见，其余滚动**。3D 区回到约 500 px。同时加一行**类别筛选 chips**（全部/轿车/SUV/跑车/货车/特种）——复用现有 `Chip()`，零新控件。

**必须做的**：删掉 `Shown >= 9` 硬编码。

### 悬停反馈的三个问题

1. **1.30 倍缩放会溢出卡片、压住邻居的图**（代码注释自己写着 "so it can spill over on hover"）。在 4 列网格里视觉上像排版坏了。
   **改法**：缩放降到 1.0，改为卡片底色提亮 + 顶部 2 px 青绿描边。旋转保留。
2. **`PrefetchAll()` 每次 hover 都跑**：16 帧 × 每张卡 = 16 次 HTTP + 16 次 `ImportBufferAsTexture2D`（**在游戏线程**）。鼠标横扫 9 张卡 = 144 次纹理导入，会掉帧。
   **改法**：首次 hover 延迟 150 ms，且只预取 4 个正角帧（00/04/08/12）。
3. **选中态几乎不存在**：现在只有 2 px `ColCardSel(0.065, 0.180, 0.155)` 的深墨绿边框。**全分辨率扫描整张截图，车型区命中 0 像素**。
   **改法**：三重叠加——`ColCardSel` 填底 + 2 px `ColAccent` 边框 + 缩略图左上角 `✓`（文字符号）。未选中卡降透明度到 0.85。

### 无图标资产下提升可辨识度

- **类别徽标化**：第三行文字（"轿车"/"SUV"）改成缩略图右上角小色块徽标，省一行高度
- **不用图标，用色**：类别映射到徽标底色（轿车=灰蓝、SUV=橄榄、跑车=紫、货车=棕、特种=橙）。纯 `FLinearColor` 常量
- 车型 id（`vehicle.tesla.model3`）不显示，只放 tooltip

---

## 五、地图选择区

### 有一行是废的

```
[Town01]
122 条道路 · 20 个路口
4 条预设 · 122          ← 第二个 122 就是上一行的道路数，重复
```

`MapCard()` 里 `"%d 条预设 · %d"` 第二个 `%d` 传的是 `Map.Roads`。**占掉每张卡 14 px × 9 张**（评审当时地图区 9 张卡的快照；现在面板只服务 `ALLOWED_MAPS` 的 `Town01`、`Town10HD` 两张）。

**改法**：`"4 条预设 · 最长 0.91 km"`。`FMapPreset` 已有 `LengthKm`，零新增数据。

### 真正缺的是"这张图是什么类型"

现在的决策依据是道路数和路口数——**这是工程师指标，不是用户选图的标准**。用户想的是"我要城市还是高速还是乡村"。

**改法**：加一行 9 条的静态标签（放后端 `catalog.py` 的 map 条目里作为数据）：`Town01 城镇 · 多 T 型路口`、`Town04 高速 · 山地`、`Town07 乡村`、`Town10HD 城市 · 高清`……

### 缩略图对比度不足（最影响选图效率）

`thumbs.py` 配色：`ROAD=(47,68,83)` on `BG=(10,16,21)` → **WCAG 对比度 1.89:1**（图形元素最低要求 3:1）。在 272×84 小图上几乎是一片深灰。

**改法**（三个常量 + 一个参数）：
- `ROAD` → `(92, 116, 136)`，线宽 1 → 2
- `ROUTE` 从橙 `(255,180,84)` → **洋红 `(255,40,210)`**，和 3D 叠加层 `ROUTE_COLOR_RGB` 完全一致
- **坑**：`thumb_png()` 缓存 key 是 `f"{map_name}|{preset}|{w}x{h}"`，**不含颜色**。改颜色必须清 `data/cache/previews/*-thumb-*.png`

### 另一处不一致

`MapCard()` 的缩略图 URL 写死 `preset=Map.Presets[0].Id`。所以**无论选哪条路线，左侧卡片上的线永远画第一条预设**。改成"若该图被选中则用 `Config.RoutePresetId`"——一行改动。

### 搜索框在骗人

`HintText` 写"搜索地图 / 标签…"，实际过滤条件只有 `Map.Id.Contains(Filter)`，**没有标签维度**。要么改 hint 为"按名称过滤"，要么等类型标签加好后一起纳入。

**不建议**：给每张图做 4 个预设的独立缩略图（36 张渲染）。

---

## 六、路线选择区

### 现在有两个"被选中"

一行 6 个 chip 里，「城市环线」和「隐藏路线」**同时是青绿选中态**。因为 `隐藏路线` 这个 toggle 用的是 `Chip(..., bShowRoute, ...)`，`bShowRoute=true` 就渲染成选中样式。

**改法**：路线开关从 chip 列表里拿出来，改成开关语义（`路线叠加 [开]`），或 Ghost 样式。**同一行里只能有一个青绿选中项。**

### 自定义路线入口是死按钮

```cpp
Chip("自定义 road / lane / s", false, nullptr, "自定义路线（下一步接入）")
```

`OnClicked == nullptr`，但 `Chip()` 仍然返回 `FReply::Handled()`——**看起来可点、点下去有按压反馈、什么都不发生**。

**建议：直接删掉**（不是暂缓）。功能没做之前，不响应的按钮比没有按钮更伤信任。

### 与 3D 叠加的联动：缺三件事

1. **没有起点/终点标记**。一条环线看不出方向。CARLA 的 `DebugHelper` 支持 `DrawPoint` / `DrawArrow` / `DrawString`（已确认 `LibCarla/.../DebugHelper.h` 有这四个方法），**零资产**：
   - 起点：绿点 + "起点"
   - 终点：琥珀点 + "终点"
   - 每 N 段加箭头指示方向
   **这一项对"这条路线怎么跑"的理解提升，比把线从 8 px 加粗到 12 px 大得多。**
2. **切换失败时静默不一致**：`Api->SetRoute(..., nullptr)` 回调传的是 `nullptr`。失败时 chip 已选中、3D 还是旧路线，无提示。
   **改法**：传回调，失败时回滚 `Config.RoutePresetId` 并提示。
3. **路线的"性格"没暴露**：`Town10HD.json` 每条预设都有 `note` 字段（"回到起点的闭环，适合反复起停与信号灯工况"），**这个字段从来没被读取过**。`Chip()` 已支持 tooltip 参数。
   **把 `note` 加进 `FMapPreset` 并作为 chip 的 tooltip——数据现成，改动极小，收益极高。这是全篇性价比最高的一条。**

---

## 七、参数区（右栏）

### 最大的问题是「同权重噪声」

右栏从上到下 5 段全是 10 px `ColMuted` 文字，间距统一 5–8 px，**没有分隔线，眼睛无法分组**。

| 问题 | 具体表现 |
|---|---|
| 分组标题和参数标签同色同大小 | "驾驶行为"（9px bold `ColDim`）和"驾驶风格"（10px `ColMuted`）几乎无法区分 |
| 一段开发文档占掉 4 行 | "参数由算法自描述：/algorithms 返回每个字段 schema…" |
| aside 是 API 路径 | `carla.agents`、`vehicle.*`、`world settings`、`CARLA 预设` |
| 复选框是黑方块 | `SCheckBox` 默认样式在深色主题上就是个黑洞，没有"勾" |
| 数值只在滑块右侧 | enum 和 bool 没有对应"值列"，无法纵向扫视 |
| 两处显示时钟，一个是真的 | 右栏"时间步长 0.05 s · 20 Hz"是**硬编码**；顶栏"同步模式 · 20 Hz"来自 `Session.FixedDelta`。掉出同步时顶栏说"已失去"、右栏还在说 20 Hz |

### 七条具体改法

1. **删掉 schema 说明**（4 行 → 0），或压成一行 `参数随算法自动变化`。**纯文案，右栏立刻多出约 70 px。**
2. **aside 换人话**：`carla.agents` → `2 个可用`；`vehicle.*` → `18 个车型`；`world settings` → 删；`CARLA 预设` → `6 个预设`。
3. **加分组分隔线**：每个 schema group 前插 `SBox().HeightOverride(1.f)` + `SBorder(ColLine)`，上边距 12 px。分组标题改 9 px bold `ColMuted`。
4. **bool 改成双态 chip，而不是复选框**：
   ```
   忽略红绿灯     [遵守] [忽略]
   忽略其他车辆   [遵守] [忽略]
   忽略停车标志   [遵守] [忽略]
   ```
   好处：(a) 没有丑陋的默认复选框；(b) 和 enum chip 视觉统一；(c) 值在右侧固定列可纵向扫视；(d) **语义比"勾选=忽略"这种否定式复选框清楚**（勾上一个叫"忽略红绿灯"的框，是忽略还是不忽略？）。**本区收益最高的一条。**
5. **给 ranged number 也加 −/+ 按钮**。`NumberParamRow()` 已为"无 range"实现了 −/+，复用到有 range 的分支。
6. **滑块两端加 min/max 小字**：`10` … `130`，9 px `ColDim`。
7. **时间步长改成真实值**：`Text("0.05 s · 20 Hz")` → 用 `Session.FixedDelta` 计算，和顶栏共用同一份数据（`bSyncLost` 时显示"—"）。**纯常量改动。**

### 另外两处"看起来能点但没用"

- **录制 `recorder`/`关闭`**：两个 chip 的 `OnClicked` 都是 `nullptr`，且 `recorder` 硬编码选中。后端 `run.record` 默认 true，**这个控件从来不影响任何东西**。
- **导出 `metrics.csv`/`events.json`/`config.json`**：`config.json` 显示未选中，但 `BuildConfigJson()` 里三个**永远都是 true**。

**建议：这两组降级成只读 KV 行**（`录制 recorder · 导出 metrics.csv + events.json + config.json`），9 px `ColDim`。

---

## 八、可落地改进清单（按收益/成本排序）

成本分类：**A = 纯改常量/文案**，**B = 需新增控件类型或调整布局**，**C = 需要新资产（暂缓）**

> **实施状态见 [§十一](#十一实施状态回填2026-12-01)**——2026-12-01 逐条核对源码与 `acceptance/` 回填，`done` 附 commit 或验收报告名，`open` 是仍未做的，`withdrawn` 是评审判断本身错了。

| # | 改进 | 成本 | 收益 | 具体改动 |
|---|---|---|---|---|
| 1 | 运行时给面板一个最小可见态（顶部细条：运行中/速度/时长/事件 + 返回配置 + 停止） | B | ★★★★★ | `SetUIVisible(false)` 时不清空整块，只 Collapse 左右栏与中下配置区 |
| 2 | 修 F1 的两个根因 | A | ★★★★★ | ① `stopping` 算作 running；② `error` 不再调 `ClearExpectedPreview()` |
| 3 | 删掉 `Shown >= 9` 硬编码 | A | ★★★★★ | 一行删除 |
| 4 | 车型卡 208×117 → 160×90，5 列 × 2 行 + 类别筛选 chips | B | ★★★★☆ | 3D 区从 320 px 回到约 500 px |
| 5 | 路线 `note` 接进 chip tooltip | A | ★★★★☆ | `FMapPreset` 加 `Note`；解析 `note`；`Chip()` 第 4 参数 |
| 6 | 路线加起终点 + 方向箭头 | A（后端） | ★★★★☆ | `draw_point` + `draw_string` + `draw_arrow` |
| 7 | bool 复选框 → 双态 chip（遵守/忽略） | B | ★★★★☆ | 复用 `Chip()` |
| 8 | 「载入预设」→「刷新目录」并移出主操作簇 | A | ★★★★☆ | 一个字符串 + 一次布局移动 |
| 9 | 底栏「停止」可见性 `IsActive()` → `IsRunning()` | A | ★★★★☆ | 一个条件 |
| 10 | 删顶栏重复主按钮，主操作移入摘要卡 | B | ★★★★☆ | 摘要卡从 `SScrollBox` 移到固定底块 |
| 11 | 编号改成阅读顺序（3 和 2 对调） | A | ★★★☆☆ | 5 个字符串 |
| 12 | 地图卡第三行改「最长 X km」 | A | ★★★☆☆ | `MapCard()` |
| 13 | 地图缩略图提对比度 + 路线改洋红 | A（后端） | ★★★☆☆ | `thumbs.py` 三个常量；**必须清缓存** |
| 14 | 地图卡缩略图用当前选中预设 | A | ★★★☆☆ | `MapCard()` URL 一行 |
| 15 | 悬停缩放 1.30 → 1.0 | A | ★★★☆☆ | 两个常量 |
| 16 | 选中车卡三重标记 | A | ★★★☆☆ | 填底 + 青绿边框 + `✓` |
| 17 | 删死 chip + 改「隐藏路线」样式 | A | ★★★☆☆ | 删一段 + 换样式 |
| 18 | 删右栏 4 行说明；aside 换人话 | A | ★★★☆☆ | 纯文案，省 70 px |
| 19 | 加 schema 分组分隔线 | B | ★★★☆☆ | 每 group 前插 1 px 线 |
| 20 | 时间步长接 `Session.FixedDelta` | A | ★★★☆☆ | 消除时钟矛盾 |
| 21 | ranged number 复用 −/+ + 两端 min/max | A | ★★★☆☆ | 复用已有分支 |
| 22 | 录制/导出降级为只读 KV | A | ★★☆☆☆ | 删 `Chip()`，改 `KV()` |
| 23 | 悬停预取延迟 150 ms + 只取 4 帧 | A | ★★☆☆☆ | `PrefetchAll()` |
| 24 | `SetRoute` 失败回滚选中态 | A | ★★☆☆☆ | 回调从 `nullptr` 改 lambda |
| 25 | 车卡内联色点（仅 >1 色车型） | B | ★★☆☆☆ | 后端加 `colors`；前端 `SButton` |
| 26 | 地图类型标签（9 条静态字符串） | A | ★★☆☆☆ | 后端 map 条目加 `tag` |
| 27 | 运行到达终点/超时自动停止 | B | ★★★★☆ | 读 `run.max_duration_s`；`ego_arrived` + N 秒后 `stop()` |
| 28 | 自定义天气编辑器 | B | ★☆☆☆☆ | **不建议**——右栏会翻倍长，6 预设已够 |
| 29 | 图标资产 | C | — | **暂缓**。缺的不是图标是**颜色和分隔** |
| 30 | 车型按颜色重渲染缩略图 | C | — | **暂缓**。18×7=126 张，无美术能力 |

---

## 九、如果只做 3 件事

**第一件：让运行中的界面存在（#1 + #2 + #9）**
现在按"进入 CARLA 世界"之后，屏幕上没有任何 UI，没有停止按钮，跑完也回不来——用户被迫重启客户端。这不是视觉问题，**是界面在运行期根本不存在**。做一条 48 px 运行条 + 修掉 `stopping`/`error` 两个恢复漏洞，产品才第一次算"能自己转完一圈"。

**第二件：让 18 个车型真的可见、且选中看得见（#3 + #4 + #16）**
硬编码 9 张卡把最有辨识度的 9 个车型（警车、救护车、消防车、出租车、货车）藏了起来，而选中态是一个在截图里找不到的深色 2 px 边框。缩到 160×90 摆 5 列 2 行、加类别筛选、选中态三重标记——同时把被吃掉的 3D 俯瞰区（现仅 320 px，占屏高 36%）还给核心设计。

**第三件：让路线和地图说同一件事（#5 + #6 + #13 + #14）**
`note` 字段、"起终点 + 方向箭头"、缩略图路线改洋红并跟随当前选中预设——这四条加起来几乎没有代码量，但把"我在选什么、它会怎么跑"从"看一条粉线猜"变成"一眼看懂"。地图缩略图 1.89:1 的对比度也在这条里一并修掉（**记得清缓存**）。

---

## 十、评审方法说明

以上全部基于**截图 + 源码静态阅读**，未启动编辑器或 PIE 验证运行时行为。F1 的两个根因是从代码路径推导的（`stopping` 中间态、`error` 触发 `ClearExpectedPreview`），建议实施前用一次"API 停止"实测确认哪条命中——**但两条都该修**。

---

## 十一、实施状态回填（2026-12-01）

回填方法：逐条对源码（`Source/TestPlatform/Private/STestPlatformUI.cpp`、`Platform/backend/app/*.py`、`Content/Carla/Config/*.json`）、
`git log -S` 与 `acceptance/` 报告核对，不按印象勾选。状态含义：

- **done** —— 已实现，并给出 commit 或验收报告名作为证据
- **open** —— 仍未做（给出当前代码位置，便于复核）
- **withdrawn** —— 评审本条判断本身不成立（写清原因）
- **unverified** —— 拿不出证据，既不敢标 done 也不敢标 open

### 一、三条「先别改 UI」的功能缺陷

| 条目 | 状态 | 证据 |
|---|---|---|
| F1 运行中面板整块 Collapsed，没有停止入口 | **done** | 运行条已存在：`STestPlatformUI.cpp:269-274`（`MakeRunBar()` / `RunBarVisibility()`），`ConfigVisibility()`（`:595`）只收配置屏不收面板；`b256ddb56`「运行期最小可见态、会话结束自动恢复、停止按钮可见性」；验收 `acceptance/20261201T050445Z-backlog-panel-0e8a7b550.md` PASS |
| F2 车型目录硬编码只显示前 9 个 | **open** | `STestPlatformUI.cpp:1676` `if (!Vehicle.Id.StartsWith(TEXT("vehicle.")) \|\| Vehicle.Cls.IsEmpty() \|\| Shown >= 9)` 仍在；`git log -S "Shown >= 9"` 只命中入库提交 `c9d2b7c42`，此后无人动过 |
| F3 「停止」在 preview 态就可见 | **done** | 底栏那个第二停止按钮已删（`:2243-2244` 注释说明它按 `Session.IsRunning()` 门控，正是修 F3 的地方）；运行期只有一个破坏性动词「停止并导出」（当时文案，现已改名「停止」；`:669`、`:822-834`），验收同上报告 |
| 附带纠正：Tesla Model 3 是 3 种漆色 | **done（评审正确）** | `Content/Carla/Config/VehicleParameters.json`：`Tesla Model3 -> 3 colours` |
| 附带纠正：「8 个车型只有 1 种颜色」 | **被修正** | 实测 25 条记录：7 条恰好 1 色、7 条 0 色（`RecommendedColors` 为空）、其余 3-7 色。数量与理由都对不上原文，按实测为准 |

### 二、信息架构 / 按钮与状态机

| 条目 | 状态 | 证据 |
|---|---|---|
| 编号打结（左1、中上3、中下2…） | **open** | 仍是 `地图=1`(`:963`)、`主车路线=3`(`:1027`)、`主车类型=2`(`:1063`)、`天气=4`(`:1079`)、`智驾算法=5`(`:2003`)、`运行设置=6`(`:2096`)——2/3 仍反着 |
| 摘要卡位置和职责（搬成右栏固定底块、6 行全量、xodr 警告移出） | **open** | 摘要仍是 `NumberedTitle(TEXT("="), "本次配置", …)`（`:2197`），xodr 说明仍在正文 |
| 顶栏与底栏两个重复主按钮 | **open** | 顶栏 `:578-590`（`PrimaryTopLabel`）与底栏 `:2255-2267`（`PrimaryBottomLabel`）都还在，同一 `OnPrimaryClicked()` |
| 「载入预设」名字与行为不符 | **open** | `:558` `Text(LOCTEXT("Preset", "载入预设"))` |
| 最危险的语义错误（文案说「返回」动作是销毁） | **done** | `OnPrimaryClicked()` 现在是视图动词：`STestPlatformUI.cpp:2515-2531`（`if (Session.IsRunning() \|\| bRunMode) { SetRunExpanded(!bRunExpanded); return; }`，注释写明它以前调 `StopSessionNow()`）；配置锁定提示在 `:681`；`66ecea202`「运行态只保留一套动词与一套状态文字」 |
| F1 根因①：`stopping` 空档导致不恢复 | **done** | `:2692` `if (Status.IsRunning() \|\| Status.State == TEXT("stopping"))`；`b256ddb56` |
| F1 根因②：`error` 调 `ClearExpectedPreview()` 拆掉门禁 | **unverified** | 评审点名的符号 `ClearExpectedPreview`、`bEntryMapArmed`、`bEntryFlowLeft`、`bAllowed`、`RemovePanelFromViewport` 在**当前源码**与 `git log -S` 的**全部历史提交**里都搜不到；无法证明该路径存在过，也无法证明它被修过。`b256ddb56` 确实修了「会话结束自动恢复」，但那是根因① |
| 运行不会自己结束（`run.max_duration_s` 从不被读） | **done** | `Platform/backend/app/session_runner.py:683-695`（`self.max_duration_s = _positive_float(run_cfg.get("max_duration_s"))`、`_arrived_reported`、`_auto_stop_started`、`_request_auto_stop`），`b256ddb56` |

### 三、车型选择区

| 条目 | 状态 | 证据 |
|---|---|---|
| 网格密度 9 → 18、卡 208×117 → 160×90、5 列 2 行 + 类别筛选 chips | **open** | 缩略图仍是 `208.f × 117.f`（`:1118`、`:1267`、`:1287`），类别筛选 chips 无（无 `全部/轿车/SUV` 字符串） |
| 悬停 1.30 倍缩放溢出 | **open** | `:1190` `ScaleBox->SetUserSpecifiedScale(1.30f)` 仍在，附近 `:1175`/`:1192` 仍是 hover 即 `PrefetchAll()` |
| `PrefetchAll()` 每次 hover 都跑 | **open** | `:1175`、`:1192` 直接调用，`:1233` 定义；无 150 ms 延迟、无「只取 4 帧」 |
| 选中态几乎不存在 | **open** | `:35` `ColCardSel(0.065f, 0.180f, 0.155f, 1.f)`，`:1303` `.BorderImage(&Brush(bSelected ? ColCardSel : ColCard))` —— 仍只有一重边框，无 `✓`、无填底、无未选中降透明 |
| 类别徽标化 / 不用图标用色 | **open** | 同上，无类别徽标实现 |
| 车卡内联色点（只 >1 色时） | **open** | 全文件搜不到 `RecommendedColors` / `colors` 的消费点；后端 `/vehicles` 也未输出该字段 |

### 四、地图选择区 / 路线选择区

| 条目 | 状态 | 证据 |
|---|---|---|
| 地图卡第三行「4 条预设 · 122」重复数字 | **open** | `:906` `FString::Printf(TEXT("%d 条预设 · %d"), …)` 仍在（第二个 `%d` 仍是道路数）|
| 地图类型标签（城镇/高速/乡村） | **open** | `Platform/backend/app/catalog.py` 无 `tag`/`note` 字段 |
| 缩略图对比度不足、路线改洋红 | **open** | `Platform/backend/app/thumbs.py:16-18` `BG=(10,16,21)`、`ROAD=(47,68,83)`、`ROUTE=(255,180,84)` 全是评审当时的原值 |
| 地图卡缩略图写死第一条预设 | **open** | `:911` `Map.Presets.Num() > 0 ? *Map.Presets[0].Id : TEXT("loop")` |
| 搜索框 hint 骗人 | **open** | hint 仍含「标签」，过滤仍只有名称（未随类型标签一起改，因为标签本身没做） |
| 「隐藏路线」与路线 chip 同时青绿选中 | **open** | `:1636` `Chip(bShowRoute ? 「隐藏路线」 : 「显示路线」, bShowRoute, …)` 仍用选中态样式 |
| 自定义路线死按钮 | **open** | `:1651-1653` `Chip(…, false, nullptr, "自定义路线（下一步接入）")` 仍在 |
| 路线起终点标记 + 方向箭头 | **open** | 后端只画线：`session_runner.py:2579-2580` 注释记录本引擎 `DebugHelper` 只有 `draw_line`（无 `draw_polyline`），全后端无 `draw_point`/`draw_arrow`/`draw_string` |
| 路线 `note` 接进 chip tooltip | **open** | `FMapPreset` 无 `Note` 字段；chip 标签只用长度（`:1659` `Preset.LengthKm`），tooltip 仍是「在 3D 画面里叠加显示规划路线」 |
| `SetRoute` 失败回滚选中态 | **open** | `:1627`、`:1643` 回调仍是 `nullptr` |

### 五、参数区（右栏）

| 条目 | 状态 | 证据 |
|---|---|---|
| 删 schema 说明（4 行 → 0）/ 压成一行 | **open** | `:2033` `WrappedText(LOCTEXT("AlgoNote", …))` 仍在 |
| aside 换人话 | **open** | `:1063` `vehicle.*`、`:2003` `carla.agents`、`:2097` `world settings`（还有 `CARLA 预设`）|
| schema 分组分隔线 | **open** | `ColLine` 只在 `:36` 定义，全文再无使用（无分隔线） |
| bool 复选框 → 双态 chip（遵守/忽略） | **open** | 全文搜不到「遵守」「忽略」字样，仍是 `SCheckBox` |
| ranged number 加 −/+ | **done** | `NumberParamRow()` 的 `:1514`/`:1524` `SetParamNumber(Param, ResolvedParam(Param).Number ∓ Param.Step)` 已覆盖 ranged 分支 |
| 滑块两端 min/max 小字 | **unverified** | 未逐帧核对渲染结果，只确认了 stepper 存在；min/max 小字的位置无法从源码单独判定 |
| 时间步长改成真实值 | **done** | `:3006`、`:3203` `else if (Session.IsActive() \|\| … Session.FixedDelta > 0.f)`；验收 `20261201T050445Z-backlog-panel-0e8a7b550.md` 的 P3「面板上时间步长一直写着 0.05 s · 20 Hz」判 PASS |
| 录制/导出降级为只读 KV | **open** | `:2152` `RecordWrap->AddSlot()[Chip(TEXT("recorder"), true, nullptr)]` 仍是 chip 且硬编码选中 |

### 六、清单里第 28-30 条

| 条目 | 状态 | 证据 |
|---|---|---|
| #28 自定义天气编辑器（评审写「**不建议**」） | **withdrawn** | 判断错误：该功能已实现并被独立验收通过——`f579a74be`「Add custom weather: a 7th chip with nine sliders, committing on release」，面板 `:1746`、`:1864`（`CustomWeatherTitle`「自定义天气」+ 9 个滑块），验收 `acceptance/20261201T0926Z-weather-custom.md` **PASS**。理由是「右栏会翻倍长」，实际做成了独立第 7 个 chip，右栏长度未翻倍 |
| #29 图标资产 | **open（按原评审「暂缓」）** | 仍未做，无图标资产；评审自己也标注为 C 类 |
| #30 车型按颜色重渲染缩略图 | **open（按原评审「暂缓」）** | 仍未做；`Content/Carla/Config/VehicleParameters.json` 里 7 个车型的 `RecommendedColors` 本就是空数组，重渲染收益更低 |

### 七、关于「我判断错的」——特别说明

- 本文**没有**「相机没跟随」这一条（全文搜 `没跟`/`不跟`/`跟丢`/`镜头不动`/`视角不动` 均 0 命中），所以不存在需要标的 `withdrawn`。
  用户所说「其实是过曝看不清」的那次误判，落在**车辆卡片图**上，而它在本文件里已被记为 `B9 ✅ 车辆卡片图过曝…（已修复）`
  （`Docs/BUGS-PENDING.md:156`，修复提交 `484a4a037`「车辆卡片图重新采集，修复过曝、取景过小与遮罩裁车」）。
- 本节唯一确认的评审判断错误是 #28（自定义天气「不建议」），已按 `withdrawn` 处理；另有两条数据性修正（Tesla 3 色成立、
  「8 个车型只有 1 色」不成立）与一条无法证实的根因（`ClearExpectedPreview`），都按 `unverified` / `被修正` 标注，不并入 done。

### 八、回填后的计数

| 状态 | 条数 | 备注 |
|---|---|---|
| done | 8 | F1、F3、语义错误、根因①、自动停止、ranged −/+、时间步长、Tesla 3 色核对 |
| open | 26 | 视觉/信息架构/参数区的主体，均附当前代码位置（含 #29/#30 两条原评审「暂缓」，共 28 条未做） |
| withdrawn | 1 | #28 自定义天气「不建议」 |
| 被修正 / unverified | 3 | 「8 个车型只有 1 色」、F1 根因②、滑块 min/max 小字 |
