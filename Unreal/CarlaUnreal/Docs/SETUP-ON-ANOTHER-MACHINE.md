# 在另一台电脑上从零搭起来

本文档写给「在一台新 Windows 机器上 clone 仓库，然后把它跑起来」的情况。按顺序做，每一步都有验证命令。

四条硬事实先讲清楚，避免误判：

1. **CARLA 的 UE 5.8 fork 不在 git 里。** Epic 官方启动器装的 UE 5.8 **不能替代**——CARLA fork 带定制插件。必须从原机器整目录拷贝，或按 CARLA 官方 `build-carla-ue58` 流程自行构建。
2. **`Content/Carla`（约 51 GB）不在 git 里。** `Unreal/CarlaUnreal/.gitignore` 排除了 `/Content/Carla/`。必须从原机器或 CARLA 资源源拷贝；任何脚本都不会替你下载。**它必须在 configure 之前就位**，否则 configure 直接失败。
3. **构建产物（`Build/`、`Intermediate/`、`Binaries/`）不在 git 里。** 跨机器无效，必须在目标机器重新生成。
4. **插件构建输入 `Definitions.def` / `Includes.def` / `Libraries.def` / `Options.def` 不在 git 里。** 它们被 `Plugins/Carla/.gitignore` 排除，**由 CMake 生成**（本文第 6 步）。不生成它们，`Build.bat` 会在 `Carla.Build.cs:50` 读取 `Definitions.def` 时直接失败。

## 捷径：已经有 CARLA UE5 环境

如果这台机器**已经装好 CARLA 的 UE 5.8 fork、VS/CMake/Ninja，并且已经有一份 `Content/Carla`**（例如以前构建过另一个 CARLA UE5 工程），这份新 clone 只需要做 **第 2、6、7、8、9 步**：

- 第 1 步（工具）、第 3 步（引擎）、第 5 步（conda 环境）复用现有安装；
- 第 4 步**不要复制 51 GB**，用目录联接把已有 `Content/Carla` 挂进来：

  ```cmd
  mklink /J "D:\carla\Unreal\CarlaUnreal\Content\Carla" "D:\old-carla\Unreal\CarlaUnreal\Content\Carla"
  ```

  目标必须已存在，本 clone 的 `Content\Carla` 必须尚不存在（被 gitignore，新 clone 里本来就没有）。
  验证：`(Get-Item D:\carla\Unreal\CarlaUnreal\Content\Carla).LinkType` → `Junction`。

- 第 6 步**必做**：四个 `.def`、`carla-server.lib`、`Libraries.def` 里的库都按**本 clone 的绝对路径**生成，不能从旧 clone 复制。
- 第 7、8、9 步必做：`platform.config.json`、`Intermediate/`、`Binaries/` 都是按机器/clone 生成的。

clone 只拿到代码。下面补齐引擎、Python 环境、Content，用 CMake 生成插件构建输入，再用一个配置文件把所有路径定下来。

---

## 0. 什么在 git 里、什么不在

| 内容 | 在 git 里？ | 说明 |
|---|---|---|
| `Source/`、`Plugins/*/Source` | ✅ | 含 TestPlatform 模块全部代码 |
| 后端 Python（`Platform/backend`） | ✅ | 含 `requirements.txt`、`environment.yml` |
| 工具脚本（`Platform/tools`） | ✅ | 含 `setup.ps1`、共享解析器、终端片段模板 |
| 入口关卡 `Content/TestPlatform/` | ✅ | 唯一入库的 Content |
| **`Content/Carla/`（约 51 GB）** | ❌ | `Unreal/CarlaUnreal/.gitignore` 排除；configure 前必须就位 |
| **CARLA UE 5.8 fork（几十 GB）** | ❌ | 独立安装 |
| **`Build/`、`Intermediate/`、`Binaries/`** | ❌ | 跨机器无效，必须重生成 |
| **`Plugins/Carla/*.def`（四个构建输入）** | ❌ | `Plugins/Carla/.gitignore` 排除；**由第 6 步 CMake 生成** |
| `platform.config.json` | ❌ | 按机器生成，`.gitignore` 排除；模板 `platform.config.example.json` 入库 |

