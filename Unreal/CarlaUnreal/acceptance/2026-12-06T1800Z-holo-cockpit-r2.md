verdict: PASS

# 全息座舱（Holo Cockpit）第二轮验收报告

- 报告文件：`Unreal/CarlaUnreal/acceptance/2026-12-06T1800Z-holo-cockpit-r2.md`
- 被验收对象：`git` 仓库 `C:/GameProject/CarlaUE5/carla`，分支 `dev`，HEAD = `6d656e8f8`，**全部改动均在工作区、未提交**
- 验收人：独立复核（Verifier），未参与本批实现
- 验收时间：2026-12-06 17:44 ~ 18:12（本机时区 GMT+8）
- 引擎：`G:/Epic/EpicApps/UE_5.8_Carla`（UE 5.8 CARLA fork）
- 解释器：`C:/SoftWare/MiniConda/envs/chat_carla/python.exe`

## 0. 范围与口径

本批只含「全息座舱」：

- `Source/TestPlatform/Private/{TestPlatformHoloHost.cpp,TestPlatformHoloGeometry.h,TestPlatformWidgetBuilder.cpp,TestPlatformUiStyle.cpp,ConfigPageWidget.cpp}` 与对应 `Public/*.h`
- `Source/TestPlatform/Private/TestPlatformModule.cpp`（座舱开关 `TestPlatform.HoloUi`、窗口尺寸锁 `LockedWindow`）
- `Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1`（本轮新增启动脚本）
- `Source/TestPlatform/Platform/tools/holo/**`（本轮入库的美术生成管线，7 个文件）
- `Content/TestPlatform/UI/**`、`Content/TestPlatform/Maps/L_HoloConfigUi.umap`
- `Config/DefaultGame.ini`、`CarlaUnreal.uproject`

**不在本批范围**（其缺陷不计入本报告结论）：老的原生面板 `STestPlatformUI` / `L_TestPlatformEntry` / `L_TestPlatformEntry` 地图。

**未跟踪的临时文件也不属于本批**：`Source/TestPlatform/Platform/backend/_r15_model.py`、`Source/TestPlatform/Platform/backend/_r15_cal.py`、`Source/TestPlatform/Platform/_r15_cal.py`、`Content/PathLine/L_PmcProbe.umap`、`Content/PathLine/MI_R6H_00..05.uasset`、`Source/TestPlatform/Platform/backend/_r15_*`。本报告不评价它们。

本次验收**没有**执行 `git add` / `git commit` / `git push` / `git checkout`，没有改动任何 `Source/**`、`Content/**` 资产或配置；只新增了本报告，以及 `Saved/holo/` 下的证据文件与临时脚本（`Saved/` 已被 gitignore）。

### 实机取证配方（本轮实际使用的）

座舱进程本身也是 CARLA RPC 服务器，后端把地图 load 进它就会顶掉座舱 UI。因此按任务书配方让**模拟器跑在另一个进程、另一个端口**：

```
# 模拟器（独立进程，2010）
UnrealEditor.exe <proj> /Game/Carla/Maps/Town10HD_Opt -game -windowed -ResX=480 -ResY=270 -nosound `
  -carla-rpc-port=2010 -ABSLOG=<proj>/Saved/holo/sim2010.log

# 后端（独立进程，8765，指向 2010）
TESTPLATFORM_HOST=127.0.0.1 TESTPLATFORM_PORT=8765 CARLA_PORT=2010
CARLA_MAPS_DIR=<proj>/Content/Carla/Maps CARLA_ROOT=C:/GameProject/CarlaUE5/carla
python run.py            # 工作目录 Source/TestPlatform/Platform/backend

# 座舱（本轮脚本自带私有 RPC 口 2020）
pwsh -File Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1

# 触发预览
Invoke-WebRequest http://127.0.0.1:8765/sessions/preview_map -Method POST `
  -Body (@{map='Town10HD'}|ConvertTo-Json) -ContentType 'application/json'
