verdict: PASS

# 全息座舱：闸门竞态修复 + 窗口尺寸钉死

- 日期：2026-12-07
- 范围：`Source/TestPlatform/**`（产品代码）、`Source/TestPlatform/Platform/tools/holo/README.md`（文档）
- 背景：两件遗留待办 —— 「比例锁定 vs 钉死 1600×900」二选一，和「迟到的旧轮询 error 会清掉
  新请求的期望预览」的闸门竞态。

## 结论

1. 尺寸锁二选一：**定为钉死 1600×900**，不走 WM_SIZING 比例锁；并且把「钉死」从
   「引擎给的尺寸上限」补成 **OS 级别的真钉死**（摘掉缩放边框与最大化按钮，客户区仍是 1600×900）。
2. 闸门竞态：error 的归属改成「**这次请求自己创建的会话 id**」而不是「点击前最后一次轮询到的
   会话 id」。迟到的旧会话 error 不再清掉新请求的期望预览；请求自己的会话 error 仍然会清。

## 1. 尺寸锁：为什么钉死而不是比例锁

事实依据：

- 座舱美术在任意窗口尺寸下都**等比缩放**：根节点是 `SScaleBox` + `Stretch(EStretch::ScaleToFit)`，
  内含 `SBox(WidthOverride=1600, HeightOverride=900)`（`TestPlatformHoloHost.cpp:442-460`）。
  → 比例锁买不到任何画面收益，只能让窗口变大变小；而热区、截图取证都是按像素对到 1600×900 画布上的。
- 真正的拖动比例锁只能靠 `WM_SIZING`，即替换引擎窗口过程（`FWindowsApplication::MessageProc`）；
  引擎不提供该钩子，外部子类化会和引擎自己的消息处理抢同一个窗口过程。
- 引擎原生支持另一种钉法：`WM_GETMINMAXINFO` 读 Slate 的 `FWindowSizeLimits`
  （`Engine/Source/Runtime/ApplicationCore/Private/Windows/WindowsApplication.cpp:3026`），
  min==max 即钉死，**不需要子类化**。这条路径已经在用（`FTestPlatformModule::LockViewportWindow`）。

## 2. 钉死的补强：原本差在哪

只靠引擎的 min==max 钉不住，实测两个洞：

1. 引擎在 `WM_GETMINMAXINFO` 里只给 **max** 加系统边框（min 没加），窗口仍可被拖小一个边框
   （实测 TRACK_MIN=1600x900 / TRACK_MAX=1616x939，min≠max）。
2. 窗口带 `WS_MAXIMIZEBOX` 时可以最大化，而**最大化窗口不看 track size** → 「钉死」直接失效。

做法（`TestPlatformModule.cpp` 的 `HoloWindowLock::Freeze`）：只改窗口**样式**，
摘掉 `WS_THICKFRAME` 与 `WS_MAXIMIZEBOX`，再把客户区尺寸原样还回去（摘掉边框会把像素还给
客户区）。不碰窗口过程，不引入子类化。每帧检查一次样式，样式漂移就重新钉。

实测（`Saved/holo/holo-window.ps1` 向窗口发 `WM_GETMINMAXINFO` 回读 + `GetWindowLong`）：

| | 改之前 | 改之后 |
| --- | --- | --- |
| STYLE | 0x14CF0000 | 0x14CA0000 |
| WS_THICKFRAME | True | **False** |
| WS_MAXIMIZEBOX | True | **False** |
| CLIENT | 1600x900 | **1600x900**（未变） |
| IS_ZOOMED（发 SC_MAXIMIZE 后） | — | True，但 **client 仍是 1600x900**（尺寸没变） |

实机日志：`window size lock: took the sizing frame and the maximise button away (style 0x14CF0000 ->
0x14CA0000); the client stays 1600x900, the outer window 1616x939 -> 1616x939`，紧接引擎自己的
`window size lock: pinned ... to 1600x900 (min == max, DPI scale 1.00)`。

## 3. 闸门竞态：根因与修法

**根因**：旧规则是「error 来自 *点击前* 最后一次轮询到的会话 → 保留期望，否则清掉」。
这个参照物有两个洞：

- 点击时轮询还没回来 → `PreviewRequestSessionId` 是空的 → 旧规则走 else 分支 → **任何** error
  都清掉新请求的期望预览；
- 轮询落后于后端当前会话 → 参照物比真正被销毁的会话更旧 → 同样误清。

