# 发行版打包计划

> 目标：回答"发行版是否还这么卡"，并产出可分发的 CARLA 服务器包。
> 状态：**已排期，待执行**（2026-11-29 用户确认）

## 为什么要打包

当前所有真机验证都跑在**编辑器二进制的 `-game` 模式**上，代价是：
- 常驻约 13 GB（全套编辑器代码在内存里）
- 默认画质 15–16 FPS
- 仿真时钟只有 0.14–0.8× 实时

发行版（cooked + shipping）能去掉编辑器开销和运行时着色器编译，但**地图几何/材质/物理的负载不会消失**。要准确回答"发行版还卡不卡"，只能真打一个包测。

## ⚠️ 重要更正：技能文档里的脚本路径不适用

`Skills/ue58/package-carla-ue58/SKILL.md` 里的 `bash scripts/package.sh build`、`bash scripts/build.sh configure`、`bash scripts/package.sh scope|inspect` **在本仓库不存在**——它们属于 `Util/BuildTools`（UE4 时代的 Makefile 体系），而这棵树里**没有 `Util/BuildTools`**（已实测确认）。技能文档自己也写明了这一点：

> There is no Makefile and no Util/BuildTools in this tree, so every UE4 `make` recipe is invalid here.

**本仓库只能用 CMake 目标**：

```powershell
cmake --build Build --target package              # = package-shipping
cmake --build Build --target package-development
cmake --build Build --target package-debug
cmake --build Build --target package-test
```

对应的 `inspect` / `scope` 检查也要自己用文件系统手段做（比对 pak/ucas/utoc 时间戳、检查 `Config/PostProcess` 是否 stage），没有现成脚本可调。

## 已核实的事实

| 项 | 值 |
|---|---|
| 打包目标 | `package` / `package-shipping` 等，定义于 `Unreal/CMakeLists.txt`（`add_carla_ue_package_target`） |
| 底层 | UAT `BuildCookRun` + `-pak -iostore`，输出 IoStore 容器（`.ucas` + `.utoc`）+ `.pak` |
| 当前 cook 范围 | `DefaultGame.ini` 里 11 张图：Town01–07_Opt、Town10HD_Opt、Town_C、OpenDriveMap、EmptyMap |
| `CARLA_MAPS_TO_COOK` | CMake 缓存里为空 → UAT 回落到 `DefaultGame.ini` 的列表 |
| 磁盘 | **C: 260 GB 可用**（打包输出在 `Build/Package`，属 C 盘）；**G: 仅 28 GB**（引擎所在盘） |
| 技能文档 | `Skills/ue58/package-carla-ue58`：**Linux 端到端验证过；Windows 路径仅从代码推断，未实测** |
| 预计耗时 | 技能文档实测 1 张图 35 分钟 / 7.4 GB；11 张图预计 3–5 小时 |
| 已知内容缺陷 | Town15 永远 cook 不了（573 个 LoadError），已排除 |

## 分两步执行

### 第一步：最小可行包（先验证链路）

cook 范围收窄到 **Town10HD_Opt + OpenDriveMap + EmptyMap**：

- `OpenDriveMap` 必须留：它是 `client.generate_opendrive_world()` 的宿主关卡，排除后该调用会抛 `std::exception`
- `EmptyMap` 留作空场景兜底
- 预计 **40–60 分钟**，输出约 3–4 GB

通过标准：
1. `Result: Succeeded`（不能只看退出码）
2. `Build/Package/` 下有 `Carla-<version>-Windows-Shipping/` 且含 `CarlaUnreal.exe`
3. 运行包里的服务器，`carla.Client` 能连上、`get_available_maps()` 返回 Town10HD_Opt
4. **测帧率**：同样画质参数下与 `-game` 模式对比，给出数字

### 第二步：全量包（仅在第一歩通过后）

恢复 11 张图的 cook 范围，重跑。约 3–5 小时。

## 执行前必须确认的事

1. **没有编辑器在跑**（UAT 需要文件锁）
2. **后端已停止**（避免占用端口和文件）
3. `Build/Package/` 若存在旧包，先删（`RemoveUnrealPackageExtraFiles.cmake` 明说归档不清理旧文件，旧 `.ucas` 会污染新包）

## 已知会踩的坑（来自技能文档）

| 症状 | 原因 | 处理 |
|---|---|---|
| `Failure - 573 error(s)` `ExitCode=25` | Town15 在 cook 范围里 | 排除 Town15（我们已排除） |
| 包能 build 但没地图 | `CARLA_MAPS_TO_COOK` 写成文件系统路径或用了 `;` 分隔 | 必须用 `+` 分隔的 `/Game/...` 形式 |
| `BUILD SUCCESSFUL` 但服务器启动崩溃 | 打包时覆盖了运行中的服务器 → `.ucas` 陈旧不一致 | 打包前停服务；`package.sh inspect` 比对时间戳 |
| 大图加载空白/黑屏 | 缺 post-process profile（`Config/PostProcess` 未 stage）或 OFPA 挂载补丁缺失 | 区分方法：曝光问题下红绿灯和标志仍正常绘制 |
| 切换地图失效 / `get_available_maps()` 为空 | 树太旧（`da94ed2b7` 之前用 `FindFilesRecursive` 看不到 pak 内文件） | 需较新的 ue58-dev |

## 产出物位置

```
Build/Package/Carla-<version>-Windows-Shipping/
  CarlaUnreal.exe + 启动脚本
  CarlaUnreal/Content/Paks/   （pakchunk0-Windows.{pak,ucas,utoc} + global.{ucas,utoc}）
  PythonAPI/                  （含 wheel）
  VERSION                     （carla / content / engine 三个 git hash）
+ 同名 .tar.gz 归档
```

`VERSION` 里的三个 hash 值得记录——它回答"这个包到底由哪些提交构建"。
