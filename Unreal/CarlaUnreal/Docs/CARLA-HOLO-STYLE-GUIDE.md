# CARLA 全息智驾座舱 UI 视觉与交互规范（Antigravity 执行基线）

> **同步来源**：Gemini 风格库 `CARLA 全息智驾座舱`（`@carla_holo_cockpit`）与本地 UE5 源码真源（`TestPlatformHoloHost.cpp`、`TestPlatformHoloGeometry.h`、`gen_common.py`、`gen_textures.py`、`apply_layout.py`、`layout_v2.json`、`HOLO_UI_DESIGN_SPEC.md`、`TYPOGRAPHY_SPEC.md`）。  
> **基准分辨率**：`1920 × 1080` 固定设计空间（UMG 字号按 `pt = design_px × 0.75` 换算）。  
> **适用范围**：`WBP_CarlaHoloCockpit` 配置座舱、`WBP_CarlaRuntimeHud` 运行态 HUD 及所有全息 Slate/UMG 扩展组件。

---

## 1. 精确色彩与透明度体系

C++ 运行时 Slate 控件统一通过 `HoloHex(R, G, B, A)`（`FLinearColor::FromSRGBColor(FColor(R, G, B, 255))` 后赋线性 `A`）或 `Srgb(r, g, b)` 执行 sRGB → Linear 转换，严禁直接把 sRGB 浮点填给 `FLinearColor` 导致暗底泛白。

| 语义分类 | 用途说明 | sRGB HEX & Alpha | C++ / 源码参考 |
|---|---|---|---|
| **全屏磨砂基底** | `T_HoloBg` 深空黑曜石渐变底 | `#030914` → `#040D1A` → `#051222`（`α 0.706–0.761`） | 烘焙于 `T_HoloBg` + `SBackgroundBlur(Radius=10, Strength=10.0)` |
| **标准玻璃面板** | `holo_panel()` 三段垂直渐变 | `#071324` (`α 0.682`) → `#050E1C` (`α 0.729`) → `#040B16` (`α 0.769`)；右侧 `04/05/06` 用 `bg=0.35` 淡底 | `GLASS = #D6071322` (`#071322`, `α 0.839`)；顶栏胶囊/视口铭牌 `#050E1C` (`α 0.878–0.88`) |
| **次级卡片/控件底** | Chip、子卡片、滑块内核、暗琥珀按钮 | 空闲 Chip `#071424` (`α 0.90`)；子卡片 `#06111F` (`α 0.88`)；滑块内核 `#04101E` (`α 1.0`)；暗琥珀底 `#301E08` (`α 0.94`) | `HoloHex(7, 20, 36, 0.90f)` / `HoloHex(6, 17, 31, 0.88f)` / `HoloHex(4, 16, 30, 1.f)` / `HoloHex(48, 30, 8, 0.94f)` |
| **全息主青 (Cyan)** | 主描边、激活滑块、遥测高亮、主 CTA 光效 | `#22D3EE` (`RGB 34, 211, 238`) | `Text.AccentCyan` / `HoloHex(34, 211, 238, 1.f)` |
| **辅助青绿 (Teal)** | 面板发光外框、运行正常/启用态 | `#2DD4BF` (`RGB 45, 212, 191`) | `Text.AccentTeal` / `BORDER_GLOW = #612DD4BF` (`α 0.380`) |
| **琥珀警示 (Amber)** | 警示、待确认、刹车/转向/MT 状态 | `#F59E0B` (`RGB 245, 158, 11`)；亮态 `#FBBF24` (`RGB 251, 191, 36`) | `Text.Warning` / `HoloHex(251, 191, 36, 0.94f)` |
| **边框与顶部高光** | 面板边框、页签边、Chip 四态边 | 面板主边 `#2DD4BF` (`α 0.349–0.380`)；亮青边 `#22D3EE` (`α 0.722–0.90`)；顶部高光 `#B4F5FF` (`α 0.651`) → `#22D3EE` (`α 0.220`)；页签空闲 `#52A3C7` (`α 0.88`) → 激活 `#4FE8FC` (`α 1.0` + `3.6px α 0.28` 外发光)；Chip 边空闲 `#22D3EE α 0.24` → Hover `#38E0F8 α 0.68` → 激活 `#22D3EE α 0.92` → 激活 Hover `#7DF4FF α 1.0` | `BORDER_BRIGHT = #B822D3EE` (`α 0.722`) |
| **五级冷调文字** | 主聚焦 → 标题 → 正文 → 次级 → 注脚 | `#FFFFFF` → `#EEF8FF` (`Text.Title`) → `#CFE3F2` (`Text.Body`) → `#C2DCF0` / `#8FB2CC` (`Text.Secondary`) → `#6F8EA8` / `#56738C` (`Text.Muted`) | 所有运行时 UMG 文本严格保持 **`RenderOpacity = 1.0`**；统一文字阴影 `#020812`（`α 0.85`，偏移 `(0, 1.5)`） |