---

## 1. 前置软件

| 软件 | 版本 | 验证命令 |
|---|---|---|
| Windows | 10/11 x64 | `[Environment]::OSVersion` |
| Git | 任意近期版本 | `git --version` |
| PowerShell | **7.x**（不是 5.1） | `pwsh --version` |
| Miniconda / Anaconda | 任意近期版本 | `conda --version` |
| Visual Studio 2022 | 含「使用 C++ 的游戏开发」工作负载 | `& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property displayName` |
| **CMake** | **≥ 3.27.2**（`CMakePresets.json` 的 `cmakeMinimumRequired`） | `cmake --version` |
| **Ninja** | 任意近期版本 | `ninja --version` |

> `launch.ps1` 和所有工具脚本都用 `#requires -Version 7.0`。Windows 自带的 `powershell.exe`（5.1）不够，必须装 PowerShell 7（`pwsh.exe`）。
>
> 本项目的 CMake 配置用 **Ninja** 生成器（`CMakePresets.json` 里 `"generator": "Ninja"`），所以除 CMake 外还需 Ninja。
> **CMake 只从 `PATH` 解析 Ninja**（或使用显式 `CMAKE_MAKE_PROGRAM`）。VS 2022 的「C++ CMake 工具」组件会把
> `ninja.exe` 放在 `…\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe`，但**不会把这个目录加入普通 PowerShell 的 `PATH`**，
> 所以装了 VS 组件仍可能 `cmake --preset Release` 失败。二选一：第 6 步在 **「Developer PowerShell for VS」** 里执行，
> 或先把该目录加进 `PATH`（第 6 步给了命令）。也可独立安装（`winget install Ninja-build.Ninja` / `pip install ninja`）并确保在 `PATH`。
> `setup.ps1` 对「在 VS 目录里但不在 `PATH`」的 Ninja 报 **WARN** 并打印 `PATH` 命令。
>
> **`conda` 也可能不在 `PATH`**：用「Anaconda Prompt (Miniconda3)」执行第 5/6 步，或把 `<Miniconda>\condabin` 加进 `PATH`；`setup.ps1` 会对此给 WARN。
>
> **首次 configure 需要联网**：`CMake/Dependencies.cmake` 在 configure 时用 FetchContent 从 GitHub（Boost、rpclib、Recast 等）与 sqlite.org 下载依赖源码。首次 configure 必须能访问外网。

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

### 3.1 让 CMake 找到引擎：`CARLA_UNREAL_ENGINE_PATH`

CMake 通过 `CARLA_UNREAL_ENGINE_PATH` 决定要不要构建 `Unreal/` 子目录。**不设它，`BUILD_CARLA_UNREAL` 默认 OFF，整个 `Unreal/` 被跳过，第 6 步的四个 `.def` 永远不会生成**——这是干净机器编译失败的头号原因。

```powershell
# 当前会话设置（每次 configure 前都要在同一个 shell 里设）
$env:CARLA_UNREAL_ENGINE_PATH = 'D:\Epic\UE_5.8_Carla'

# 或设为用户级持久变量，之后新开的终端都带它
setx CARLA_UNREAL_ENGINE_PATH "D:\Epic\UE_5.8_Carla"
```

`CMake/Options.cmake:156-168` 优先读这个环境变量；`181-191` 用它是否存在来给 `BUILD_CARLA_UNREAL` 定默认值；`CMakeLists.txt:109-110` 只在 `BUILD_CARLA_UNREAL` 为 ON 时 `add_subdirectory(Unreal)`。

> 也可以不设环境变量，在 configure 时显式传 `-DCARLA_UNREAL_ENGINE_PATH="D:\Epic\UE_5.8_Carla"`（见第 6 步）。
>
> **注意 `BUILD_CARLA_UNREAL` 是 CMake `option()`，缓存值一旦定了不会被环境变量改变。** 如果你之前已经 configure 过（缓存里是 `OFF`），只设环境变量再 `cmake --preset Release` 不生效；必须要么显式 `-DBUILD_CARLA_UNREAL=ON`，要么删掉 `Build\Release` 重来。

