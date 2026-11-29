# 在另一台电脑上从零搭起来

本文档写给「在一台新 Windows 机器上 clone 仓库，然后把它跑起来」的情况。按顺序做，每一步都有验证命令。

三条硬事实先讲清楚，避免误判：

1. **CARLA 的 UE 5.8 fork 不在 git 里。** Epic 官方启动器装的 UE 5.8 **不能替代**——CARLA fork 带定制插件。必须从原机器整目录拷贝，或按 CARLA 官方 `build-carla-ue58` 流程自行构建。
2. **`Content/Carla`（约 51 GB）不在 git 里。** `Unreal/CarlaUnreal/.gitignore` 排除了 `/Content/Carla/`。必须从原机器或 CARLA 资源源拷贝；任何脚本都不会替你下载。
3. **构建产物（`Build/`、`Intermediate/`、`Binaries/`）不在 git 里。** 跨机器无效，必须在目标机器重新生成。

clone 只拿到代码。下面补齐引擎、Python 环境、Content，然后用一个配置文件把所有路径定下来。

---

## 0. 什么在 git 里、什么不在

| 内容 | 在 git 里？ | 说明 |
|---|---|---|
| `Source/`、`Plugins/*/Source` | ✅ | 含 TestPlatform 模块全部代码 |
| 后端 Python（`Platform/backend`） | ✅ | 含 `requirements.txt`、`environment.yml` |
| 工具脚本（`Platform/tools`） | ✅ | 含 `setup.ps1`、共享解析器、终端片段模板 |
| 入口关卡 `Content/TestPlatform/` | ✅ | 唯一入库的 Content |
| **`Content/Carla/`（约 51 GB）** | ❌ | `Unreal/CarlaUnreal/.gitignore` 排除 |
| **CARLA UE 5.8 fork（几十 GB）** | ❌ | 独立安装 |
| **`Build/`、`Intermediate/`、`Binaries/`** | ❌ | 跨机器无效，必须重生成 |
| `platform.config.json` | ❌ | 按机器生成，`.gitignore` 排除；模板 `platform.config.example.json` 入库 |

---

## 1. 前置软件

| 软件 | 版本 | 验证命令 |
|---|---|---|
| Windows | 10/11 x64 | `[Environment]::OSVersion` |
| Git | 任意近期版本 | `git --version` |
| PowerShell | **7.x**（不是 5.1） | `pwsh --version` |
| Miniconda / Anaconda | 任意近期版本 | `conda --version` |
| Visual Studio 2022 | 含「使用 C++ 的游戏开发」工作负载 | `& "${env:ProgramFiles}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property displayName` |

> `launch.ps1` 和所有工具脚本都用 `#requires -Version 7.0`。Windows 自带的 `powershell.exe`（5.1）不够，必须装 PowerShell 7（`pwsh.exe`）。

---

## 2. clone 代码

```powershell
git clone -b dev <仓库地址> D:\carla
Set-Location D:\carla
git log --oneline -3
```