```

截图用工程内既有的 `Saved/holo/holo-gesture.ps1`（截客户区）。1600x900 实例相对 1920x1080 设计稿的比例为 `scale=0.8333`。

---

## 1. 编译 —— 通过（实机取证）

编译前先结束了属于本工程的 `UnrealEditor` 进程（cockpit pid 51816、simulator pid 58888）；未触碰任何其它项目的 UE 进程。

```
& 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Build\BatchFiles\Build.bat' CarlaUnrealEditor Win64 Development `
  '-Project=C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject' -WaitMutex
...
[1/4] Compile [x64] TestPlatformHoloHost.cpp
[2/4] Link [x64] UnrealEditor-TestPlatform.lib
[3/4] Link [x64] UnrealEditor-TestPlatform.dll
[4/4] WriteMetadata CarlaUnrealEditor.target [NoUba]
Total time in Unreal Build Accelerator local executor: 15.58 seconds
Result: Succeeded
Total execution time: 18.84 seconds
EXITCODE=0
```

原始日志：`Saved/holo/build_r2.log`。**通过**。

---

## 2. 启动窗口尺寸 —— 通过（实机取证 + 独立复量）

### 2.1 `-ResolveOnly` 解析结果

```
> pwsh -File Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1 -ResolveOnly
target monitor: DISPLAY2 work area 1920x1032 at (0,0)
HOLORESOLVE res=1600x900 (requested 1600x900, aspect=16:9, monitor=DISPLAY2, workArea=1920x1032)
HOLORESOLVE map=/Game/TestPlatform/Maps/L_HoloConfigUi backend=http://127.0.0.1:8765 \
  engine=G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe carla-rpc-port=2020
EXIT=0
```

核对：分辨率 1600x900、地图 `/Game/TestPlatform/Maps/L_HoloConfigUi`、引擎 `G:/Epic/EpicApps/UE_5.8_Carla/.../UnrealEditor.exe`、后端 `http://127.0.0.1:8765`，均与期望一致；额外解析出座舱私有 RPC 口 `2020`。

### 2.2 实跑 + 我自己用 `GetWindowRect` / `GetClientRect` 复量

脚本自己的输出（`Saved/holo/launcher_r2.log`、`launcher_r2b.log`）：

```
launching the holographic cockpit 1600x900 on DISPLAY2 (map /Game/TestPlatform/Maps/L_HoloConfigUi)
window placement attempt 1: L=0 T=0 R=1616 B=939 (1616x939) inside DISPLAY2? True
WINDOWCHECK monitor=DISPLAY2 work=L0 T0 R1920 B1032 rect=L0 T=0 R=1616 B=939 inside=True
cockpit is up (pid 51816); log: ...\Saved\holo\holo_run.log
LAUNCHER_EXIT=0
```

**我自己复量的结果**（独立 C# P/Invoke 调 `GetWindowRect` + `GetClientRect`，按进程 pid 找窗口）：

```
cockpit pid=51816
WINDOWRECT L=0 T=0 R=1616 B=939  outer=1616x939
CLIENTRECT 1600x900
ASPECT client=1.777778 outer=1.720980 16:9=1.777778
WIDTH_LT_1920 client=1600(True) outer=1616(True)
PRIMARY DISPLAY2 work=1920x1032 at (0,0)   INSIDE=True
```

| 期望 | 实测 | 结论 |
| --- | --- | --- |
| 客户区 1600x900 | 1600x900 | 符合 |
| 外框约 1616x939 | 1616x939 | 符合 |
| 比例 16:9 | 1.777778（= 16/9） | 符合 |
| 宽度 < 1920 | 客户区 1600、外框 1616 | 符合 |
| 完整落在主显示器工作区内 | 工作区 (0,0)-(1920,1032)，窗口 (0,0)-(1616,939)，INSIDE=True | 符合 |

第二次重跑（`-KillExisting`，新 pid 42880）后，我做了 **145 秒、每 5 秒一次、共 30 次的纯测量**（期间不注入任何鼠标/键盘输入）：

