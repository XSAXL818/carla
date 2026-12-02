Verdict: PASS

# 验收报告：配置界面（俯瞰预览）路线线宽对齐运行中观感

- 时间：2026-12-03 03:35 (+08:00)
- 验收对象：`Source/TestPlatform/Platform/backend/app/session_runner.py` 中 `ROUTE_OVERVIEW_LINE_PIXELS`（12.0 → 4.0）
- 用户原话：「你把配置界面展示的路线宽度改成运行中一样的就行」
- 地图：Town10HD（唯一在范围内）；路线预设 `loop`（城市环线 0.40 km）
- 验收方式：读后端源码 + 在真实编辑器里起一个 `preview_map` 会话，用 CARLA 传感器相机按后端自己报告的两个机位（`cameras.preview` / `cameras.follow`）抓真实渲染帧，再做像素量测；同时对用户真正看到的 Slate 面板截图量测。未采信任何实现方报告。

结论先说：**「完全一样」在几何上不可能**（见 §5），本次改动把俯瞰线宽从「比车道还宽一截的巨带」收到「约半个车道」，并同时满足项目自己文档里的俯瞰线宽上限（≤2 m，实到 1.69 m）、画面连续不糊、相邻两条环路不再粘连。是否「看起来够了」属于主观判断，交由人类决定（见 §8 的单一问题）。

---

## 1. 代码侧取值与换算（读代码得到）

`Source/TestPlatform/Platform/backend/app/session_runner.py`

- 106 行 `ROUTE_LINE_PIXELS = 26.0`（追车/跟随视角目标）
- 112 行 `ROUTE_OVERVIEW_LINE_PIXELS = 4.0`（俯瞰目标；本次由 12.0 改为 4.0）
- 113 行 `ROUTE_FOCAL_PX = 1604.6`
- 212 行 `_route_thickness_for(distance_m, *, follow, lane_width_m=None, config=None)`：
  - `mode=pixels`：`thickness = pixels * distance_m / ROUTE_FOCAL_PX`，并夹在 `[0.05 m, 60 m]`
  - `mode=lane_ratio`：`lane_width * lane_ratio`
- 170 行 `_ROUTE_WIDTH = {"mode":"pixels","follow_px":26.0,"overview_px":4.0,"lane_ratio":0.10}`（进程级运行期配置，`GET/POST /route/width` 可改）
- 181 行 `ROUTE_FOLLOW_DISTANCE_M = 21.6`；126/127 行 `ROUTE_DEFAULT_OVERVIEW_HEIGHT_M = 676.0`、`ROUTE_DEFAULT_FOLLOW_HEIGHT_M = 20.0`
- 2315~2330 行：俯瞰机位由路线包围盒推出，`height_m = max(60, span*2.2)`，Town10HD 的 loop 实到 676.18 m（`cameras.preview.z=67618.42 cm`，pitch −89.5°）
- 3315~3325 行：逐段 `world.debug.draw_line(p_i, p_i+1, thickness, ROUTE_COLOR_RGB=(0,235,255), 3.0 s, True)`；切视角/POST 线宽时先 `clear_debug_shape()` 再重绘

换算（后端自己算出的值，`GET /route/width` 的 `derived` 块，我实测核对过）：

| 视角 | 像素目标 | 机位距离 | 世界宽度 | 屏幕像素 | 占 3.5 m 车道 |
|---|---|---|---|---|---|
| 追车 follow | 26.0 px | 21.6 m | 0.35 m | 26.0 px | 10.0 % |
| 俯瞰 overview（改后） | 4.0 px | 676.18 m | 1.69 m | 4.0 px | 48.1 % |
| 俯瞰 overview（改前） | 12.0 px | 676.18 m | 5.06 m | 12.0 px | 144.4 % |

**代码注释有 2× 的算错**（不影响渲染结果，但会误导后续调参）：107~111 行称「at 676 m a lane is ~4 px」「4.0 px is ~1.7 m … lands at ~2 px on screen」。按 `ROUTE_FOCAL_PX=1604.6`，676 m 处一条 3.5 m 车道应是 8.31 px；4 px 目标就是 4 px 屏宽，实测 4.48 px（见 §3），不是 2 px。

## 2. 量测环境与口径