**验证**：`git status` 干净，且 `PythonAPI\`、`Unreal\`、`platform.config.example.json` 都在当前目录。

> 分支必须是 **`dev`**。默认分支里没有测试平台代码。

---

## 3. 安装 CARLA 定制的 UE 5.8 fork

两条路，任选：

- **整目录拷贝**：把原机器的引擎目录（例如 `D:\Epic\UE_5.8_Carla`）复制过来。
- **自行构建**：按 CARLA 官方 `build-carla-ue58` 流程构建。

**验证**：

```powershell
Test-Path D:\Epic\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe   # 必须 True
```

### 让工具找到这个引擎

优先级：`-EnginePath` > `TESTPLATFORM_UE_ENGINE` > `platform.config.json` 的 `enginePath` > `.uproject` 的 `EngineAssociation` 到注册表的映射 > 常见安装目录。

最省事的做法是让注册表认识它（`EngineAssociation` 的 GUID 写在 `.uproject` 里）：

```powershell
$assoc = (Get-Content D:\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject -Raw | ConvertFrom-Json).EngineAssociation
New-Item -Path 'HKCU:\SOFTWARE\Epic Games\Unreal Engine\Builds' -Force | Out-Null
Set-ItemProperty -Path 'HKCU:\SOFTWARE\Epic Games\Unreal Engine\Builds' -Name $assoc -Value 'D:\Epic\UE_5.8_Carla'
```

也可以先跳过这一步，稍后在 `setup.ps1` 里用 `-EnginePath` 显式指定。`setup.ps1` 会把结果写进 `platform.config.json`，之后所有脚本都读它。

> `CARLA_UNREAL_ENGINE_PATH` / `UE_ROOT` 是 CMake 的变量，可能指向**未构建的引擎源码树**。工具把这两个变量只当作「可用就采用」的提示：里面没有 `UnrealEditor.exe` 就跳过并继续用注册表发现，不会让一个跑不了的源码路径挡住启动。

---

## 4. Python 环境与 CARLA 客户端

### 4.1 创建 conda 环境

```powershell
conda env create -f D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\environment.yml
conda activate carla-testplatform
```

`environment.yml` 钉了 python 3.10 和后端依赖（与 `requirements.txt` 一致）。如果只想要依赖：

```powershell
python -m pip install -r D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\requirements.txt
```

### 4.2 构建并安装 CARLA 客户端

`carla` **不是** PyPI 包，也不是 conda 包。它是本地 editable 安装，由 CMake 目标 `carla-python-api-install` 构建。`PythonAPI/carla/pyproject.toml` 不在版本库里，是 CMake configure 时从 `.in` 模板生成的，所以必须先 configure：

```powershell
Set-Location D:\carla
cmake --preset Release
cmake --build Build\Release --target carla-python-api-install
```

**验证**（必须打印 `1.x`）：

```powershell
python -c "import importlib.metadata as m; print(m.version('carla'))"
```

> `carla` 模块没有 `__version__`，用 `importlib.metadata`。**0.10 客户端连 1.0 服务端会静默失败**：连接成功，之后在运行时死掉。`setup.ps1` 会检查主版本号。

### 4.3 导航算法

`BehaviorAgent` / `BasicAgent` 不在安装出来的 `carla` 模块里，后端直接从 `CARLA_ROOT\PythonAPI\carla` 读取。`setup.ps1` 会检查这个目录；`carlaRoot` 默认就是仓库根。

---

## 5. 取得 `Content/Carla`（约 51 GB）

从原机器或 CARLA 资源源把整个目录复制到：

```
D:\carla\Unreal\CarlaUnreal\Content\Carla\
```

必需子目录：

| 子目录 | 体量 | 必需？ |
|---|---|---|
| `Static/` | ~34 GB | **必需**——建筑/道路/车辆网格 |
| `Maps/` | ~11 GB | **必需**——Town10HD 等 |
| `__ExternalActors__/` | ~4 GB | **必需**——World Partition 外部 Actor |
| `Blueprints/` | ~75 MB | **必需**——`CarlaGameMode` 在这 |
| `OpenDrive/`、`road_xodr/`、`Config/` | 很小 | **必需** |
| `HDMaps/`、`HoudiniEngine/`、`Animations/` | 1–2 GB | 可选 |

**验证**：

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Blueprints                       # True
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Maps\Town10HD_Opt.umap           # True
```

缺了这两个，`setup.ps1` 会清晰报 FAIL，并说明 Content 不在 git 里、脚本不会下载。

---

## 6. 跑 `setup.ps1`（医生 + 引导）

先只读检查：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\setup.ps1 -Check
```

它会逐个检查并打印 PASS/FAIL；FAIL 行下面给出确切的修复命令。**全部 PASS 时退出码为 0**，且 `-Check` 不写任何文件。

然后生成配置：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\setup.ps1
```

它在仓库根写入 `platform.config.json`（已 gitignore），内容是本机检测到的值：

```json
{
  "enginePath": "D:/Epic/UE_5.8_Carla",
  "condaRoot": "C:/Users/you/Miniconda3",
  "condaEnv": "carla-testplatform",
  "pythonExe": "C:/Users/you/Miniconda3/envs/carla-testplatform/python.exe",
  "carlaRoot": "D:/carla",
  "contentDir": "D:/carla/Unreal/CarlaUnreal/Content",
  "backendPort": 8765,
  "carlaRpcPort": 2000
}
```

检测不到的东西可以直接传给 `setup.ps1`，或用任意方式手写这个文件：

```powershell
pwsh -NoProfile -File ...\setup.ps1 -Force -EnginePath D:\Epic\UE_5.8_Carla -CondaEnv carla-testplatform
```

`platform.config.example.json` 用 `_` 开头的键解释了每个字段和检测顺序。

### 解析优先级（所有脚本一致）

| 层 | 例子 |
|---|---|
| 1. 命令行参数 | `-EnginePath`、`-Python`、`-Port` |
| 2. 环境变量 | `TESTPLATFORM_UE_ENGINE`、`TESTPLATFORM_CONDA_ROOT`、`TESTPLATFORM_CONDA_ENV`、`TESTPLATFORM_PYTHON`、`CARLA_ROOT` |
| 3. `platform.config.json` | 仓库根，已 gitignore |
| 4. 发现 | 仓库布局、`.uproject` → 注册表、`conda info --base`、`%USERPROFILE%\.conda\environments.txt`、PATH |
| 5. 内置兜底 | 仅仓库布局派生值（不含任何机器路径）；解释器最终退回 PATH 时会告警 |