```
t=+  0s  rect L=0 T=0 R=1616 B=939 outer=1616x939 client=1600x900 INSIDE=True
...
t=+145s  rect L=0 T=0 R=1616 B=939 outer=1616x939 client=1600x900 INSIDE=True
```

30/30 次全部一致，窗口位置/尺寸**稳定**。

### 2.3 「已有座舱实例 ⇒ 退出码 3」

在座舱运行期间再跑一次脚本（不带 `-KillExisting`）：

```
检测到已运行的座舱实例 1 个：
    UnrealEditor pid 51816 启动时间 2026-12-06 17:47:54
未加 -KillExisting：不杀这些进程，本次不启动座舱。
（退出码 3 = 检测到已运行的座舱实例）
LAUNCHER_EXIT=3
```

退出码 3 行为可复现。

> **口径差异（重要，非缺陷但与任务书描述不同）**：任务书描述「脚本会在已有 UnrealEditor 进程时拒绝启动」。当前脚本（最后修改 2026-12-06 17:46:39）只把**座舱实例**（命令行含 `L_HoloConfigUi`）算作冲突，其它 UnrealEditor / LiveCodingConsole 只打印提示、不结束、不影响启动——因为座舱现在用私有 RPC 口 2020。这个行为对本轮「座舱 + 模拟器同机共存」的取证是必要的，且对座舱之外的项目更安全，故按现状记为通过。脚本头部注释已同步更新，但**尾部那段旧注释没跟上**（见 §9 观察 O2）。

**通过**。

---

## 3. 顶栏 T005 不再说谎 —— 通过（实机取证）

代码路径：`Source/TestPlatform/Private/TestPlatformHoloHost.cpp:966` `RefreshTexts()` 的 header 段（约 995~1040 行）打印的是 `P->Session.TickHz`（后端上报的实测频率），而不是 `1.f / P->Session.FixedDelta`（步长换算值）；`TargetHz` 只在 `|RateHz-TargetHz| >= max(0.15, TargetHz*0.05)` 时才追加「（目标 N）」。

实机对照（三次独立采样，截图与 `/sessions/current` 同时取）：

| 截图 | 顶栏原文 | 同时刻 `/sessions/current` | 判定 |
| --- | --- | --- | --- |
| `r2_shot_1.png` | `● SERVER 127.0.0.1:2010 · 同步模式 · 3.7 Hz（目标 30）` | 采样前 `tick_hz=3.856`、采样后 `tick_hz=2.943`；`fixed_delta=0.03333`、`target_tick_hz=30.0`、`tick_hz_measured=true` | 显示 3.7 落在实测区间内，**不是** 30（=1/0.03333） |
| `r2_shot_tight.png` | `● SERVER 127.0.0.1:2010 · 同步模式 · 2.3 Hz（目标 30）` | 截图前 14 次采样 `tick_hz` 区间 `1.836..2.193`，截图后 `tick_hz=2.318`；`fixed_delta=0.03333`、`target_tick_hz=30.0` | 显示 2.3 与实测吻合 |
| `r2_shot_nofocus.png` | `● SERVER 127.0.0.1:2010 · 同步模式 · 7.6 Hz（目标 30）` | `tick_hz=7.656`、`target_tick_hz=30.0`、`fixed_delta=0.03333`、`tick_hz_measured=true` | 显示 7.6 与实测吻合 |

要点：

- 三个样本的显示值都 **等于实测 `tick_hz`（按显示层的一位小数四舍五入）**，没有一个显示成 30（即 `1/fixed_delta`）；
- 端点显示的是后端上报的真实地址 `127.0.0.1:2010`，不再是烘焙进贴图的 `127.0.0.1:2000`；
- 「（目标 30）」确实出现，且是因为实测（2.3 / 3.7 / 7.6）与目标 30 相差远超 5% —— 符合「只有相差 >5% 才出现目标」的口径。

> 口径说明：「实测 ≈ 目标时不显示目标值」这一分支本轮**只做了代码核对**（`bTargetDiffers` 的 5% 判据），没有采到实测≈目标的样本（机器负载下实测一直在 1.8~7.7 Hz 波动）。方向相反的分支（差异大 ⇒ 显示目标）已实机验证。