### 3.2 让工具脚本找到引擎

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

## 4. 取得 `Content/Carla`（约 51 GB）

**必须在第 6 步 configure 之前就位**：`Unreal/CMakeLists.txt:54-56` 在 `Content/Carla` 不存在时直接 `carla_error("Missing CARLA content.")`，configure 会失败。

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

> **本机已有 `Content/Carla`**：不要复制 51 GB，按上方「捷径」用 `mklink /J` 把它以目录联接挂到本 clone 的 `Content\Carla`。

**验证**：

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Blueprints                       # True
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Maps\Town10HD_Opt.umap           # True
```

缺了这两个，`setup.ps1` 会清晰报 FAIL，并说明 Content 不在 git 里、脚本不会下载。

---

## 5. Python 环境与 CARLA 客户端依赖

### 5.1 创建 conda 环境

```powershell
conda env create -f D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\environment.yml
conda activate carla-testplatform
```

`environment.yml` 钉了 python 3.10 和后端依赖（与 `requirements.txt` 一致）。如果只想要依赖：

```powershell
python -m pip install -r D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\requirements.txt
```

### 5.2 `carla` 客户端由第 6 步构建

`carla` **不是** PyPI 包，也不是 conda 包。它是本地 editable 安装，由 CMake 目标 `carla-python-api-install` 构建（第 6 步）。`PythonAPI/carla/pyproject.toml` 不在版本库里，是 CMake configure 时从 `.in` 模板生成的，所以必须先 configure 再安装。

### 5.3 导航算法

`BehaviorAgent` / `BasicAgent` 不在安装出来的 `carla` 模块里，后端直接从 `CARLA_ROOT\PythonAPI\carla` 读取。`setup.ps1` 会检查这个目录；`carlaRoot` 默认就是仓库根。

---

## 6. CMake configure 并生成插件构建输入（关键步骤，别跳过）

`Plugins/Carla` 编译时读四个构建输入 `Definitions.def` / `Includes.def` / `Libraries.def` / `Options.def`。它们不在 git 里，唯一生产者就是本节命令。不跑它们，第 8 步 `Build.bat` 会在 `Carla.Build.cs:50` 读取 `Definitions.def` 时直接失败。

本节前提（缺一不可）：
- 已 `conda activate carla-testplatform`（configure 要找到 Python）；
- `Content/Carla` 已就位（第 4 步）；
- `CARLA_UNREAL_ENGINE_PATH` 指向引擎根（第 3.1 步）；
- **当前 shell 能解析到 Ninja**（CMake 只从 `PATH` 找，见第 1 步）。

不在「Developer PowerShell for VS」里时，先执行下面这段把 VS 自带的 Ninja 加进 `PATH`
（否则 `cmake --preset Release` 报 `unable to find a build program corresponding to "Ninja"`）：

```powershell
$ninja = @(
  Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe" -ErrorAction SilentlyContinue
  Get-ChildItem    "${env:ProgramFiles}\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe" -ErrorAction SilentlyContinue
) | Select-Object -First 1
$env:PATH = "$($ninja.DirectoryName);$env:PATH"
ninja --version    # 必须打印版本
```

然后执行本节命令：

```powershell
conda activate carla-testplatform
Set-Location D:\carla
$env:CARLA_UNREAL_ENGINE_PATH = 'D:\Epic\UE_5.8_Carla'   # 见 3.1；也可用 setx 持久化

