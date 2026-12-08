# 全息座舱：运营方七条改动的实现与取证

- 时间：2026-12-07（UTC）
- 范围：`Source/TestPlatform`（座舱宿主 C++、美术生成器、导入脚本）、`Content/TestPlatform/UI/Holo`（9 张区域贴图、8 张车辆转台图、WBP）
- 座舱窗口：1600x900（`-ResX 1600`）为主取证，另在 1280x720（`-ResX 1280`）复核一次窄窗口下的排版与输入边界；后端在 127.0.0.1:8765

## 一、逐条处理与取证

| # | 运营方的问题 | 现在的样子 | 取证 |
|---|---|---|---|
| 1 | 顶栏左上角「场景配置器 · 运行中」药丸（含边框、圆点、左侧青色短横线）与「● 后端目录实时同步」不要了 | 贴图里这几块图元不画了；文本登记保留并打 `hidden`，UMG 侧收成 Collapsed。整块只剩三枚页签 | `Saved/holo/v4_full_1600.png`（顶栏左上角） |
| 2 | 顶栏大标题下的 SERVER 行改成后端健康 + 会话状态 | 改成 `● 后端 · <在线/未连接> · 会话 · <运行中/预览中/加载中/已停止/错误/未开始/未知> · <同步模式 · 实测 Hz / 异步模式>`，口径取自老关卡原生面板（`STestPlatformUI::StateText`；原生面板那两枚芯片是「服务器 — · 未知」+「会话 · 未开始」，本实现把它们合并成一行、并把「服务器」写成「后端」——同源同结构，措辞没有逐字照搬）。实测 Hz 只在同步模式的会话里出现，异步时这一段就是`异步模式`（本机没有模拟器，会话处于「错误」，所以截图上是`● 后端 · 在线 · 会话 · 错误 · 异步模式`）。CARLA 的 RPC 端点不再出现在界面上 | `Saved/holo/v3_hdrline.png`：`● 后端 · 在线 · 会话 · 错误 · 异步模式` |
| 3 | 顶栏左上角加三枚页签：场景配置（激活）/ 场景库（预留）/ AI创建（预留） | 激活项白字粗体 + 底部青绿下划线（运行时画，因为选中项要能换），未激活项灰字 + 竖分隔线（贴图里的静态图元）。两枚预留页签点了不切页，状态栏给出提示 | `Saved/holo/v3_tabs.png`（样式）、`Saved/holo/c_tab.png`（点「场景库」后的提示「「场景库」尚未实现（预留页签）」）。下划线的颜色是量出来的，不是看出来的：1280 截图第 62 行有连续 59 个像素 RGB(102,235,247)（青绿），位置正好落在设计坐标 y=46 的下划线上；未激活的两枚页签没有这条线 |
| 4 | 车辆槽的「3D SLOT」占位换成真实车辆模型 | 8 台车各一张离线渲的转台 flipbook（24 帧并排，246x98/帧，透明背景），运行时按 UV 切片取帧；鼠标停在槽上时转台转动，离开回到第 0 帧；被选中的那台车有青色框 + 琥珀「Selected」徽章。**素材中途返工过一次**：第一版有 4 帧被场景里的树干/柱子挡住（车身被切掉一块，悬停播放时肉眼可见），已加遮挡判据重渲并换机位，见第二节 | `Saved/holo/v4_ped.png`（8 台车 + 选中框）、`Saved/holo/c_sel.png`（点 Audi TT 后选中态跟着走）。悬停转台：`Saved/holo/c_hover_ab.png` 是悬停前后两帧的 Audi TT 槽位并排 —— 上面一帧是车头朝右的转角，下面一帧是接近侧面的转角，姿态确实在转，不是同一张图 |
| 5 | ①天气 5 枚预设芯片的选中框烤死在贴图里（「自定义」永远亮）②滑条旋钮烤死在贴图里，滑动后旧位置留青圈 | ①芯片贴图统一画 idle 底，选中框改由运行时覆盖层画（和路线芯片同一套做法），且同一时刻只有一枚有框；②贴图只留轨道底槽，填充段与圆旋钮都由运行时画 | `Saved/holo/c_wx2.png`：只有「多云·正午」有青框、其余四枚无框；八条滑条的圆旋钮跟值走（拖动后「云量」填充到 50%，且预设选中态自动落到「自定义」）。1280 宽下复测：拖「太阳方位角」到 36°，预设选中态落到「自定义」，后端日志新增 `POST /sessions/20261208-045244-c4acb5/weather 200`（拖动前日志里只有一次 `GET /weather` 目录拉取）——`Saved/holo/w1280_slider.png` |
| 6 | ①删视口底部的图例（可行驶道路/规划路线/主车/水域）与右下「视角：俯视/跟随/驾驶员」芯片 ②左键拖动与滚轮只能在这个窗口里生效 | ①五条登记打 hidden，贴图不画；②壳层吞掉冒泡到它的事件，于是只有 3D 带里的 catcher 能收到拖拽与滚轮，卡片上的拖拽/滚轮既不控制地图也不落到游戏视口 | 日志计数（1600 宽）：带内拖拽 → 12 条 `cockpit: pan`；卡片上拖拽 → 0 条；带内滚轮 → 1 条 `cockpit: zoom (-1.0)`；卡片上滚轮 → 0 条。1280 宽复核（本轮补测，座舱 PID 33264）：带内拖拽 → pan +12；带内滚轮 → zoom +1；卡片上滚轮 → zoom +0；卡片上拖拽 → pan +0 |
| 7 | 所有的字体都大一点 | 设计稿字号 26/22/18/16/14/13（UMG 侧按 px*0.75 写入），Slate 侧的地图卡名 18、ACTIVE 徽章 13、状态栏 15、车辆徽章 11 | `Saved/holo/v4_full_1600.png` 与 `Saved/holo/v4_slot.png`。字号前后对比：同一处大标题「CARLA 自动驾驶云端仿真测试中心」在上一批的 `Saved/holo/rm2_full_1600.png` 与本批的 `Saved/holo/v4_full_1600.png` 里裁同一块（`Saved/holo/ov_j_title_cmp.png`，上=前，下=后），字形明显变大；左栏「01 空间数字孪生 · 地图矩阵」的字形也变大了，但幅度小得多：同一块裁剪上量出来的白色字形高度 15px → 16px、宽度 181px → 191px（`Saved/holo/ov_u_title_cmp.png`）—— 它用的是 H2 一档（20 → 22 设计像素），而大标题用的是 H1（24 → 26），所以前者的视觉增量本来就小 |