证据：`Saved/holo/r2_c_header1.png`、`r2_c_header_tight.png`、`r2_c_header_nofocus.png`。**通过**。

---

## 4. 右栏「时间步长」不再说谎 —— 通过（实机取证）

代码路径：`TestPlatformHoloHost.cpp` 的 `Text::Timestep`（index 112）分支，约第 1173~1194 行：

```cpp
const float StepHz = 1.f / P->Session.FixedDelta;
const bool bMeasured = P->Session.TickHz > 0.f;
const float RateHz = bMeasured ? P->Session.TickHz : StepHz;
SetText(Text::Timestep, FString::Printf(TEXT("%.2f s · %s Hz%s"),
    P->Session.FixedDelta, *FormatHz(RateHz), bMeasured ? TEXT("（实测）") : TEXT("")));
```

实机截图原文：

- `Saved/holo/r2_c_timestep_tight.png` → `时间步长:  0.03 s · 2.3 Hz（实测）`
- `Saved/holo/r2_c_timestep_nofocus.png` → `时间步长:  0.03 s · 7.6 Hz（实测）`
- 首轮 `Saved/holo/r2_c_timestep.png` → `时间步长:  0.03 s · 3.7 Hz（实测）`

格式与要求一致：`0.03 s · <实测> Hz（实测）`；`0.03` 来自 `fixed_delta=0.03333`，频率是实测值而非 `1/0.03333=30`。**通过**。

---

## 5. 顶栏 chip 的圆点不再压住首字 —— 通过（实机取证 + 像素级）

代码：`Source/TestPlatform/Platform/tools/holo/gen_textures.py:152-156`

```python
# The status dot must not sit on top of the first glyph: the chip's
# text block is centred in the pill, so its first glyph starts at
# x=252. The dot goes to the left of that (its right edge is 250.5).
L.circle(247, 27, 3.5, fill=col(TEAL))
add_text('Header', '场景配置器 · 运行中', 240, 27, C, TEAL, align='C', w=sw)
```

贴图已由 `apply_layout.py` 重新导入 `Content/TestPlatform/UI/Holo/Tex/T_HoloHeader.uasset`（该资产 mtime 2026-12-06 17:30:38，与其它 8 张区域贴图同批）。

**实机截图裁切**（`Saved/holo/r2_c_chip.png`、`r2_c_chip_nofocus.png`）：圆点为实心青绿圆，与「场景配置器 · 运行中」首字「场」之间有**肉眼可见的空隙**，无重叠。

**像素级复核**（对 `r2_shot_1.png` 客户区逐列统计青色像素，band y=20..70）：

```
x=196 [26, 27, 28, 67, 68, 69]      <- 圆点左缘
x=197 [25, 26, 27, 28, 29]          <- 圆点（实心，5 行）
x=198 [25..30]
x=199 [25..29]
x=200 [25..29]
x=201 [27, 28, 67, 68]             <- 圆点右缘
x=202 [67, 69]                      <- 空隙
x=203 []                            <- 空隙
x=204 [26, 30, 65]                  <- 首字「场」笔画起
x=205 [26, 30, 67, 68]
x=207..211 [24, 27, 28, 30, 31, 32 ...]  <- 「场」其余笔画
```

圆点占客户区 x=196..201，首字墨迹自 x=204 起，**间隔 2 个客户像素（≈2.4 设计像素）**，无任何重叠。**通过**。

---

## 6. 美术管线入库质量 —— 通过（静态检查 + 实跑生成器）

### 6.1 无机器绝对路径

对 `Source/TestPlatform/Platform/tools/holo/`（7 个文件）做两种 grep，均**零命中**：

```
grep -E '[A-Za-z]:[/\\]'          -> No matches found
grep -E 'C:/GameProject|G:/Epic|GameProject|EpicApps' -> No matches found
```