---

## 2. 三字体族、字效材质与 7 级字号

所有字体均为独立 UE 复合字体资产（`/Game/TestPlatform/UI/Holo/Fonts/`），不依赖系统字体：

| 字体族 / UE 资产 | 特征与用途 | 配套材质 |
|---|---|---|
| `UF_CarlaHoloDisplay` (`CarlaHoloDisplay.ttf` + `CarlaHoloCJK-Bold`) | 45° 切角、大写与数字带 2.5px 工业断口（小写无断口）；用于 Hero 标题、两位模块编号、主 CTA | 模块标题：`M_HoloFontMetallic`（`#FFFFFF → #B8F2FF → #3EB6D6`，`EmissiveBoost=1.15`）<br>模块编号：`M_HoloFontCyan`（`#E6FCFF → #22D3EE → #0B5E7A`，`EmissiveBoost=1.20`） |
| `UF_CarlaHoloSans` (`CarlaHoloCJK` Regular 440 / Medium 540 / Bold 700) | 基于 Noto Sans SC 暗玻抗光晕微调；用于页签、按钮、表单与中文正文 | 无（纯色 + `#020812` 阴影） |
| `UF_CarlaHoloMono` (`CarlaHoloMono.ttf` + `CarlaHoloCJK-Regular`) | 严格 `600 UPM` 等宽、45° 切角无断口、斜杠零 `0`；用于车速、TTC、THW、CTE、帧率、时间戳 | 无（`#22D3EE` 或 `#EEF8FF`） |

### 7 级字号阶梯（1920×1080 基准）

| 层级 | 用途 | 设计字号 (px) | UMG 字号 (pt) | 字体与颜色 |
|---|---|---:|---:|---|
| T1 | Hero 标题 | `28 px` | `21.0 pt` | `UF_CarlaHoloDisplay` Bold + `M_HoloFontMetallic` |
| T2 | 模块编号（`01`–`06`） | `24 px` | `18.0 pt` | `UF_CarlaHoloDisplay` Bold + `M_HoloFontCyan` |
| T3 | 模块中文标题 | `22 px` | `16.5 pt` | `UF_CarlaHoloDisplay` Bold + `M_HoloFontMetallic` |
| T4 | 页签 / 主 CTA | `18 px` | `13.5 pt` | `UF_CarlaHoloSans` Bold（主 CTA 用 Display Bold），`#FFFFFF` / `#C2DCF0` |
| T5 | 控件 / 表单正文 | `16 px` | `12.0 pt` | `UF_CarlaHoloSans` Medium，`#CFE3F2` |
| T6 | 遥测数值 | `15–16 px` | `11.25–12.0 pt` | `UF_CarlaHoloMono` Regular，`#22D3EE` / `#EEF8FF` |
| T7 | 次级微标 / 注释 | `12–14 px` | `9.0–10.5 pt` | `UF_CarlaHoloMono` / `Sans` Regular，`#8FB2CC` / `#6F8EA8` |

**中英数字混排间距**：中文与英文/数字之间、数字与单位之间保留 1 个半角空格（如 `50.0 km/h`、`2.0 m`）；角度符号 `°` 与百分号 `%` 紧贴数字（如 `-145°`、`10%`）。

---

## 3. 几何、透明度场与可复用 UE 资产

