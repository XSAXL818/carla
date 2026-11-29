# 夜间批次计划（待「开工」指令）

用户指令（2026-11-30 01:06）：「总结一下所有待办项，今晚等会我给你说开工就可以自己干了」

执行规则：每批派 **Claude Code**（`subagent_claude_code`）实现 → 独立验收（原生 `subagent` + `ue-acceptance`）
→ FAIL 则把验收报告原样塞进**新** Claude 会话重做。全程同一台编辑器单例，串行，不并行改 UE 侧。

---

## 批次 0（正在跑）

**`portable-setup-2`** —— 修第 20 轮验收 FAIL 的 6 项

| 项 | 内容 |
|---|---|
| E1 | README 写从零搭建流程（或显眼链接到 `Docs/SETUP-ON-ANOTHER-MACHINE.md`） |
| E2 | 修假路径：`Platform/backend/environment.yml:13`、`platform.config.example.json` |
| E3 | `Platform/backend/launch.ps1:226-227` 写死的 conda 复用 `resolve-config.ps1` 的 `Resolve-PlatformPython` |
| E4 | `Platform/docs/architecture.md:11/288/365` 三处 `chat_carla` |
| E5 | **C++ 251+30 行必须编译**（上一轮从未编译过），附 `Result:` 原文 |
| E6 | 提交 17+ 路径并 `git push origin dev` |

验收通过条件：README 能从零走到搭建文档；`git rev-list --count origin/dev..HEAD`=0 且 `git status` 干净；
`Build.bat` 输出 `Result: Succeeded`；空配置 `setup.ps1 -Check` EXITCODE=0。

---

## 批次 1 🔴 路线可视化（用户 m00792 已批准改法，收益最直观）

文件：`Source/TestPlatform/Platform/backend/app/session_runner.py`

| 项 | 现状 | 目标 |
|---|---|---|
| **A1** 进场瞬间巨带宽 | `_route_thickness()` 在 `camera is None` 时返回 `ROUTE_FALLBACK_THICKNESS_M = 8.5`，上限 `ROUTE_MAX_THICKNESS_M = 30.0` → 首帧画出占屏 1/3 的巨带，几秒后变细 | 兜底降到 ~0.5 m，上限压到 ~2 m |
| **A3** 分视角线宽策略 | 单一公式 `thickness = 2*P*d/W`（P=8px, W=1280），预览与跟随共用 | 俯瞰预览：像素自适应（远时保底可见、近时不糊屏）；跟随视角：固定 ~0.35 m 世界宽度 |
| **A2** 颜色 | `ROUTE_COLOR_RGB = (255, 40, 210)` 洋红 | 提亮并避开路面灰；建议 `(0, 235, 255)` 青，与车辆/天空不撞色。若过曝环境下仍偏白，加暗色描边（同线画两遍，粗的深色在下） |

**验收**：进 CARLA 世界首帧线宽 ≤ 2 m（截图 + 后端日志厚度值）；跟随相机时 ~0.35 m；
颜色在 Town10 白日与过曝设置下都能与路面区分。

---

## 批次 2 🟡 后端数据正确性

| 项 | 现象 | 根因（已定位） | 修法 |
|---|---|---|---|
| **B1** 天气 custom 400 | 切"自定义"天气 → `POST /sessions/<id>/weather 400` | `_apply_weather()`（约 468-482 行）只有 `preset=="custom" and weather_cfg.get("custom")` 非空才走 custom 分支，否则落 `getattr(carla.WeatherParameters, "custom")` → None → `SessionError("未知天气预设 custom")` | preset=custom 但参数空时给明确 400 文案「自定义天气缺少参数」；界面切 custom 时用 schema 默认值补全 9 键；核对 `catalog.WEATHER_CUSTOM_KEYS` 每个键都能 `setattr`（现在 `hasattr` 过滤会静默丢弃） |
| **B2** 路线首规划全失败 | 新会话首次 `路线计划：0 段（…失败 47）`，几秒后重试才 `47 段` | 地图 `load_world` 刚完成、xodr 未解析完时 `get_waypoint_xodr()` 全返 None | `_build_plan()` 入口校验 `world.get_map()` 道路数>0，不可用则有限重试（3 次 × 0.5 s）；或把「47 段全失败」当作重试信号；日志区分「地图未就绪」与「航点真解析不了」 |
| **B3** 同步子步参数违规 | `WARNING: synchronous mode and substepping are enabled but the values … not valid. The values should fulfil fixed_delta_seconds <= max_substep_delta_time * max_substeps` | `fixed_delta_seconds=0.05` 但未设子步参数，用默认值不满足不等式 | `_set_settings()` 显式设 `max_substep_delta_time=0.01`、`max_substeps=10`（0.01×10=0.1 ≥ 0.05） |