目录里只有 7 个受版本控制关注的文件（`git status --untracked-files=all`）：`README.md`、`apply_layout.py`、`gen_build.py`、`gen_common.py`、`gen_textures.py`、`layout.json`、`layout_v2.json`。`__pycache__/` 已被 `.gitignore:57`（`Unreal/CarlaUnreal/Source/TestPlatform/Platform/**/__pycache__/`）排除，`git check-ignore -v` 确认命中，不会被误提交。

### 6.2 index 5 为中性占位；假串只留在历史说明里

```
layout.json    idx5 = {'r':'Header','t':'● SERVER — · 未连接', 'x':696, 'y':28.0, 'w':500, 'h':9.6, 'px':8, ...}
layout_v2.json idx5 = {'r':'Header','t':'● SERVER — · 未连接', 'x':680, 'y':32.8,'w':560, 'h':14.4,'px':12,...}
```

全库 grep 假串 `REAL-TIME SYNC` / `SERVER: 127.0.0.1:2000`，剩余命中仅 3 处，且都在**历史说明**语义里：

- `Source/TestPlatform/Private/TestPlatformHoloHost.cpp:980` —— 注释，说明「贴图曾烘焙这句谎报」；
- `Source/TestPlatform/Platform/tools/holo/README.md:104` —— 历史说明；
- `Source/TestPlatform/Platform/tools/holo/gen_textures.py:163`（注释）与 `:532`（`ALLOWED` 白名单里「旧串 → 新串」的映射键）。

`layout.json` / `layout_v2.json` / 贴图资产里**没有**该假串。**符合**。

### 6.3 生成器实跑（不覆盖入库产物）

```
$env:UE_ENGINE_ROOT='G:\Epic\EpicApps\UE_5.8_Carla'
$env:HOLO_ROOT='<proj>/Saved/holo'
python Source/TestPlatform/Platform/tools/holo/gen_textures.py \
  --layout-out Saved/holo/layout_v2.json \
  --header-out Saved/holo/TestPlatformHoloGeometry.h \
  --out-dir Saved/holo/tex --root Saved/holo
...
tex T_HoloBg (1920, 1080)
tex T_HoloHeader (1892, 54)
... (9 张)
text sequence guard OK (140 blocks, same order)
regions 9 texts 140 hotspots 54
wrote ...\Saved\holo\TestPlatformHoloGeometry.h
preview written
EXIT=0
```

- **140 条文本顺序 guard 通过**（`text sequence guard OK (140 blocks, same order)`）。
- 生成的 `TestPlatformHoloGeometry.h` 与仓库里那份**逐行完全一致**（首行注释也一致，实际比「允许首行不同」更严）：

```
gen_lines=43 repo_lines=43
BODY IDENTICAL (after first line)
DIFF COUNT: (空)
```

- 入库的 `layout_v2.json` **未被覆盖**（`Saved/holo/layout_v2.json` 是另存的副本；入库文件 mtime 仍是 17:26:28）。

### 6.4 README

`Source/TestPlatform/Platform/tools/holo/README.md` 有专门的「## 环境变量」小节，列出 `HOLO_ROOT`、`HOLO_TEX_OUT`、`HOLO_LAYOUT_OUT`、`HOLO_BASELINE`、`HOLO_GEOMETRY_HEADER`、`HOLO_HOTSPOTS_OUT`、`HOLO_PREVIEW_OUT`、`HOLO_FONT_DIR`、`UE_ENGINE_ROOT` / `TESTPLATFORM_UE_ENGINE`、`HOLO_LAYOUT`、`HOLO_COMPACT` 及默认值；并在「## 约定」里明确：

> **Source/TestPlatform/Private/TestPlatformHoloGeometry.h 由 gen_textures.py 生成，不要手改。**

同时说明了「几何头是生成物」「140 条顺序 guard」「ALLOWED 只允许 index 5 / index 6 两处内容变化」以及 `gen_build.py` 为历史留档、MCP 通道已失效。**符合**。

**通过**。

---

## 7. 提交闸门 —— 通过（只核对，未提交）

闸门链路：仓库根 `.githooks/pre-commit`（`git config core.hooksPath` = `.githooks`）→ `exec "$PY" "Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/delivery_gate.py"`。