cmake --preset Release
```

首次 configure 会联网拉依赖（见第 1 步）。configure 成功后：

```powershell
cmake --build Build\Release --target carla-unreal-configure carla-unreal-stage-libraries
cmake --build Build\Release --target carla-python-api-install
```

各条命令的产出：

| 命令 | 产出 |
|---|---|
| `cmake --preset Release` | 在 `Build\Release\Unreal\` 生成四个 `.def`（`file(GENERATE)`），配置整个构建图 |
| `carla-unreal-configure` | 把四个 `.def` 以**符号链接**放进 `Unreal\CarlaUnreal\Plugins\Carla\`（及 `CarlaTools`），指向 `Build\Release\Unreal\*.def` |
| `carla-unreal-stage-libraries` | 构建 `carla-server` / `rpc`，把 `carla-server.lib`、`rpc.lib` 复制进 `Unreal\CarlaUnreal\Plugins\Carla\Binaries\Win64\` |
| `carla-python-api-install` | 构建并把 `carla` 客户端 pip 安装进当前 conda 环境 |

> **DLSS SDK（configure 阶段）**：`CMake/DLSS.cmake` 会解析 NVIDIA DLSS SDK 并注入所有 UE 构建命令的环境。
> 顺序：`CARLA_DLSS_SDK_PATH`（或环境变量 `DLSS_SDK`）→ `%USERPROFILE%\SDKs\DLSS` →
> 从 `https://github.com/NVIDIA/DLSS` clone（需联网 + git）→ 仍失败则 configure 报错。
> 不想用 DLSS 可 `cmake --preset Release -DCARLA_DLSS_SDK_PATH=disabled`。直连 `Build.bat` 会绕过注入，见第 8 步。

**验证**（必须全部符合）：

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Plugins\Carla\Definitions.def                  # True
(Get-Item D:\carla\Unreal\CarlaUnreal\Plugins\Carla\Definitions.def).LinkType        # SymbolicLink
Test-Path D:\carla\Build\Release\Unreal\Libraries.def                                # True
Test-Path D:\carla\Unreal\CarlaUnreal\Plugins\Carla\Binaries\Win64\carla-server.lib  # True
python -c "import importlib.metadata as m; print(m.version('carla'))"                # 1.x
```

> **Windows 符号链接**：`carla-unreal-configure` 用 `cmake -E create_symlink` 建软链，需要 Windows「开发者模式」（设置 → 系统 → 开发者选项）已开启，或以管理员身份运行，否则创建失败。
>
> **已 configure 过的树**：`BUILD_CARLA_UNREAL` / `CARLA_UNREAL_ENGINE_PATH` 都是 CMake 缓存值，改变环境变量不会覆盖它们。二选一：用 `cmake --preset Release -DBUILD_CARLA_UNREAL=ON -DCARLA_UNREAL_ENGINE_PATH="D:\Epic\UE_5.8_Carla"` 重配，或删掉 `Build\Release` 后从头执行本节。
>
> 这几个 target 的依赖顺序来自仓库自带的 `Skills/ue58/build-carla-ue58/SKILL.md`：LibCarla → Python API → `carla-unreal` → editor。

---

## 7. 跑 `setup.ps1`（医生 + 引导）

先只读检查：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\setup.ps1 -Check
```

它会逐个检查并打印 PASS/WARN/FAIL；FAIL 行下面给出确切的修复命令，WARN 行（例如 Ninja 在 VS 目录里但不在 `PATH`）
也给出要执行的命令。除 CMake / Ninja / conda 外，它还会检查第 6 步的四个 `.def` 与 `carla-server.lib`。
**全部 PASS 或仅有 WARN 时退出码为 0**，且 `-Check` 不写任何文件。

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

## 8. 构建 UE 工程

**全新 clone**：什么都不用删，直接执行本节的 `Build.bat`（第 6 步已经 configure 过）。

**从另一台机器拷来的树**：先删掉写死旧绝对路径的中间产物。注意 `Build/` 是第 6 步 configure 的产物、也是四个 `.def` 软链和 `Libraries.def` 里那些 `.lib` 的所在地——**删了 `Build/` 就必须重跑第 6 步**，单独删 `Build/` 再 `Build.bat` 一定失败：