## 二、顺带处理的两件事（同一族问题，请一并复核）

1. **车辆槽的「选中态」也从贴图里拿掉了。** 原来第一格烤死了渐变面板与琥珀「Selected」徽章 —— 不管运营方选哪台车，看上去永远是第一格被选中。现在渐变面板与徽章都不画，选中框和徽章由运行时画在被选中的那一格上，「Selected」这条文本登记保留并打 hidden。
2. **车辆转台素材返工（自查发现，不在运营方的七条里）**。第一版 flipbook 里 Audi TT 第 5 帧、Nissan Patrol 第 2/3 帧、Mini Cooper 第 5 帧、Lincoln MKZ 与 Dodge Charger 的第 5 帧，车身被场景里的树干/柱子挡住 —— 抠图只留下没被挡的那一半，车身上出现一道硬切边。悬停播放时这个断口是肉眼可见的。
   修法有三步：
   - 渲染脚本 `render_vehicle_shots.py` 里加了**局部塌陷**判据（`OCCLUSION_RATIO = 0.78`）：车转一圈是连续的，相邻两帧的车身像素数几乎一样，某一帧塌到左右邻居均值的 78% 以下，就是那个角度上被挡住了；以前只比全局中位数，抓不到这种局部塌陷（车转到正前/正后本来就窄，不是遮挡）。
   - 新增质量闸门 `check_vehicle_sheets.py`：逐帧量车身像素、跑同一判据，有遮挡帧就非零退出。当前 8 台车全部通过（`TOTAL occluded frames: 0`）。
   - 受影响的 6 台车重渲（换了机位），重新导入纹理并实机复核：Audi TT 第 5 帧车身像素从 4778 恢复到 8770，Nissan Patrol 第 2/3 帧从 4373/6495 恢复为完整的整车。
3. **天气滑条的轨道高 2px 的错位**（运行时旋钮轨道比贴图轨道高 2px）一并修正：运行时的 TrackY 由 5.5 改为 7.5，旋钮从白方块改成青圆 + 深色内芯。

## 三、索引契约（140 条文本）

页签没有新增索引，就地复用了顶栏左上角被清空后空出来的三个文本块（原 CARLA 三行字，运营方删掉的那三行）：