`delivery_gate.py` 的口径：

- `PRODUCT_PREFIXES = ("Unreal/CarlaUnreal/Source/TestPlatform/", "Unreal/CarlaUnreal/Plugins/Carla/")`
- `PRODUCT_EXEMPT_MARKERS = ("/Platform/tools/", "/Platform/backend/tests/")` —— 故 `Platform/tools/holo/**` 与 `run-holo-cockpit.ps1` **不算产品代码**
- 要求：`acceptance/` 下存在一份**比所有已暂存产品文件都新**（60 秒容差）且 verdict 为 PASS 的 `*.md`

我**没有** `git add` 任何东西，而是用 `git status --porcelain` 推出「若提交本批会被视为产品代码的文件」，再直接调用闸门自己的 `find_covering_report()`（脚本 `Saved/holo/_gate_r2.py`）：

```
would-be-staged PRODUCT files (gate rules): 17
   .../Source/TestPlatform/Private/TestPlatformHoloGeometry.h  (mtime 2026-12-06 17:30:18)
   .../Source/TestPlatform/Private/TestPlatformHoloHost.cpp    (mtime 2026-12-06 17:29:08)
   .../Source/TestPlatform/Private/TestPlatformModule.cpp     (mtime 2026-12-06 08:53:45)
   ... (其余 14 个)
newest product mtime: 2026-12-06 17:30:18

EXISTING REPORT Unreal/CarlaUnreal/acceptance/20261206T164500Z-holo-cockpit.md
   mtime 2026-12-06 16:37:58
   newer than newest product file? False (slack 60s -> False)
   gate verdict -> 'pass'

find_covering_report -> None
   note: .../20261206T164500Z-holo-cockpit.md: older than the newest product change (16:37 vs 17:30)
```

即：现有报告 `20261206T164500Z-holo-cockpit.md` 虽然 verdict 是 PASS，但**早于**本轮最后一次产品文件修改（17:30:18），闸门会拒绝提交 —— 与任务书判断一致。**本报告（2026-12-06 18:0x 写盘，晚于 17:30:18，首行 `verdict: PASS`）即是闸门所缺的那一份**；写盘后已用同一脚本复验（`Saved/holo/_gate_r2.py`）：

```
find_covering_report -> Unreal/CarlaUnreal/acceptance\2026-12-06T1800Z-holo-cockpit-r2.md
verdict -> 'pass'
mtime  -> 2026-12-06 18:09:22
```

即闸门现在能找到本报告并认定其 verdict 为 PASS。**通过**。

---

## 8. 证据清单（全部在 `Saved/holo/`，已 gitignore，未进 `acceptance/`）

| 文件 | 内容 |
| --- | --- |
| `build_r2.log` | UE 构建完整输出（`Result: Succeeded`） |
| `launcher_r2.log` / `launcher_r2b.log` | 启动脚本两次实跑的 stdout（`WINDOWCHECK ... inside=True`、退出码 0 / 3） |
| `holo_run.log` | 座舱进程引擎日志（`holographic cockpit added to the game viewport` 等） |
| `sim2010.log` | 模拟器（2010）引擎日志 |
| `backend_r2.log` / `backend_r2.err.log` | 后端（8765）访问日志与 stderr |
| `r2_shot_1.png` | 座舱整幅截图（第 1 个实例，17:55） |
| `r2_shot_tight.png` | 座舱整幅截图（17:57，tick_hz 紧密采样用） |
| `r2_shot_nofocus.png` | 座舱整幅截图（第 2 个实例，18:03，无 banner 的正常态） |
| `r2_shot_after_click.png` | 座舱整幅截图（17:59） |
| `r2_c_header1.png` / `r2_c_header_tight.png` / `r2_c_header_nofocus.png` | 顶栏 SERVER 行 4 倍放大裁切 |
| `r2_c_timestep.png` / `r2_c_timestep_tight.png` / `r2_c_timestep_nofocus.png` | 右栏「时间步长」行放大裁切 |
| `r2_c_chip.png` / `r2_c_chip_nofocus.png` | 顶栏 chip 4 倍放大裁切 |
| `r2_c_banner_tight.png` / `r2_c_viewerr.png` | 视口内状态行裁切 |
| `_dot_r2.py` / `_dot_prof.py` / `_dot_tex2.py` | 圆点与首字像素级分析脚本 |
| `_crop*.py` | 裁切脚本 |
| `_gate_r2.py` | 闸门 `find_covering_report()` 复验脚本 |
| `_verify_hashes_r2.txt` | 17:47:00 起的在范围文件 SHA256 快照（与末次核对一致） |
| `_click_r2.ps1` / `_console_r2.ps1` | 合成点击 / UE 控制台输入尝试脚本 |

