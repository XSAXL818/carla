# CARLA 全息座舱 · 字体与排印美术规范（Typography Spec v1.0）

> 适用范围：`TestPlatform` 全息仿真座舱（UMG / Slate / 离屏烘焙贴图 / 后续新增界面与 HUD）。
> 所有源码脚本与资产路径均以本仓库为真源，**不依赖宿主机器系统字体**，换机构建效果一致。

---

## 1. 字体家族架构（三套分工明确的专属字体）

为消除「静态标题科幻、运行时正文仍是 UE 默认 `Roboto + DroidSansFallback`」的割裂感，本规范建立一套 **Display + Sans + Tabular Mono** 三分字体体系，全套由源码脚本 [build_carla_fonts.py](fonts/build_carla_fonts.py) 与 UE 导入脚本 [build_ue_fonts.py](fonts/build_ue_fonts.py) 确定性构建：

| 角色 | UE 复合字体资产 (`/Game/TestPlatform/UI/Holo/Fonts/`) | 底层字面（Inline 嵌入） | 设计基因 | 适用场景 |
|---|---|---|---|---|
| **展示体 (Display)** | `UF_CarlaHoloDisplay` | `CarlaHoloDisplay.ttf`（自研） + `CarlaHoloCJK-Bold` 回退 | 45° 切角 + 局部 2.5px 工业断笔；18×24 网格（`CapHeight=720 / UPM=1000`），与 `01–06` 模块编号完全同源 | 顶部主标题品牌字、模块编号 `01–06`、模块标题、`Town10HD` / `ACTIVE` / `Selected` 徽章、主 CTA |
| **界面黑体 (UI Sans)** | `UF_CarlaHoloSans` | `CarlaHoloCJK-{Regular 440 / Medium 540 / Bold 700}`（基于开源 SIL OFL 1.1 `Noto Sans SC` 针对暗底 HUD 调校字重） | 现代几何无衬线，暗底抗光晕（Regular 略提至 440 防发虚、Medium 540 适配控件标签、Bold 700 负责强层级） | 页签、按钮、下拉项、复选框、表单说明、状态摘要、中文正文 |
| **等宽遥测体 (Tabular Mono)** | `UF_CarlaHoloMono` | `CarlaHoloMono.ttf`（自研严格 `600 UPM` 等宽） + `CarlaHoloCJK-Regular` 回退 | 同源 45° 切角但**无断笔**、略轻笔画；数字与符号严格等宽，斜杠零 `0` 防与 `O` 混淆 | `50.0 km/h`、`2.0 m`、`-145°`、`60.0 FPS`、`127.0.0.1:2000`、滑块百分比、状态栏、文件名（`metrics.csv`） |

### 视觉基因参数（源码铁律）
- **自研 `CarlaHoloDisplay`**：`UPM = 1000`，`Ascender = 820`，`Descender = -180`，`CapHeight = 720`（`24 × 30`），`xHeight = 516`（71.7% 大字怀，保证小字号清晰）；竖画 `3.8` / 横画 `3.4` / 外拐角 45° 斜切 `4.5` / 内腔倒角 `2.0` / 工业断笔 `2.5`（仅出现在大写与数字的结构转角，**小写 `a–z` 保持不断笔**）。
- **自研 `CarlaHoloMono`**：全部 ASCII 字符固定步进 `600 UPM`（`20.0` 设计单位），竖画 `3.1` / 横画 `2.8` / 外切角 `3.5` / 无断笔 / 带斜杠 `0`，保证数值实时刷新时列宽零抖动。
- **中文静态字重**：深蓝磨砂玻璃底上的浅色字存在轻微辉光膨胀效应，因此将正文定为 `wght=440`（Regular）、控件定为 `wght=540`（Medium）、标题定为 `wght=700`（Bold）。

---

## 2. 七级字阶体系（1920 × 1080 设计基准）

> **UMG 字号换算铁律**：UMG `FSlateFontInfo.Size` 单位为 `pt`（96 DPI 下 `1 pt = 4/3 px`），写入 UMG 时一律使用 `design_px × 0.75`。