- `Text::Tab0 = 0`（T000/T001/T002），前面的索引一个没动，总数仍是 **140**。
- 生成器的 guard 仍然通过：`text sequence guard OK (140 blocks, same order)`。
- 基线 `layout.json` 同步改成页签三行（这是有意的设计变更，不是漂移）。

## 四、实现过程中踩到并修掉的坑

- **车辆图一开始只画成一条竖线**：纹理刚 LoadObject 出来时 `GetSizeX()` 还是 32x32 的占位尺寸，按它算出的帧宽高比是 0.04。改成**绘制时**实测纹理尺寸，并且只接受「宽度能被 24 整除且每帧 ≥16px」的尺寸，否则退回渲染器用的 246x98 比例。
- **WBP 里新建文本块这条路走不通**：这个引擎版本的 Python 没有暴露 `WidgetTree.all_widgets`，`widget_blueprint.widget_tree` 也不是属性。因此放弃「追加 T140..T142」的方案，改为复用已有文本块（见第三节）。`apply_layout.py` 里保留了「缺失即新建」的分支，但它现在会软失败并记录 error，不会让整轮导入崩掉。
- **贴图纹理枚举在 5.8 变了**：`TC_UserInterface2D` 没有了，改用 `TC_EditorIcon`（无压缩 RGBA8）+ `TMGS_NoMipmap`，避免 mip 链把一帧糊进下一帧。
- **合成的鼠标事件会「打不中」窗口，原因有两个，都不是座舱的 bug**：一是桌面前台窗口被抢走（座舱窗口不是前台时，UE 收不到鼠标消息，`SetForegroundWindow` 会被 Windows 的前台锁拒绝，Alt 键配合 `keybd_event` 才能抢回来）；二是用 `SendInput` + `MOUSEEVENTF_ABSOLUTE` 注入移动时，坐标按**主显示器**归一化，多屏下会落到别的显示器上去。滚轮用 `SetCursorPos` + 绝对屏幕坐标，拖拽改用「`SetCursorPos` 移动 + `mouse_event` 按下/抬起」，拖拽才真正落在窗口上。判定「转台在动」同理：要看**车辆带**的像素差，不能看整图差（3D 视口的云一直在动）。

## 五、没有验证到的部分

- **取景/相机框图**：本机 127.0.0.1:2000 没有 CARLA 模拟器（座舱日志里那句「CARLA 未运行：127.0.0.1:2000」就是这个），所以「选中路线后相机框住整条路线」这一类需要模拟器配合的效果本轮无法取证，标 `unverified`。
- **天气/车辆的后端生效**：拖动确实会让座舱向后端提交（后端日志里有 `POST /sessions/<id>/weather 200`），但本机没有 CARLA 模拟器（127.0.0.1:2000 无监听），会话本身处于「错误」状态，所以「天气真的落到 CARLA 世界里」「相机取景框住整条路线」这类**需要模拟器配合**的效果无法取证，标 `unverified`。界面侧（选中框、徽章、旋钮、页签提示、拖动提交）都有实机证据。

## 五之二、窄窗口（1280x720）复核

- **排版没有溢出**：八条天气滑条（温度/湿度/风速/沙尘 + 太阳方位角/云量/降水/路面积水）全部完整显示；「导出设置」一行的三个复选框（metrics.csv / events.json / config.json）没有贴边或被裁；右下「06 本次配置摘要」里那行说明文字（`路线按 xodr 生成 (road_id / lane_id / s)，坐标时刻可解析。`）会折成两行但没有超出卡片；左栏地图卡名（Town10HD / Town01 / Town04）都在卡片内。
- **左栏地图列表仍可滚动**：滚轮在列表上滚，标签行整体上移 73px（Town10HD 的标题行从 y=239 移到 y=166），说明 SScrollBox 自己在处理滚轮，没有被壳层吞掉。
- **输入边界在窄窗口下同样成立（本轮把六项全部补齐）**：座舱起在 1280x720（PID 33264），基线计数 `pan=0 zoom=0`，然后逐项注入并数日志：
  | 输入 | 落点 | 日志增量 |
  |---|---|---|
  | 左键拖动 | 3D 带内 | `cockpit: pan` **+12** |
  | 滚轮 | 3D 带内 | `cockpit: zoom` **+1**（`cockpit: zoom (-1.0)`） |
  | 滚轮 | 04 卡片上 | `cockpit: zoom` **+0** |
  | 左键拖动 | 04 卡片上 | `cockpit: pan` **+0** |
  | 左键拖动 | 06 卡片上 | `cockpit: pan` **+0** |
  | 左键拖动 | 左栏地图列表上 | `cockpit: pan` **+0** |

  上一轮这里留的「1280 没单独量带内滚轮」的缺口已经补上：现在 1280 与 1600 两个宽度下，带内拖动/滚轮都只有 3D 带里的 catcher 能吃到，卡片与左栏上的同类输入一条都不产生。