- 编辑器：`UnrealEditor.exe CarlaUnreal.uproject -game -windowed -ResX=1600 -ResY=900 -nosound -nologtimes -ABSLOG=C:\Temp\accept-overview\editor.log -TestPlatformBackend=http://127.0.0.1:8765`（窗口 1600×900，位于 DISPLAY1）
- 后端：`chat_carla` 解释器 `run.py`，127.0.0.1:8765
- 会话：`POST /sessions/preview_map` body `{map:"Town10HD", ego:..., route:{source:"preset",preset_id:"loop"}, weather:{preset:"ClearNoon"}, algorithm:"carla.behavior", run:{sync_mode:true,fixed_delta_seconds:0.05}}`，会话 id `20261203-031533-10cdd5`，plan 263 点 / 541.8 m
- 真实渲染帧：自写脚本按后端报告的机位与 `fov = 2*atan(1600/2/1604.6) = 53.00°` 生成 `sensor.camera.rgb`（1600×900），保证「1 屏幕像素 = 1 图像像素」，与 `ROUTE_FOCAL_PX` 的假设一致。`world.debug.draw_line` 画的线会被传感器相机拍到，因此量的是真实渲染像素。
- 统一口径：**线宽 ÷ 同图内的车道宽**（该比值与相机缩放无关，是唯一能跨两个相差 30 倍距离的视角做比较的量）。车道物理宽取地图自己的航点数据 3.5 m（`route.lane_width_m = 3.5`）。
- 图像量测：青色掩码 `(g>140)&(b>140)&(r<110)&|g-b|<90&(g-r)>60`，取行/列 run 的中位数与 90 分位。

## 3. 实测数字

### 3.1 俯瞰（配置界面）

面板截图（用户真正看到的 Slate 界面，1618×941，含窗框）：

- 改前 12 px：`C:\Temp\accept-overview\14-panel-12px.png`
- 改后 4 px（交付值）：`C:\Temp\accept-overview\14-panel-4px.png`

1:1 像素量测（面板 3D 区域 x 955..1365 / y 430..615）：

| 设置 | 青色像素 | 行程数 | run 中位数 | p90 | 备注 |
|---|---|---|---|---|---|
| 12.0 px（改前） | 8961 | 315 | **16 px** | 46 | 整条带糊成一片，相邻两股粘连 |
| 4.0 px（交付值） | 3698 | 362 | **5 px** | 13 | 连续、可辨、两股分开 |
| 2.0 px（候选） | 2127 | 368 | **4 px** | 7 | 仍连续（见 3× 放大图） |
| 1.5 px（候选） | 1707 | 369 | **3 px** | 6 | 开始呈点状/断续 |

- 面板实测车道宽：由「线世界宽 1.685 m ÷ 实测线宽 4.5~5 px」得面板比例 ≈ 2.97 px/m，则 3.5 m 车道 ≈ **10.4 px**；同一张图上环形道路实测约 21 px 宽（双向 2 车道），与 10~11 px/车道一致。
- 所以俯瞰：线 4.5~5 px / 车道 10.4 px = **≈ 48 %**（与后端 `overview_lane_pct = 48.1` 吻合）。
- 传感器机位（后端自己的 preview 机位，676.18 m）复核：`C:\Temp\accept-overview\20-sensor-overview-4px.png`，青色面积 5763 px ÷ 路线长度 1285.8 px = **4.48 px**；横断面实测 4~5 px（如 col x=700 → y564-567）。理论 4.0 px，说明焦距换算与机位假设都对得上。

### 3.2 运行中（追车视角）

`C:\Temp\accept-overview\30-sensor-follow-26px.png`（按后端 `cameras.follow` 机位、pitch −62°、距离 21.6 m 抓的真实帧）

- 单股青带宽度：行程数 n=1558，**中位数 29 px**，p90 30 px（如 y=650 → x490-519 / x788-813）→ 理论 26 px，实测 29 px（含抗锯齿/色调映射边缘），一致。
- 图中能看到**两条相距约 276 px 的平行青带**：这是 `loop` 路线在同一路段的两条腿（去/回各走一条车道），俯瞰图里同样能看到双股（`16-crop4px-vs-2px-3x.png` 右上角），不是重影、不是重复绘制（`session_runner.py` 只有 3315 行一处绘制循环，注释 3267-3273 行也说明只画一条）。因此按**单股**宽度计量是对的。
- 车道宽：两条相邻腿的间距实测 **276 px**（= 3.5 m 车道的投影），与理论 3.5×1604.6/21.6 = 260 px 同量级（差在机位/透视取点）。
- 所以运行中：线 29 px / 车道 276 px = **≈ 10.5 %**（后端 `follow_lane_pct = 10.0`）。