**验收**：custom 天气 POST 200 且 9 个键全部生效（读回 `get_weather()` 比对）；新会话首次规划即成功（连续 3 次新建验证）；
启动日志无 substepping warning。

---

## 批次 3 🟡 健壮性与小缺陷

| 项 | 现象 | 修法 |
|---|---|---|
| **C1** 版本不匹配静默死 | 用 carla 0.10.0 客户端连 1.0 服务端时只打 `WARNING: Version mismatch detected` 然后在 startup 静默退出，用户只看到"后端没起来" | 启动时比对 `carla.__version__` 与服务器 `get_server_version()`，不匹配时 fail fast 并打明确文案（含当前解释器路径与应装的版本） |
| **C2** 预检漏 `tools/` | 只复制 `backend/` 起不来：`ModuleNotFoundError: No module named 'render_map_preview'`（`app/preview.py` 经 `paths.TOOLS_DIR = parents[2]/tools` 导入） | 启动预检把 `tools/render_map_preview.py` 纳入必需文件清单 |
| **B7** 短名地图不被识别 | `-Map L_TestPlatformEntry` 不触发面板 | 脚本侧把短名规范化为完整包路径再比对（C++ 侧已支持） |
| **B8** N2 竞态 | `ExpectedPreviewMap` 可能被**上一次会话遗留**的 error 清掉，窗口 ≤0.2 s | 清预期时校验 error 属于当前 session；或给预期加请求序号 |

**验收**：装 0.10 客户端实测后端明确报错退出（非静默）；删 `tools/` 后启动给明确缺失提示；短名启动面板出现；
竞态用单测或注入 error 复现验证。

---

## 批次 4 ⚪ UI 打磨（`Docs/UI-REVIEW.md`，F1/F2/F3 已由 `panel-fixes` 修完，剩余约 24 项）

按该文档「八、可落地改进清单（按收益/成本排序）」执行，优先做：

1. **车辆色块内联**（只在 >1 色时出现）+ 卡片 9→18 解除硬编码（已由 `panel-fixes` F2 处理，需复核）
2. **地图缩略图对比度不足**（最影响选图效率）+ 缩略图缓存清理入口
3. **地图区"有一行是废的"** + 缺「这张图是什么类型」标注
4. **路线区两个"被选中"** 状态冲突消除；**自定义路线入口是死按钮**（A1 类遗留，若不做需明确置灰并给 tooltip）
5. **参数区同权重噪声** + 七条具体改法
6. **搜索框在骗人**（实际不过滤）
7. 悬停反馈三个问题、无图标资产下的可辨识度

**验收**：逐条截图对比（改前/改后），并证明每个交互控件都有实际作用（点击 → 状态变化可见）。

---

## 批次 5 ⚪ 文档收尾

| 项 | 内容 |
|---|---|
| **D2** | `BUGS-PENDING.md` 有**两个 B9**（第 156 行车辆素材已修、第 229 行发行版后端未修），编号重复；B6（面板停止后不恢复）实际已由 `b256ddb56` 修掉但文档仍标未修；B3 与用户口中的"B3 停止按钮"是两条不同问题，需改名避免混淆 |
| **D3** | `AGENT-BASELINE.md` 追加每轮 Claude 实现的对照行（模板在该文件末尾） |
| **D4** | `TODO.md` / `WORKLOG.md` 与本计划对齐 |

---

## 明确不做（写了理由，避免下次重复讨论）

| 项 | 理由 |
|---|---|
| **B5** 同进程二次加载地图挂死 | 原因不明，需人工反复复现；且用户测试范围只 Town10，换图场景当前不在验收范围 |
| 发行版过曝 / 性能 / 日志 / 配置路径 | package 分支刻意不下发 `-ExecCmds`；用户明确"发行版后续不用管，只用来验证帧率" |
| 录制与导出 | 用户明确"先不做了" |
| 后端拆仓（`ADTestPlatform/`） | 用户决定"先把功能做完" |
| 其余 8 张地图 | 用户明确"只用考虑 Town10，其他先不做要求" |
| 零速判停滞（等红灯误报） | 用户 m00797 明确"先不修了" |

---

## 需要用户拍板的（只有一条）

**路线颜色 A2**：我打算改成青色 `(0, 235, 255)`，因为洋红在白日柏油上偏暗、在过曝下泛白。
如果你想保留洋红，说一声，我改成"洋红 + 深色描边"方案。
其余全部按上述自主执行，无需确认。

---

## 每批完成后的汇报格式

1. 改了什么（文件 + 行数）
2. 验收判定（PASS/FAIL + 报告路径）
3. 异常终止次数 / 重派次数
4. 一句话结论，附改前改后截图路径