**修法**：error 只在「属于**这次请求自己创建的会话**」时才算这次请求的判决。

- `POST /sessions/preview_map` 在同一个请求里销毁旧会话、创建新会话，回执里带的就是**新会话的 id**
  （`sessions_api.py` → `manager.create(cfg)` → `session.preview_async()` → `self.status()`；
  `FTestPlatformApi::ParseStatus` 取 `"id"`）。这个 id 由 UI 通过新的回调
  `STestPlatformUI::OnPreviewSessionAck` 交给模块（`STestPlatformUI.cpp` 的 `PreviewMap` 回执里）。
- 判定改成：`PolledSessionId == PreviewSessionId` → 清掉期望（这次请求真的失败了）；
  **其余一律保留**（旧会话的迟到 error、别的会话的 error，都不是这次请求的判决）。
- 请求还在飞行中时（回执未到）`PreviewSessionId` 为空 → 同样保留。
- 兜底：期望带一个 300 s 的时效（与面板自己的「别永远停在加载中」同预算），
  迟迟不来的世界变化不会让期望一直挂着；`ClearExpectedPreview` / `ResetGateForNewSession`
  都把这个 id 和时间戳一起清掉。

## 4. 实机证据（改后）

复现条件（与旧日志同款）：后端留着一条上一轮遗留的 **error 会话**；座舱经由一个把
`/sessions/current` 回答压后 6 s、把 `/maps`+`/health` 压后 2 s 的代理连后端
（`Source/TestPlatform/Platform/tools/holo/delay-proxy.ps1`，测试工具，已入库），于是：
面板打开配置页并发出自己的预览请求的时刻，晚于模块发出的第一条轮询；那条轮询取到的
还是**旧会话**，却在其后才送到 —— 这正是旧竞态的时序。

整场演练由 `Source/TestPlatform/Platform/tools/holo/race-cycle.ps1` 自动完成
（造遗留 error 会话 → 起座舱 → 等竞态出现）；窗口探针是同目录的 `holo-window.ps1`。

新构建的日志（`Saved/holo/holo_run.log`）：

```
[01.45.14.675] window size lock: took the sizing frame and the maximise button away
                 (style 0x14CF0000 -> 0x14CA0000); the client stays 1600x900, the outer window 1616x939 -> 1616x939
[01.45.14.685] window size lock: pinned ... to 1600x900 (min == max, DPI scale 1.00)
[01.45.24.715] panel gate: keeping the expected preview Town10HD: the error is from session
                 20261207-094421-6577c3, which is not the session this request created () (B8)
[01.45.26.175] panel gate: the preview request created session 20261207-094526-cecbca
                 (state preview_loading); only an error of this session is a verdict on the request
[01.46.07.093] map /Game/Carla/Maps/Town10HD_Opt: config panel enabled
                 (backend preview load in a run that started on an entry map)
[01.46.31.278] load done: session 20261207-094526-cecbca state preview -> loaded;
                 completing the waiting click (map Town10HD)
```

即：**迟到的旧会话 error 被保留**（旧构建在这里会清掉），请求自己的会话 id 随后落位，
世界变化被认成「自己请求的预览」，**没有** `left the entry flow`，**没有** `test platform UI removed`。

### 4.1 最终二进制上补验的两件事

**（a）反向分支：请求自己的会话失败 → 期望照旧被清掉**（最终二进制，01.52.53 / 02.07.43 各一次）：

```
[02.07.39.556] panel gate: the preview request created session 20261207-100739-216d41
                 (state preview_loading); only an error of this session is a verdict on the request
[02.07.43.369] panel gate: dropping the expected preview Town10HD (the session reported an error);
                 only a live, requested preview keeps the panel armed
[02.07.43.394] load done: session 20261207-100739-216d41 state error -> failed
```

（该次故意让后端指向 2000 端口而不是座舱的 2020，加载必然失败。）

**（b）最大化 / 缩放三条路径都动不了尺寸**（最终二进制，探针回读）：

| 输入 | zoomed | 客户区 | 外框 |
| --- | --- | --- | --- |
| 初始 | False | 1600×900 | 1616×939 |
| 真实鼠标点击标题栏最大化按钮 (1496,15) | False | 1600×900 | 1616×939 |
| 真实鼠标双击标题栏 (700,15) | False | 1600×900 | 1616×939 |
| 程序化 `WM_SYSCOMMAND/SC_MAXIMIZE` | True | **1600×900** | **1616×939** |
| 程序化 `WM_SYSCOMMAND/SC_RESTORE` | False | 1600×900 | 1616×939 |