```powershell
Set-Location D:\carla
Remove-Item -Recurse -Force Build -ErrorAction SilentlyContinue
Remove-Item -Recurse -Force Unreal\CarlaUnreal\Intermediate, Unreal\CarlaUnreal\Binaries, Unreal\CarlaUnreal\Saved -ErrorAction SilentlyContinue
Get-ChildItem Unreal\CarlaUnreal\Plugins -Directory | ForEach-Object {
  Remove-Item -Recurse -Force "$($_.FullName)\Intermediate" -ErrorAction SilentlyContinue
  Remove-Item -Recurse -Force "$($_.FullName)\Binaries" -ErrorAction SilentlyContinue
}
# 旧 .def 软链指向旧机器的 Build，删掉让第 6 步重建
Remove-Item Unreal\CarlaUnreal\Plugins\Carla\*.def -ErrorAction SilentlyContinue
```

删除后**重新执行第 6 步**（`$env:CARLA_UNREAL_ENGINE_PATH` → `cmake --preset Release` → 两个 `--target`），再回来编译（`<engine>` 换成第 3 步的引擎目录）：

```powershell
& "<engine>\Engine\Build\BatchFiles\Build.bat" CarlaUnrealEditor Win64 Development `
    -Project="D:\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject" `
    -WaitMutex -MaxParallelActions=6
```

> **DLSS_SDK 与直连 `Build.bat`**：CMake target 会用 `cmake -E env "DLSS_SDK=<sdk>"` 包住 `Build.bat`；本节直连
> `Build.bat` 绕过这层。若本次编译需要重建 `DLSSRRDenoiser` 插件且当前 shell 没有 `DLSS_SDK`，会报 DLSS 相关错误。
> 先 `$env:DLSS_SDK = 'C:\Users\you\SDKs\DLSS'`（或 `setx DLSS_SDK ...`）再编译，或改用
> `cmake --build Build\Release --target carla-unreal-editor`。

**验证**：输出尾部是 `Result: Succeeded`，且：

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Binaries\Win64\UnrealEditor-TestPlatform.dll   # True
```

> 不删 `Intermediate` 常常编译失败，而且报错会指向原机器的绝对路径，很难看懂。

---

## 9. 跑起来

先确认解析结果（不启动任何东西）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor -Check
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1 -Check
```

两个 `RESOLVED` 行应指向第 7 步写入的引擎和解释器。