- **绘制方案**：采用「Python 4× 超采样离线烘焙 RGBA 贴图 + C++ Slate `SLeafWidget::OnPaint` 自绘动态边框/热区」混合架构，**不使用 9-Slice，也不使用面板 UI Material**。动态小控件使用 `FSlateRoundedBoxBrush`（`2.0–2.5px` 微圆角）与 `FSlateDrawElement::MakeLines(..., bAntialias=true)`。
- **全景弧形翼展顶栏（`1920 × 86`）**：
  - 中央贴顶倒梯形铭牌：以 `x = 960` 对称，顶宽 `644px`、底宽 `548px`（侧边斜切 `inset = 48`、底角 `r = 12px` 圆角），底边中央叠加余弦平滑衰减的青白亮芒。
  - 左右对称浅凹抛物线翼展檐带：`y_mid(d) = 48.0 - 0.090·(d-286) + 0.000018·(d-286)²` 向屏幕左上/右上平缓上扬，槽内布双导轨与 **4 段分段青色发光灯条**（内段 `316..366`、主亮灯条 `384..534`、外段 `552..602`、远端细线 `624..668`）。
  - 两侧控件对称倾斜：左翼页签旋转 `+5.0°`（`HoloGeo::HeaderTabAngle`），右翼按钮旋转 `-5.0°`（`HoloGeo::HeaderButtonAngle`），中心轴 `RenderTransformPivot = (0.5, 0.5)`。
- **`01–06` 切角断笔编号 + `72°` 白芯斜杠 + 冰白金属中文标题**：
  - 两位模块编号为 `18 × 24` 切角矢量网格（竖画 `3.8`、横画 `3.4`、外拐角 45° 斜切 `4.5`、统一 `2.5px` 工业断笔），纵向三段金属渐变 `#E6FCFF → #22D3EE → #0B5E7A` + `1.0px` 外轮廓 `#22D3EE α 0.75` + 顶/左白光 + `5px` 外发光。
  - 数字与标题间留 `12px`，中点放 **`72°` 右倾单斜杠**（`1.6 × 18`，`#22D3EE` 发光 + **`2px` 顶部白芯亮点**）。
  - 中文标题横向拉伸 `1.04×`、字距 `+1.0px`，采用四段折光渐变（`0% #FFFFFF → 44% #D8F7FF → 52% #96E5FA → 100% #45B2CE`）+ `0.8px` 青色外轮廓 + 左上内高光；标题下方 `+3px` 配 `1.5px` 高、**右端 45° 斜切**的水平渐隐光带（`#22D3EE α 0.55 → #2DD4BF α 0.18 → 0`）。
- **中心视口与轻透面板透明度场**：
  - 中心视口左右为垂直直线、上下边向中心**内凹抛物线弧边** + 四角贴弧 L 形卡扣（`#67E8F9` 宽 `2.6px` 叠 `1.0px` 白芯高光）+ 左右中段 `2×70px` 校准条。
  - 中央视口（`x = 420..1450`）保持 `1.0` 清透，外侧底板向边缘平滑衰减（玻璃 `0.68` / 装饰边 `0.50`，纵向顶 `0.90` / 底 `0.78`）；右侧模块底板统一采用 `holo_panel(bg=0.35)` 轻透玻璃，不铺厚重实心暗盒；**所有运行时文字固定 `RenderOpacity = 1.0`**。
- **可直接复用的 `/Game/TestPlatform/UI/Holo/` 资产**：
  - 蓝图：`WBP_CarlaHoloCockpit`、`WBP_CarlaRuntimeHud`
  - 区域贴图（`Tex/`）：`T_HoloBg`、`T_HoloHeader`、`T_HoloLeft`、`T_HoloViewport`、`T_HoloPedestal`、`T_HoloWeather`、`T_HoloRight04`、`T_HoloRight05`、`T_HoloRight06`
  - 独立切角底板（`Cards/`）：`T_HoloInspectBar`（`980×38`，8px 45° 切角）、`T_HoloVehicleCustom`（`1012×384`，10px 45° 切角）、`T_MapCardIdle` / `T_MapCardActive`（`652×416`，2× 八边形斜切）
  - 本地参考样张：`Saved/holo/glass_v11_1600.png`、`Saved/holo/fonts/carla_holo_typography_specimen.png`

---

## 4. 交互态与切场规范

1. **通用热区按钮（`HoloHotspotStyle`）**：
   - `Normal` / `Disabled`：`ESlateBrushDrawType::NoDrawType`（完全透明，露出烘焙贴图）。
   - `Hovered`：叠加 `#22D3EE`（`α 0.12`）。
   - `Pressed`：叠加 `#22D3EE`（`α 0.24`）。