- 证据：`Saved/holo/w1280_inband.png`（带内滚轮后）、`w1280_cardwheel.png`（卡片上滚轮后）、`w1280_final.png`（六项测完后的终态）。
- **车辆行右缘没有被切掉**：第 8 辆（Kia Niro）的名字完整落在斜切边框内侧，没有压线也没有出界（`Saved/holo/ov_g_vehicle_right.png`）。
- 证据：`Saved/holo/w1280.png`、`ov_*.png`（各区域放大）、`scroll_big.png`（列表滚动后）、`w1280_slider.png`（拖动后）。

## 五之三、卡片自身的交互没有被「壳层吞事件」误伤

- **复核动机**：问题 6 的做法是让壳层吞掉冒泡到它的事件，于是冒出一个担心：卡片自己的控件（滑条、芯片、热点按钮）会不会也被一起吞掉、变成死的。座舱起在 1600x900（PID 28096），在**壳层已经在吞事件**的状态下逐项点：

  | 交互 | 落点 | 观测 |
  |---|---|---|
  | 数值热点点击 | 04 卡片「目标速度」的值 | **50 km/h → 55 km/h**（同一块裁剪的像素和 264042 → 429708，hover 底色也变了） |
  | 复选框点击 | 04「忽略红绿灯」、05「config.json」 | 像素前后完全相同 —— 见下面第二条 |
  | 同两次点击的副作用 | 上述两处 | `cockpit: pan` +0、`cockpit: zoom` +0（点击既没有控制地图，也没有被当成地图操作） |

- **结论：叶子控件自己处理的事件照常到达。** 本轮直接证明的是「目标速度」这一处：它的值文本本身就是热点（`HoloGeo::NumberTargetSpeed`，设计坐标 1675,252,221,18），点它就把 schema 步进到 55（像素和 264042 → 429708）—— 说明壳层吞的是**冒泡上来又没人处理**的事件。天气芯片、车辆槽、页签、天气滑条这四处热点在更早的取证里已经各自验过（`c_wx2.png` / `c_sel.png` / `c_tab.png` / 后端 `POST /sessions/<id>/weather 200`）。
- **04/05 那几个勾选框点了看不出变化，但**不是**本批引入的回归**：勾选框的方框是 `gen_textures.py` 的 `checkbox2()` **烤进贴图的静态图元**（只画、不随状态更新），热点的处理代码 `OnToggleBoolParam` 与上一批逐字相同（`git diff` 里这一段没有任何改动）。也就是说它属于问题 5 的同一族「选中态烤死」，只是这一族（04 算法行 / 驾驶风格分段 / 背景车分段 / 这几个勾选框）不在运营方的七条里，本轮按保守默认没动。
  - 顺带说明：勾选框的**热点是有的**（`HoloGeo::BoolTrafficLights` = 1485,307,96,18，本次点击落点 1490,314 正在框内）。按代码路径推断（**这一条没有取到观测证据**：bool 的值不在任何可见文案里，会话也没在跑），点击应当会走 `OnToggleBoolParam` 翻这个 bool 并重建 agent/摘要，只是**外观上看不出来** —— 想让它可见，需要和问题 5 一样把勾选框改成运行时绘制。
  - 证据：`Saved/holo/cb_before.png`、`cb_after.png`、`cb_zoom_before.png`、`cb_zoom_after.png`（勾选框前后逐像素相同）、`num_before.png`、`num_after.png`、`num_zoom_after.png`（50 → 55）。

## 六、复现方式

```powershell
# 1) 重新生成美术与几何头
$env:UE_ENGINE_ROOT = 'G:\Epic\EpicApps\UE_5.8_Carla'
$env:HOLO_ROOT = '<工程根>\Saved\holo'
python Source/TestPlatform/Platform/tools/holo/gen_textures.py

# 2) 导入贴图 + 车辆转台图 + 重刷 WBP（需要没有编辑器在跑）
$env:HOLO_LAYOUT = '<工程根>\Source\TestPlatform\Platform\tools\holo\layout_v2.json'
UnrealEditor-Cmd.exe <工程根>\CarlaUnreal.uproject -run=pythonscript `
  -script='<工程根>\Source\TestPlatform\Platform\tools\holo\apply_layout.py' -unattended -nopause -nosplash -stdout