启动后端 + 编辑器（低画质）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor
```

或者只起后端：

```powershell
pwsh -NoProfile -File ...\run-platform.ps1 -NoClient
# 停止：pwsh -NoProfile -File ...\run-platform.ps1 -Stop
```

**成功标志**：配置面板出现 → 顶栏 `已连接` → 中间显示 Town10HD 俯瞰 → 地图选择列表有 **2 张**
（`Town01`、`Town10HD`；面板只列 `Platform/backend/app/paths.py` 的 `ALLOWED_MAPS`，这两张的四条预设
都逐条验证过；`/maps/<不在名单里的图>/routes` 之类会直接 404。模拟器 `get_available_maps` 会更多，属正常）。

UE 面板也会自动拉起后端：它把解析结果写到 `Unreal\CarlaUnreal\Saved\TestPlatform\backend.json`，再调用同一个 `launch.ps1`。所以「终端入口」和「面板入口」共用一条启动路径。

---

## 10. 常见故障对照

| 现象 | 原因 / 修复 |
|---|---|
| 双击 `.uproject` 提示 Missing Plugin | 用的是 Epic 官方 UE 5.8，不是 CARLA fork。装 fork，并用第 3 步注册表/`enginePath` 指向它 |
| `configure` 报 `Missing CARLA content.` | `Content/Carla` 还没就位。它必须在 configure 之前存在，见第 4 步 |
| configure 后 `Build\Release\Unreal` 不存在 / 没有 `carla-unreal-configure` target | 没设 `CARLA_UNREAL_ENGINE_PATH`，`BUILD_CARLA_UNREAL` 默认 OFF，`Unreal/` 整段被跳过。见第 6 步；已 configure 过则用 `-DBUILD_CARLA_UNREAL=ON -DCARLA_UNREAL_ENGINE_PATH=...` 重配或删 `Build\Release` 重来 |
| 编译失败，报找不到 `Definitions.def` | 没生成插件构建输入。设置 `CARLA_UNREAL_ENGINE_PATH`、确认 `Content/Carla` 已就位，然后重跑第 6 步的 `cmake --preset Release` 与 `cmake --build Build\Release --target carla-unreal-configure`（必要时加 `carla-unreal-stage-libraries`） |
| `carla-unreal-configure` 创建符号链接失败 | Windows 未开「开发者模式」。设置 → 系统 → 开发者选项 打开，或以管理员身份运行第 6 步 |
| configure 卡在下载依赖 / 超时 | configure 阶段要联网从 GitHub / sqlite.org 拉 FetchContent 依赖，见第 1 步 |
| `setup.ps1` 报 `engine hint skipped: CARLA_UNREAL_ENGINE_PATH ...` | 这个 CMake 变量指向未构建的引擎源码树。设置 `enginePath` 或 `TESTPLATFORM_UE_ENGINE`，或让它指向真正的引擎根 |
| `缺少编辑器二进制：Z:\...`（配置里的路径） | `platform.config.json` 的 `enginePath` 写错了。脚本会命名这个路径和来源，不会回退到别的引擎 |
| 编译失败且报原机器的绝对路径 | 没删 `Intermediate`/`Binaries`，见第 8 步 |
| 编辑器起来但地图是空的 | `Content/Carla` 拷漏了 `__ExternalActors__` 或 `Static` |
| 面板不出现 | 当前地图不是入口关卡；或 `Config/DefaultEngine.ini` 的 `GameDefaultMap` 没指向 `L_TestPlatformEntry` |
| 面板显示「配置后端未运行」 | 后端没起，或 `backendPort` 与 `-TestPlatformBackend=` 不一致（默认 8765） |
| `import carla` 失败 | 没跑 `carla-python-api-install`，或 `pythonExe`/`condaEnv` 指错 |
| `setup.ps1` 报 `carla 0.10.x, not 1.x` | 指到了旧环境（例如 `carla10`）。0.10 客户端连 1.0 服务端会静默失败；改成含 1.0 客户端的环境 |
| `setup.ps1` 报 `backend deps` FAIL | `python -m pip install -r ...\Platform\backend\requirements.txt` |
| `cmake --preset Release` 报 `unable to find a build program corresponding to "Ninja"` | 当前 shell 的 `PATH` 里没有 Ninja（装 VS「C++ CMake 工具」也不等于在 `PATH`）。按第 6 步在「Developer PowerShell for VS」里执行，或先执行那段 `$env:PATH = ...` |
| `setup.ps1` 报 `cmake` / `ninja` FAIL（或 WARN `ninja ... NOT on PATH`） | 按第 1 步装 CMake（≥ 3.27.2）与 Ninja 并放进 `PATH`；VS「C++ CMake 工具」只提供 `ninja.exe`，仍需把目录加进 `PATH`（WARN 行会打印命令） |
| `conda` / `pip` 命令找不到 | `conda` 不在 `PATH`。用「Anaconda Prompt」或把 `<Miniconda>\condabin` 加进 `PATH`（见第 1 步） |
| `setup.ps1` 报 `build inputs` FAIL | 第 6 步没跑完。按 FAIL 行的 fix 重跑 `cmake --preset Release` 与 `carla-unreal-configure` / `carla-unreal-stage-libraries` |
| `setup.ps1` 报 `content missing` | `Content/Carla` 不在 git 里，见第 4 步 |
| UE 日志里 `pythonExe unresolved in the client` | 没有任何层提供解释器。跑 `setup.ps1` 生成 `platform.config.json`，或设置 `pythonExe`/`condaEnv` |
| `platform.config.json is not valid JSON` | 修 JSON，或删掉让 `setup.ps1` 重新生成 |
| 改了 `platform.config.json` 但 UE 面板仍用旧值 | 面板运行时写的 `Saved/TestPlatform/backend.json` 优先于它。删掉那个 runtime 文件或通过面板改 |
