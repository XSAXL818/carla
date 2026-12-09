# 发行版打包结果与性能对比

> 2026-11-29 实测。回答"发行版是否还这么卡"。

## 结论

**不卡了。** 发行版在同步模式 `fixed_delta=0.05`（请求 20 Hz）下实测 **64.6 Hz**，而编辑器 `-game` 模式只有 **15.95 Hz**——后者差一点就够不上 20 Hz 的实时要求。

内存从 **13–19 GB** 降到 **2.4 GB**。

## 实测数据

| 条件 | 发行版 | 编辑器 `-game` |
|---|---|---|
| 异步模式（不节流） | **75.2 FPS** | 未测同条件 |
| 同步模式 `delta=0.05`（请求 20 Hz） | **64.6 Hz** | **15.95 Hz** |
| 内存常驻 | **2.4 GB** | 13–19 GB |
| 进程 | `CarlaUnreal-Win64-Shipping.exe` | `UnrealEditor.exe` |

测量方法：`carla.Client` 连接后连续 `world.tick()` 200 次，用墙钟计时。异步模式用 `get_snapshot().frame` 差分测 10 秒。

## 重要前提（不要误读）

64.6 Hz 是**纯服务器**的数字：
- 没有客户端渲染 3D 俯瞰画面
- 没有面板
- 没有传感器（相机/激光雷达/IMU）

实际使用时会掉一些。但基础盘从 15.95 Hz 提升到 64.6 Hz，**余量充足**——即使加面板和传感器，仍有很大概率维持在 20 Hz 以上。

## 包内容

| 项 | 值 |
|---|---|
| 路径 | `Build/Package/Carla-1.0-Win64-Shipping/` |
| 大小 | 7.09 GB（126 个文件） |
| 压缩包 | `Carla-1.0-Win64-Shipping.zip` 6.59 GB |
| cook 范围 | **仅 Town10HD_Opt**（另含自动带入的 `L_TestPlatformEntry`） |
| 可用地图 | `['L_TestPlatformEntry', 'Town10HD_Opt']` |
| spawn points | 155（Town10HD_Opt） |
| VERSION | Carla / Content 均为 `f16bd96f8`；**UnrealEngine hash 为空**（CARLA 打包脚本未记录，非本次造成） |

## 打包过程记录（三次尝试）

| 次 | 结果 | 中断原因 |
|---|---|---|
| 1 | 失败 | 直接调 `cmake --build` 时 **MSVC 环境未初始化**，`INCLUDE` 为空 → `fatal error C1083: 无法打开包括文件 stddef.h/math.h/io.h` |
| 2 | 中断 | **Kernel-Power 41 异常关机**（10:24），cook 到 91% |
| 3 | 中断 | **再次 Kernel-Power 41**（11:12），cook 到 5086/5090（99.92%） |
| 4 | **成功** | cook 5090/5090 + stage + archive + zip，`cmake exit: 0` |

### 两条必须记住的经验

1. **从命令行打包必须先 `call vcvars64.bat`**。`cmake --build` 本身不加载 MSVC 环境，`INCLUDE` 为空会导致找不到标准库头文件。正确姿势：
   ```bat
   call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
   cmake --build <BuildDir> --target carla-unreal-package-shipping
   ```

2. **异常关机会让 cook 缓存失效**。日志里会出现：
   ```
   LogCook: Cook invalidated for platform Windows because the previous AssetRegistry is not available.
   ```
   此时会**从 0 重新 cook 全部 5090 个包**（约 45–60 分钟），无法断点续跑。本机在 10:24 和 11:12 两次 `Kernel-Power 41` 异常掉电（电池 97%、睡眠策略为"从不"，疑似电源功率或散热问题），导致前两次都白跑。

## 正确的打包命令

```powershell
# 1. 确认 cook 范围（Config/DefaultGame.ini 的 +MapsToCook）
#    当前只有：/Game/Carla/Maps/Town10HD_Opt

# 2. 确认没有编辑器/后端在跑
Get-Process -Name UnrealEditor,UnrealEditor-Cmd,python -EA SilentlyContinue

# 3. 加载 MSVC 环境后打包
$bat = @"
@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake --build "G:\Epic\UEProject\CarlaUE5\carla\Build" --target carla-unreal-package-shipping
"@
$bat | Set-Content "$env:TEMP\pkg.bat" -Encoding ASCII
cmd /c "$env:TEMP\pkg.bat"

# 4. 产物在 Build/Package/Carla-<version>-Win64-Shipping/
```

**注意**：CMake 缓存里记录的 cmake 是 VS2022 版本（`C:\Program Files\Microsoft Visual Studio\2022\Community\...\CMake\bin\cmake.exe`），不是 PATH 上的 `C:\SoftWare\CMake`（4.5.0-rc2）。用错版本可能触发重新 configure。

## 已知的打包警告（不影响运行）

- `error X4510: maximum ps_5_0 sampler register index (16) exceeded` × 23 —— SM5 降级路径的着色器警告，SM6 下正常
- `Mount point remove failed` —— FPackageName 卸载挂载点时的清理日志，无害
- `Invalid duplicate copies of ExternalActor` —— OFPA 挂载补丁的预期副作用

## 下一步（如果要全量包）

当前只 cook 了 Town10HD_Opt。要出九张图的完整包（当时的 cook 口径；当前面板只服务 `Town01`、`Town10HD` 两张）：

1. 恢复 `Config/DefaultGame.ini` 的完整 cook 列表（文件里已注释保留）
2. 重跑打包，预计 **3–5 小时**
3. 由于本机有异常关机风险，建议挑一个不会被打断的时段