即：只有程序化那条会把 zoomed 标志置上，**窗口尺寸一个像素都没变**，用户的两条路径（按钮、
双击）则完全无效。
实机截图 `Saved/holo/race_final.png`：加载完 Town10HD 之后座舱仍完整在屏（3D 视口是 Town10HD 的
街区，状态行「已加载 Town10HD，点"进入 CARLA 世界"开始运行」，顶栏 SERVER 127.0.0.1:2020 同步模式）。

## 5. 对照：旧构建的同款现场

旧日志 `Saved/holo/holo_run-backup-2026.12.06-09.37.10.log`：

```
[09.31.48.687] panel gate: dropping the expected preview Town10HD (the session reported an error);
                 only a live, requested preview keeps the panel armed      <-- 期望被误清
[09.31.48.705] load ack: session 20261206-173148-edf306 is preview_loading, ...
[09.32.30.163] panel gate: left the entry flow: world changed L_HoloConfigUi -> Town10HD_Opt
                 without a panel-requested preview; the panel stays off for the rest of this run
[09.32.30.199] test platform UI removed: the world changed to Town10HD_Opt, which is not an
                 entry map ...                                                <-- 座舱被摘掉
```

同样的流程，旧构建把座舱摘掉了，新构建把它留住了。

## 6. 没有做的事 / 已知限制

- **没有提交**（用户未授权）。本轮改动仍在工作区：`Source/TestPlatform/Private/TestPlatformModule.cpp`、
  `Source/TestPlatform/Public/TestPlatformModule.h`、`Source/TestPlatform/Private/STestPlatformUI.cpp`、
  `Source/TestPlatform/Public/STestPlatformUI.h`、`Source/TestPlatform/Platform/tools/holo/README.md`。
- 引擎的 `WM_GETMINMAXINFO` 只给 max 加边框，所以 `TRACK_MIN(1600x900) ≠ TRACK_MAX(1616x939)`
  依旧存在；钉死靠的是「没有可拖的边框 + 没有最大化按钮」，不是 min==max 本身。
- 标题栏的**最大化按钮仍在**（`WS_MAXIMIZEBOX` 摘掉后它只是失效，不是消失）：实测点击、双击
  标题栏都不改变尺寸；程序化 `SC_MAXIMIZE` 会把 zoomed 标志置上，但尺寸一个像素没变。
- 键盘缩放（Win+Shift+方向键）这条路径因为没有 `WS_THICKFRAME` 而走不通，**未单独实测**。
- 验收用的三个脚本（`holo-window.ps1` / `delay-proxy.ps1` / `race-cycle.ps1`）已放进
  `Source/TestPlatform/Platform/tools/holo/`，属于测试工具，不参与运行时。
- 本项目仍没有 C++ 自动化测试基础设施，本次验收靠实机日志 + 窗口回读 + 截图。
- **竞态那一段日志（01:45 那一轮）来自「当前源码减去一行」的构建**： afterwards 又加了一行
  `ExpectedPreviewArmedAt = FPlatformTime::Seconds();`（回执到达时重置期望的时效起点，让它和
  面板自己的 300 s 预算同起点）。这一行只影响 300 s 时效从哪一刻开始算，**不参与 error 归属**
  （归属只看 `PolledSessionId == PreviewSessionId`）。最终二进制上已补验：反向分支（请求自己的
  会话失败 → 照旧清掉，见 4.1(a)）、尺寸钉死与三条最大化路径（见 4.1(b)）。
  竞态那一段没能用最终二进制再复现一次，原因见下：迟到的那条轮询必须正好落在「请求发出」到
  「请求自己的会话报错」之间的几秒窗口里，而后续几次演练里预览加载都快速失败（后端的 CARLA
  客户端当时还没连上座舱的 2020 端口），这个窗口被压掉了。
- 一次**与本轮改动无关**的引擎崩溃：座舱启动时 DDC IO 线程池断言
  `Assertion failed: RefCount.load(...) == 0 (Async/InheritedContext.cpp:130)`（01:50:52），
  发生在资源加载阶段、窗口钉死与闸门代码之前；同一台机器在本次工作之前也有同样的崩溃目录
  （`Saved/Crashes/`）。重试即正常启动。