### 3.3 两个视角同口径对照

| | 线宽（屏显） | 车道宽（屏显） | 线/车道 |
|---|---|---|---|
| 配置界面 改前 12 px | 16 px（面板行向） | 10.4 px | **144 %**（比车道还宽） |
| 配置界面 改后 4 px | 4.5~5 px | 10.4 px | **≈ 48 %** |
| 运行中 26 px | 29 px | 276 px | **≈ 10.5 %** |

者差 4.6 倍（48 % vs 10.5 %）。**所以：观感并没有做到「一样」**，只是把「比车道还宽的带」收成了「约半个车道的线」。这两个数字是本报告的核心证据，请人类决策时以此为准。

## 4. 4 px 是否引入了新问题（对照扫描）

候选值对照图：`C:\Temp\accept-overview\15-compare-clean.png`（12 / 4 / 2 / 1.5 px 四联，同一机位同一时刻）；1:1 三倍放大对照：`C:\Temp\accept-overview\16-crop4px-vs-2px-3x.png`

- 12 px：糊成整片，环形道路口被完全盖住，两条并行腿粘连 → 用户抱怨的原始症状。
- **4 px（交付值）：连续、边缘干净；两条并行腿分得开；急弯（环形道路口）不糊；斜向短段有极少数点状（该现象在 2 px 同样存在，属绘制分段/亚像素问题，不是本次变细引入的）。**
- 2 px：仍连续（1:1 放大后无断裂），比 4 px 更接近「薄线」；1.5 px：明显点状/断续（典型「断线」症状）。
- 结论：可读性下限在 **2 px 附近**；4 px 有约 2 倍安全余量，没有踩到「太细看不见 / 断线 / 急弯分不开」这三个坑。

## 5. 「一样」是否数学上可能（我的折中定义）

- 追车线在世界里是 **0.35 m** 宽。若俯瞰也取 0.35 m，676 m 机位下是 **0.35 × 1604.6 / 676.18 = 0.83 px** —— 亚像素，必然断续/闪烁，等于消失。
- 若按「屏幕像素相同」取 26 px，俯瞰线就是 **11 m** 宽（约 3 条车道），比改前的 5.06 m 更糟。
- 因此「配置界面与运行中完全一致」**不可实现**；任何实现都只能取折中。
- 我认定的合理折中（判据）：**在面板默认缩放下仍是连续可读的最细值，再加一档安全余量**，即 2~3 px（0.84~1.26 m 世界宽，24 %~36 % 车道）；同时应满足项目自身文档 `Unreal/CarlaUnreal/Docs/NIGHT-SHIFT-PLAN.md:35,38`（A3：俯瞰像素自适应「远时保底可见、近时不糊屏」，验收「进 CARLA 世界首帧线宽 ≤ 2 m」）的上限。
- **交付值 4.0 px（1.69 m，48 %）落在该折中的上半区**：满足 ≤2 m 的书面上限（改前 5.06 m 是超标 2.5 倍、且违反「不糊屏」）、连续可读、未引入回归；但比可读性下限（2 px / 24 %）厚一倍，离运行中的 10.5 % 仍差 4.6 倍。
- 也就是说：**这次改动把问题从「明显错的带」修到了「可辩护但偏厚」**。要不要再往 2 px 走，是偏好问题，不是对错问题。

## 6. 守卫测试是否有效（验收重点之一）

相关文件：`backend/tests/test_route_thickness.py`、`backend/tests/test_route_width_api.py`（均随本次改动一起被修改，git status 显示 3 个文件已暂存）