| 字阶 | 名称 | 设计字号 (px) | UMG 字号 (pt) | 字体资产 & Typeface | 字距 (px) | 行高倍数 | 默认色值 / 材质 | 典型用例 |
|---|---|---|---|---|---|---|---|---|
| **T1** | Hero 顶栏主标题 | `28` | `21.0` | `UF_CarlaHoloDisplay` · Bold | `+1.2` | `1.20` | `M_HoloFontMetallic`（或 `#FFFFFF`） | `CARLA 自动驾驶云端仿真测试中心` |
| **T2** | ModuleNum 模块编号 | `24` | `18.0` | `UF_CarlaHoloDisplay` · Bold | `+1.5` | `1.00` | `M_HoloFontCyan`（`#E6FCFF→#22D3EE→#0B5E7A`） | `01` `02` `03` `04` `05` `06` |
| **T3** | ModuleTitle 模块标题 | `22` | `16.5` | `UF_CarlaHoloDisplay` · Bold | `+1.0` | `1.20` | `M_HoloFontMetallic`（`#FFFFFF→#B8F2FF→#3EB6D6`） | `地图卡片`、`主车模型配置`、`智驾决策` |
| **T4** | Tab / Primary CTA | `18` | `13.5` | `UF_CarlaHoloSans` · Bold（英文走 Display） | `+0.6` | `1.20` | `#FFFFFF`（未选 `#C2DCF0`） | `场景配置 / 场景库 / AI创建`、`进入 CARLA 世界 →` |
| **T5** | Control 控件正文 | `16` | `12.0` | `UF_CarlaHoloSans` · Medium | `0.0` | `1.30` | `#CFE3F2`（高亮 `#FFFFFF`） | 按钮 `载入预设`、算法行、太阳方位角、表单项 |
| **T6** | Telemetry 遥测读数 | `15` | `11.25` | `UF_CarlaHoloMono` · Regular | `+0.4` | `1.25` | `#22D3EE` / `#EEF8FF`（告警 `#F59E0B`） | `50.0 km/h`、`2.0 m`、`-145°`、`0%`、`127.0.0.1:2000` |
| **T7** | Micro 徽章与注脚 | `12–13` | `9.0–9.75` | `UF_CarlaHoloMono` / `UF_CarlaHoloSans` · Regular | `+0.8~1.1` | `1.35` | `#8FB2CC` / `#6F8EA8` | 视口英文铭牌、状态栏、说明小字、`metrics.csv` |

---

## 3. 色彩、材质与发光配方

### 3.1 运行时字体材质（UE `MD_UI` 轻量材质）
位于 `/Game/TestPlatform/UI/Holo/Fonts/`，均以 `TexCoord[0].V`（字形纵坐标 `0=顶 → 1=底`）驱动三段纵向金属渐变，并与 `VertexColor` 相乘（保留 UMG `ColorAndOpacity` 动态变色与淡入淡出能力）：

| 材质资产 | Top (`V=0`) | Mid (`V=0.48`) | Bottom (`V=1.0`) | EmissiveBoost | 暴露参数（可建 MI） | 适用字阶 |
|---|---|---|---|---|---|---|
| `M_HoloFontMetallic` | `#FFFFFF` | `#B8F2FF` | `#3EB6D6` | `1.15` | `TopColor` / `MidColor` / `BottomColor` / `MidStop` / `EmissiveBoost` | T1 Hero、T3 模块标题、重要动态标题 |
| `M_HoloFontCyan` | `#E6FCFF` | `#22D3EE` | `#0B5E7A` | `1.20` | 同上 | T2 编号、关键遥测大数字、选中态徽章 |