# 3) 编译
Build.bat CarlaUnrealEditor Win64 Development -Project='<工程根>\CarlaUnreal.uproject' -WaitMutex -FromMsBuild

# 4) 起座舱
pwsh -File Source/TestPlatform/Platform/tools/run-holo-cockpit.ps1 -ResX 1600
```

## 七、改动清单

- `Source/TestPlatform/Private/TestPlatformHoloHost.cpp` / `Public/TestPlatformHoloHost.h`
- `Source/TestPlatform/Private/TestPlatformHoloGeometry.h`（生成物）
- `Source/TestPlatform/Platform/tools/holo/gen_textures.py`、`layout.json`、`layout_v2.json`
- `Source/TestPlatform/Platform/tools/holo/apply_layout.py`
- `Source/TestPlatform/Platform/tools/holo/render_vehicle_shots.py`（新增：离线渲 8 台车转台 flipbook 的脚本；含遮挡判据与 manifest 合并）
- `Source/TestPlatform/Platform/tools/holo/check_vehicle_sheets.py`（新增：车辆 flipbook 的质量闸门，逐帧查遮挡）
- `Content/TestPlatform/UI/Holo/Tex/*.uasset`、`Content/TestPlatform/UI/Holo/Vehicles/T_Veh_*.uasset`（新增 8 张）、`Content/TestPlatform/UI/Holo/WBP_CarlaHoloCockpit.uasset`

车辆转台素材由 `render_vehicle_shots.py` 离线渲出（原始 PNG 在 `Saved/holo/shots/vehicles/`，不入库）；入库的是导入后的 `Content/TestPlatform/UI/Holo/Vehicles/T_Veh_*.uasset`，8 张合计约 7.7 MB（每张 5904x98 RGBA，24 帧 x 246x98，无压缩无 mip；运行时显存约 8 x 5904x98x4B ≈ 18.5 MB）。

## 七之二、车辆素材返工后的实机复核

- 座舱起在 1600x900，8 辆车整车完整地排在车槽里（`Saved/holo/v5_full_1600.png`，车槽区裁切 `Saved/holo/ov_y_ped_v5.png`）。
- 悬停转台仍然正常：鼠标停在 Audi TT 槽上，相隔 170ms 的两帧里该槽有 772 个像素变化 —— 上帧是前 3/4 角、下帧是侧后方，车身完整、没有断裂（`Saved/holo/ov_z3_tt_hover.png`）。
- 质量闸门：`python Source/TestPlatform/Platform/tools/holo/check_vehicle_sheets.py Saved/holo/shots/vehicles/manifest.json` → 8 台车全部 `occluded=[]`，`TOTAL occluded frames: 0`。

## 八、工作台状态

- 本批起的座舱（PID 17404 @1280x720、PID 25004 @1600x900、补测输入边界的 PID 33264 @1280x720、复核卡片交互的 PID 28096 @1600x900）与后端（PID 33972 / 30992 @8765）**都由我启动、取证后由我停掉**，端口 8765/8000/2000/2020 均已释放。
- 座舱运行期间模块会按 `TestPlatform.BackendAutoStart` 自动拉起后端（`launch.ps1` → `run.py`）；这一轮拉起来的（PID 17940）也已一并停掉，所以编辑器现在没有连着的后端 —— 需要的话用 `pwsh -File Source/TestPlatform/Platform/backend/launch.ps1 -Port 8765` 拉回来。
- 素材返工那轮为了跑离线渲染，我关掉了编辑器（渲染脚本要求独占，DLL 和端口都会被占着），渲完重新导入纹理、编译、复核之后**又把编辑器开回来了**（用户原先开着）。
- 旧的（被遮挡的）flipbook 备份已删掉，目录里只剩现在这一版 8 张。
- 临时脚本已清空（`Saved/holo/_*.py` 全部移入回收站）；保留 `_click_r2.ps1` / `_move_r2.ps1` / `_drag_r2.ps1` / `v_wheel.ps1` / `winshot.ps1` 五个取证辅助脚本。