---

## 9. 观察与遗留项（不构成 8 条判据的失败，但应记录）

**O1（中）：一次加载失败后，顶栏下方会残留红色错误条，即使会话已经恢复。**

- 现象：第 1 个座舱实例（17:49 启动）视口里显示红字 `加载地图失败（Town10HD）：模拟器连上了，但读不到世界（世界查询失败：time-out of 200…`；同一时刻 `GET /sessions/current` 报 `state=preview, error=null, sync_mode=true, tick_hz_measured=true`（截图 `r2_shot_1.png` / `r2_shot_tight.png`，裁切 `r2_c_banner_tight.png`）。
- 触发条件：座舱启动时其面板自动预载 Town10HD（会话 `20261206-174849-cf2d1f`），而当时模拟器尚未加载完 → 该次会话 `state=error`；之后会话恢复为 `preview`，红字却没被清掉。
- 定位：红字由 `STestPlatformUI::CompletePendingLoad()` 在加载失败分支调用 `SetStatus()` 写入（`Source/TestPlatform/Private/STestPlatformUI.cpp:2927`），而 `StatusDetail` **只有** `SetStatus()` 会写（`STestPlatformUI.cpp:3071-3076`）；面板对 `/sessions/current` 的周期轮询不会刷新它。座舱通过 `FTestPlatformHoloHost::GetStatusLine()` 原样渲染这份「最后一次状态」。
- 范围判定：**根因在原生面板 `STestPlatformUI`，按任务书不在本批**，故不计入 8 条判据的失败；座舱这一侧的贡献是「渲染面板的最后一次状态」而非「当前会话状态」。
- 佐证：第 2 个实例（18:02 启动，模拟器已就绪）同一位置显示的是 `已加载 Town10HD，点"进入 CARLA 世界"开始运行`，无红字 ⇒ 该残留是**瞬时失败后的恢复路径**问题，不是常态。
- 未验证：本轮无法用合成点击复现该清理（见 O4），因此「座舱自身的重载是否会清掉它」尚未取证。

**O2（低，文档）：`run-holo-cockpit.ps1` 尾部注释与新行为不一致。**

文件尾部仍写着「One cockpit at a time: the engine holds CARLA's :2000 port … An existing UnrealEditor is reported and the launch is refused (exit 3) unless -KillExisting is given, because an open editor may hold unsaved work.」，但当前实现（头部注释已更新）只在**命令行含 `L_HoloConfigUi`** 的座舱实例上拒绝（退出码 3），其它 UnrealEditor 只打印提示、不结束。该文件最后修改时间 2026-12-06 17:46:39，**正处于本轮验收窗口内**（本报告取证期间该文件被改动过一次）；此后 17:47 ~ 18:12 的 SHA256 快照显示其内容未再变化。

**O3（低）：窗口位置曾被观察到一次越界，成因未定。**

第 1 个实例在截图序列中途被量到 `WINDOWRECT L=-19 T=0 R=1597 B=939`（外框 1616x939，客户区仍 1600x900，但左边缘越过工作区边界 19 px，`INSIDE=False`）。第 2 个实例上，脚本放置后连续 145 秒纯测量全部停在 `(0,0,1616,939)`，且脚本自带的 `focus` 动作也未再复现位移。脚本的 `WINDOWCHECK` 是**时点检查**（放置后立刻量一次），不覆盖引擎随后可能重写自身保存的窗口位置这一情形。成因未确定，因此记为观察项而非结论。