2. **顶栏页签（`SHoloTabArt`）**：
   - 每帧以 `AnimateHolo(DeltaSeconds)`、速率系数 `14.f` 平滑插值 `WashAlpha`（Idle `0.0` → Active `0.14` → Hover `0.16` → Active+Hover `0.22`）、`EdgeBlend`（`#52A3C7 α 0.88` → `#4FE8FC α 1.0` + `3.6px α 0.28` 外发光）与 `UnderlineAlpha`（仅 Active 为 `1.0`）。
3. **配置态 → 运行态切场（点击「进入 CARLA 世界 →」）**：
   - **纯 `Visibility` 瞬切，禁止加 Widget Animation 淡出**。
   - 配置座舱 `SBox` 切 `EVisibility::Collapsed`，外层 `Shell` 切 `EVisibility::SelfHitTestInvisible` 放行 3D 视口输入，Layer 1 `WBP_CarlaRuntimeHud` 由 `Collapsed` 切为 `EVisibility::SelfHitTestInvisible` 接管界面。

---

## 5. 新版 Runtime HUD（`WBP_CarlaRuntimeHud`）布局冻结规格

后续重构运行态 HUD 时，严格按以下已定稿结构落地（并保持现有 140 项 UMG 文本索引契约不被破坏）：

- **单行顶栏**：精简展示运行状态胶囊 + 路线/渲染器/相机/返回配置/停止测试；**不在顶栏放置左右侧边栏开关按钮**。
- **左侧可收折抽屉**：双页签结构（`AI 智驾助手` + `实时事件`），通过**内侧边缘收折把手**展开/收起。
- **右侧可收折抽屉**：顶部核心驾驶仪表（车速、油门、刹车、运行时长）+ OnSite / DRIVE Sim 遥测指标（TTC、THW、CTE、加速度、Jerk、转向角、Tick/Hz/FPS/延迟）+ 6 预设天气快速切换，同样采用**内侧边缘收折把手**。
- **底部居中单排视角微卡条**：单排平铺全部 7 个视角缩略图微卡（`3RD`、`1ST`、`BEV`、`AD-120°`、`MULTI 3CH PIP`、`LiDAR`、`SEG`），单击直切，**禁止二次弹窗**。
  - **UE 落地规格**：单卡 `108 × 60 px`（整条约 `810 × 74 px`），背景图采用 `/Game/TestPlatform/UI/Holo/ViewThumbs/` 下的 7 张 `216 × 120`（2×）静态烘焙 PNG（零 `SceneCapture2D` 帧率损耗），由 `gen_textures.py` 批量套用与 `T_MapCard` 同款的 **45° 切角裁切 + 底部 45% 全息扫描渐隐遮罩**；常态 `ColorAndOpacity` 压暗至 `(0.72, 0.80, 0.88)` + 暗青细边（`#22D3EE α 0.28`），选中态恢复 `1.0` 全亮 + `#67E8F9` 青白 Bloom 描边 + 右下亮青指示光条。
- **中央 3D 视口零框线**：运行态不叠加配置页的 `T_HoloViewport` 中央弧形框（也不做随侧栏伸缩的动态边框），让全屏 3D 驾驶画面彻底通透，避免弧边贴图拉伸变形或无谓的 `OnPaint` 重绘成本。
- **运行结束弹窗**：保持极简「测试已结束」弹窗。

---

## 6. 交付自检清单（Do / Don't）

- [ ] **Do**：所有 C++ 颜色均经 `HoloHex()` / `Srgb()` 转换，暗玻底色通透不发灰。
- [ ] **Do**：所有实时刷新的数值均绑定 `UF_CarlaHoloMono`，零位带斜杠、刷新无横向抖动。
- [ ] **Do**：运行态 HUD 保持中央视口清透无框线、`SelfHitTestInvisible` 放行 3D 镜头鼠标交互。
- [ ] **Don't**：不使用大圆角卡片、暖色背景、实体纯黑不透明块或赛博朋克紫粉霓虹。
- [ ] **Don't**：不在高频数值上使用带断口的 `UF_CarlaHoloDisplay` 或非等宽字体。
- [ ] **Don't**：不在顶栏塞入侧边栏按钮，不为 7 视角切换增加二次弹窗，不在运行态绘制随侧栏拉伸的中央视口框，不在切场时添加冗长淡出动画。