- `test_route_thickness.py:153-154`：只断言 `ROUTE_OVERVIEW_LINE_PIXELS > 0` 且 `< ROUTE_LINE_PIXELS`。→ 取 0.5 px（看不见）或 20 px（巨带）都能过，**不约束行为**。
- `test_camera_none_overview_is_screen_scaled_not_8_5`：假定机位下落 (1.0 m, 3.5 m) 带内即可（原为 4~20 m），仍是一个宽区间。
- `test_route_width_api.py:283/285`：`assertAlmostEqual(derived.overview_px_on_screen, 4.0)`、`assertAlmostEqual(derived.overview_lane_pct, 48.1)`。→ 这是**把「半个车道」当成期望值写死**：它守的是常量与派生数字，不是用户目标（可读性 / 相对宽度上限）。
- 客观效果：任何改动这个常量的人都会被这两条测试拦下（比「完全没有守卫」强），但被测的「正确性」是新常量本身。若有人把常量与测试一起改成 12.0/144 %，测试照样全绿。
- 判断：**守卫测试偏「钉常量」，缺一条真正守行为的下界/上界**。建议（不阻断本次）补：`overview` 屏显宽 ≥ 1.5 px（否则断线）且 `overview_lane_pct ≤ 0.35`，并把 48.1 这类数字改成区间断言。
- 另注：仓库 `AGENTS.md` 要求用户可见改动写 `CHANGELOG.md`；本次 git 只有 3 个 backend 文件变化，**未见 CHANGELOG 条目**（次要问题）。

## 7. 单元测试

```
cd Source\TestPlatform\Platform\backend
C:\SoftWare\MiniConda\envs\chat_carla\python.exe -m unittest discover -s tests -q
→ Ran 156 tests in 13.931s
   OK
```

全绿。另核对：把运行期配置用 `POST /route/width` 扫过 12 → 6 → 4 → 2 → 1.5 → 4（最后已恢复成交付值 4.0），`GET /route/width` 返回 `overview_px=4, follow_px=26, derived.overview_m=1.69, overview_lane_pct=48.1`，与源码常量一致。源码未被修改（`git status` 仍是实现方那 3 个文件）。

## 8. 证据文件清单（`C:\Temp\accept-overview\`）

- `14-panel-12px.png` — 改前，面板上 12 px 的「巨带」（用户抱怨的样子）
- `14-panel-4px.png` — 改后，面板上 4 px（交付值）
- `14-panel-2px.png`、`14-panel-1p5px.png` — 候选对照
- `15-compare-clean.png` — 12 / 4 / 2 / 1.5 px 同机位四联对照
- `16-crop4px-vs-2px-3x.png` — 4 px 与 2 px 的 1:1 三倍放大（看连续性）
- `20-sensor-overview-4px.png` — 后端 preview 机位（676.18 m）真实渲染帧，实测 4.48 px
- `30-sensor-follow-26px.png` — 后端 follow 机位（21.6 m）真实渲染帧，实测单股 29 px、车道间距 276 px
- `11b-panel-route-crop4x.png` — 面板路线区 4× 放大
- `40-calibration-topdown.png` — 厚度→像素标定（0.05/0.175/0.35/0.70 m），确认 `draw_line` 按世界宽度实渲染

## 9. 未验证 / 限制

- **「观感是否够细」未验证**：这是主观判断，本报告只给数字（48 % vs 10.5 %），不替人类下结论。
- **面板默认缩放**：`PreviewCameraRig` 支持滚轮缩放（0.12×~3.0×）。线/车道比值与缩放无关（世界宽度固定），但**绝对屏显像素会随用户缩放变化**；我用的是本次会话的默认缩放（实测折合 ≈540 m 高度）。用户若把预览拉近，线会更粗（同一比例）。
- **面板中「地图缩略图」上的路线**是另一条代码路径（`backend/app/thumbs.py`，PIL 超采样绘制，独立线宽），不受 `ROUTE_OVERVIEW_LINE_PIXELS` 影响；用户说「配置界面展示的路线」若指左侧卡片缩略图而非中央 3D 预览，则本次改动不覆盖它（**未验证用户指的是哪一个**）。
- 未测其他地图（超出范围：仅 Town10HD）。
- 多分辨率/DPI 缩放未测（本次固定 1600×900）。
- 编辑器是单例：起会话期间，机器上另有一个**先于我存在**的 `UnrealEditor.exe`（PID 26320，无 `-game`，窗口不可见，占 6256 Unreal MCP，03:11:52 启动，非我启动、来源未确认）；它与我的 `-game` 客户端并存时未出现拒绝或互踢，任务完成后它已自行退出（收尾时已无 UnrealEditor 进程）。

## 10. 清理状态

- 会话 `20261203-031533-10cdd5` 已 `POST /destroy`（`stop_reason=destroyed`）
- 我启动的 `UnrealEditor.exe`（PID 31168）与后端 `python run.py`（PID 8616）已结束
- 2000 / 2001 / 2002 / 8765 / 6256 / 8000 均无监听，端口已释放
- 源码/资产未做任何修改；仅在 `C:\Temp\accept-overview\` 下新增脚本、截图、日志