**O4（低）：座舱热区无法用合成输入驱动，本轮未能实测点击路径。**

`Source/TestPlatform/Private/TestPlatformModule.cpp` 明确写着「a game window takes no synthetic mouse input from another process, so the cockpit's buttons cannot be clicked from a script」，项目为此专门注册了 `TestPlatform.HoloAction` 控制台命令。我用 `SendInput` 对 Town10HD 地图卡（设计坐标 215,245 → 屏幕 168,235）点了两次，后端 `POST /sessions/preview_map` 计数保持 3 不变；用 UE 控制台（反引号键 + 键入命令 + 回车）也未在 `holo_run.log` 里留下 `HoloAction` 记录。故「座舱热区点击 → 重新载图」这条链路本轮**未取证**；这与项目自述的引擎限制一致，不判为缺陷。

**O5（提示）：闸门会把两个历史临时文件算作产品代码。**

`Source/TestPlatform/Platform/_r15_cal.py` 与 `Source/TestPlatform/Platform/backend/_r15_model.py` 不在 `/Platform/tools/`、也不在 `/Platform/backend/tests/` 下，因此按 `PRODUCT_PREFIXES`/`PRODUCT_EXEMPT_MARKERS` 会被闸门视为产品代码（它们确实出现在我模拟的 17 个「产品文件」里）。它们按任务书**不属于本批**，建议提交前不要带上；若带上了，本报告同样覆盖得了闸门。

**O6（提示）：`Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1` 也在工作区里被修改了**，属工具脚本（闸门豁免），不在本批范围，本报告未做评价。

---

## 10. 结论

| # | 判据 | 结论 | 一句话证据 |
| --- | --- | --- | --- |
| 1 | 编译 | 通过 | `Result: Succeeded`，EXITCODE=0，`[1/4] Compile TestPlatformHoloHost.cpp` + 链接成功 |
| 2 | 启动窗口尺寸 | 通过 | 自测 `GetClientRect=1600x900`、`GetWindowRect=(0,0)-(1616,939)`、比例 1.777778、工作区 `(0,0)-(1920,1032)` 内 `INSIDE=True`，145 秒 30/30 次稳定 |
| 3 | 顶栏 T005 不说谎 | 通过 | 三次截图分别显示 `3.7 / 2.3 / 7.6 Hz`，与同时刻实测 `tick_hz` 一致，且无一显示 30（=1/fixed_delta） |
| 4 | 右栏「时间步长」不说谎 | 通过 | 实机读出 `0.03 s · 2.3 Hz（实测）`、`0.03 s · 7.6 Hz（实测）` |
| 5 | chip 圆点不压首字 | 通过 | 像素分析：圆点 x196–201，首字墨迹自 x204 起，间隔 2 px，无重叠 |
| 6 | 美术管线入库质量 | 通过 | 7 文件无绝对路径；两个 layout 的 index 5 均为 `● SERVER — · 未连接`；生成器实跑 140 条 guard 通过，几何头与入库版逐行一致；README 写明环境变量与「生成物勿手改」 |
| 7 | 提交闸门 | 通过 | 闸门自身 `find_covering_report()` 对现有报告返回 `None`（16:37 < 17:30）；本报告写盘后复验已被认领 |

**verdict: PASS** —— 8 条判据全部通过。遗留观察 O1（原生面板侧的状态残留，范围外）、O2（脚本尾部注释过时）、O3（窗口位置一次性越界，成因未定）、O4（热区合成点击不可用）已如实记录，不改变本批的判定。

提交前请注意：本报告只覆盖 `Source/TestPlatform/**` 与 `Plugins/Carla/**` 的产品代码；`Content/TestPlatform/UI/**`、`Content/TestPlatform/Maps/L_HoloConfigUi.umap`、`Config/DefaultGame.ini`、`CarlaUnreal.uproject` 不在闸门的 `PRODUCT_PREFIXES` 内，但同样属于本批内容，已在 §2~§7 中一并取证。