### 3.2 纯色语义 Token（非金属材质文本）
| 语义 | Hex | 用途 |
|---|---|---|
| `Text.Primary` | `#FFFFFF` | 激活页签、主按钮、当前选中焦点 |
| `Text.Title` | `#EEF8FF` | 次级标题、关键数值 |
| `Text.Body` | `#CFE3F2` | 常规控件标签、下拉正文 |
| `Text.Secondary` | `#C2DCF0` / `#8FB2CC` | 未激活页签（高对比 `#C2DCF0`）、属性键名（`#8FB2CC`） |
| `Text.Muted` | `#6F8EA8` | 辅助解释、长段说明文字 |
| `Text.AccentCyan` | `#22D3EE` | 活跃遥测值、主车名、选中路线 |
| `Text.AccentTeal` | `#2DD4BF` | 成功状态、已启用能力标签 |
| `Text.Warning` | `#F59E0B` | 警告、待确认状态、异常提示 |

### 3.3 阴影与轮廓规则
- **深色玻璃底板上的运行时文字**：统一挂轻投影 `ShadowOffset = (0, 1.5)`、`ShadowColor = #020812 (α 0.85)`；**禁止**对 14px 以下正文加粗外描边（易糊字）。
- **大号全息标题（≥ 22px）**：可叠加 `OutlineSize = 1`（`#22D3EE α 0.40`），与 `M_HoloFontMetallic` 配合得到冰白金属 + 青色边缘光感。
- **不透明度底线**：所有运行时 UMG 文本保持 `RenderOpacity = 1.0`，**禁止**随外围玻璃底板的边缘渐隐场一起变灰。

---

## 4. 中英混排、数字与对齐纪律

1. **中英 / 中数间距**：中文与英文或数字之间统一加 1 个半角空格（如 `Town10HD 城市环线`、`50.0 km/h`、`02 / 主车模型配置`），避免紧贴。
2. **数值与单位**：数值和单位之间保留半角空格（`50.0 km/h`、`2.0 m`），唯独度号 `°` 和百分号 `%` 紧贴数字（`-145°`、`10%`）。
3. **动态数值强制等宽**：凡会实时跳变的数字（速度、帧率、角度、百分比、IP:Port、倒计时）一律使用 `UF_CarlaHoloMono` + 右对齐或固定列宽，禁止使用比例字体导致界面左右抖动。
4. **倾斜控件（±5° 顶栏等）抗锯齿**：旋转后的文字与外框保持统一中心 `RenderTransformPivot = (0.5, 0.5)`；高亮细线必须用 `MakeLines(bAntialias=true)` 或 4× 超采样贴图，禁止用 `SBorder` 纯色矩形旋转。
5. **140 文本索引契约**：替换座舱 UMG 字体时仅改 `FSlateFontInfo`（`font_object` / `typeface_font_name` / `font_material` / `size` / `letter_spacing`），不增删、不重排 `T000..T139`。

---

## 5. 构建与复现流程

```powershell
# 1) 生成自研 Display / Mono TTF，并从 NotoSansSC-VF 切出静态中文字重
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' Source/TestPlatform/Platform/tools/holo/fonts/build_carla_fonts.py

# 2) 生成 1920x1460 美术规范样本图（Saved/holo/fonts/carla_holo_typography_specimen.png）
$env:UE_ENGINE_ROOT = 'G:\Epic\EpicApps\UE_5.8_Carla'
& 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe' Source/TestPlatform/Platform/tools/holo/fonts/render_specimen.py

# 3) 导入 UE UFontFace、组装 3 个复合 UFont 并生成 2 个 FontMaterial
#    注意：UFontFace 导入需要 Slate 初始化，必须用 -ExecutePythonScript + -NullRHI（不能用 -run=pythonscript）
$env:HOLO_AUTO_QUIT = '1'
& 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor-Cmd.exe' `
    'G:\Epic\UEProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject' `
    -ExecutePythonScript='...\Source\TestPlatform\Platform\tools\holo\fonts\build_ue_fonts.py' `
    -NullRHI -nop4 -unattended -nosplash -stdout -FullStdOutLogOutput
```

---

## 6. 视觉样本验收

完整七级字阶、全字形表与新旧效果对比见样本图 `Saved/holo/fonts/carla_holo_typography_specimen.png`。待美术评审确认后，再由 `apply_layout.py` 与 `TestPlatformHoloHost.cpp` 统一切换至本套字体资产。