**重要**：某一层给了值但路径不存在时，脚本会**报出那个路径和来源并失败**，不会悄悄换成另一个能用的路径。配置里的 typo 必须响，而不是跑在别的东西上。

---

## 7. 构建 UE 工程

先删掉从别的机器带来的中间产物（它们会写死原机器的绝对路径）：

```powershell
Set-Location D:\carla
Remove-Item -Recurse -Force Build -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force Unreal\CarlaUnreal\Intermediate -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force Unreal\CarlaUnreal\Binaries -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force Unreal\CarlaUnreal\Saved -ErrorAction SilentlyContinue
Get-ChildItem Unreal\CarlaUnreal\Plugins -Directory | ForEach-Object {
  Remove-Item -Recurse -Force "$($_.FullName)\Intermediate" -ErrorAction SilentlyContinue
  Remove-Item -Recurse -Force "$($_.FullName)\Binaries" -ErrorAction SilentlyContinue
}
```

然后（`<engine>` 换成第 3 步的引擎目录）：

```powershell
& "<engine>\Engine\Build\BatchFiles\Build.bat" CarlaUnrealEditor Win64 Development `
    -Project="D:\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" `
    -WaitMutex -MaxParallelActions=6
```

**验证**：输出尾部是 `Result: Succeeded`，且：

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Binaries\Win64\UnrealEditor-TestPlatform.dll   # True
```

> 不删 `Intermediate` 常常编译失败，而且报错会指向原机器的绝对路径，很难看懂。

---

## 8. 跑起来

先确认解析结果（不启动任何东西）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor -Check
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1 -Check
```

两个 `RESOLVED` 行应指向第 6 步写入的引擎和解释器。

启动后端 + 编辑器（低画质）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor
```

或者只起后端：

```powershell
pwsh -NoProfile -File ...\run-platform.ps1 -NoClient
# 停止：pwsh -NoProfile -File ...\run-platform.ps1 -Stop
```

**成功标志**：配置面板出现 → 顶栏 `已连接` → 中间显示 Town10HD 俯瞰 → 地图列表有 9 张。

UE 面板也会自动拉起后端：它把解析结果写到 `Unreal\CarlaUnreal\Saved\TestPlatform\backend.json`，再调用同一个 `launch.ps1`。所以「终端入口」和「面板入口」共用一条启动路径。

---

## 9. 常见故障对照

| 现象 | 原因 / 修复 |
|---|---|
| 双击 `.uproject` 提示 Missing Plugin | 用的是 Epic 官方 UE 5.8，不是 CARLA fork。装 fork，并用第 3 步注册表/`enginePath` 指向它 |
| `setup.ps1` 报 `engine hint skipped: CARLA_UNREAL_ENGINE_PATH ...` | 这个 CMake 变量指向未构建的引擎源码树。设置 `enginePath` 或 `TESTPLATFORM_UE_ENGINE`，或让它指向真正的引擎根 |
| `缺少编辑器二进制：Z:\...`（配置里的路径） | `platform.config.json` 的 `enginePath` 写错了。脚本会命名这个路径和来源，不会回退到别的引擎 |
| 编译失败，报找不到 `Definitions.def` | 没先 `cmake --preset Release`，`Build/CMakeCache.txt` 不存在 |
| 编译失败且报原机器的绝对路径 | 没删 `Intermediate`/`Binaries`，见第 7 步 |
| 编辑器起来但地图是空的 | `Content/Carla` 拷漏了 `__ExternalActors__` 或 `Static` |
| 面板不出现 | 当前地图不是入口关卡；或 `Config/DefaultEngine.ini` 的 `GameDefaultMap` 没指向 `L_TestPlatformEntry` |
| 面板显示「配置后端未运行」 | 后端没起，或 `backendPort` 与 `-TestPlatformBackend=` 不一致（默认 8765） |
| `import carla` 失败 | 没跑 `carla-python-api-install`，或 `pythonExe`/`condaEnv` 指错 |
| `setup.ps1` 报 `carla 0.10.x, not 1.x` | 指到了旧环境（例如 `carla10`）。0.10 客户端连 1.0 服务端会静默失败；改成含 1.0 客户端的环境 |
| `setup.ps1` 报 `backend deps` FAIL | `python -m pip install -r ...\Platform\backend\requirements.txt` |
| `setup.ps1` 报 `content missing` | `Content/Carla` 不在 git 里，见第 5 步 |
| UE 日志里 `pythonExe unresolved in the client` | 没有任何层提供解释器。跑 `setup.ps1` 生成 `platform.config.json`，或设置 `pythonExe`/`condaEnv` |
| `platform.config.json is not valid JSON` | 修 JSON，或删掉让 `setup.ps1` 重新生成 |
| 改了 `platform.config.json` 但 UE 面板仍用旧值 | 面板运行时写的 `Saved/TestPlatform/backend.json` 优先于它。删掉那个 runtime 文件或通过面板改 |
