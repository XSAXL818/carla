# 基于 CARLA 的开发项目

本项目基于 [CARLA Simulator](https://github.com/carla-simulator/carla) 的
`ue58-dev` 分支开发，并在其基础上增加新的内容与功能。

## 快速开始：在另一台电脑上从零构建并运行

> **一句话路线图**：装好前置软件 → clone `dev` 分支 → 准备 CARLA 定制的 UE 5.8
> 引擎并让它被注册表关联 → 建 conda 环境、构建 `carla` 客户端 → 拷 `Content/Carla`
> → 跑 `setup.ps1` 生成 `platform.config.json` → 用 `Build.bat` 编译 → 用
> `run-platform.ps1` 启动。

clone 只拿到**代码**。只有三样东西不在 git 里、必须由目标机自备：

1. **CARLA 的 UE 5.8 fork 引擎**（几十 GB）——Epic 官方启动器装的 UE 5.8 **不能替代**，
   CARLA fork 带定制插件。从原机器整目录拷贝，或按 CARLA 官方 `build-carla-ue58` 流程自建。
2. **`Content/Carla`（约 51 GB）**——`Unreal/CarlaUnreal/.gitignore` 排除了它，任何脚本都不会替你下载。
3. **构建产物（`Build/`、`Intermediate/`、`Binaries/`）**——跨机器无效，必须在目标机重新生成。

其余东西全部在仓库里：C++/Python 源码、后端、`Platform/tools` 工具脚本、`environment.yml`、
`platform.config.example.json`。每台机器的 `platform.config.json` 由 `setup.ps1` 生成、已被 gitignore。

> 更细的逐项说明与完整故障表见
> [`Unreal/CarlaUnreal/Docs/SETUP-ON-ANOTHER-MACHINE.md`](Unreal/CarlaUnreal/Docs/SETUP-ON-ANOTHER-MACHINE.md)；
> 配置模板见 [`platform.config.example.json`](platform.config.example.json)。

下面各步的工作目录默认是仓库根（示例写 `D:\carla`）。

### 1. 前置软件

| 软件 | 版本 | 验证命令 |
|---|---|---|
| Windows | 10/11 x64 | `[Environment]::OSVersion` |
| Git | 任意近期版本 | `git --version` |
| PowerShell | **7.x**（不是 5.1） | `pwsh --version` |
| Miniconda / Anaconda | 任意近期版本 | `conda --version` |
| Visual Studio 2022 | 含「使用 C++ 的游戏开发」工作负载 | `& "${env:ProgramFiles}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property displayName` |

> 所有工具脚本都用 `#requires -Version 7.0`。Windows 自带的 `powershell.exe`（5.1）不够，
> 必须装 PowerShell 7（`pwsh.exe`）。

### 2. clone 代码

```powershell
git clone -b dev <仓库地址> D:\carla
Set-Location D:\carla
git log --oneline -3
```

**验证**：`git status` 干净，且 `PythonAPI\`、`Unreal\`、`platform.config.example.json` 都在当前目录。
分支必须是 **`dev`**（默认分支里没有测试平台代码）。

### 3. 安装 CARLA 定制的 UE 5.8 fork

两条路任选：把原机器的引擎目录（例如 `D:\Epic\UE_5.8_Carla`）整目录拷过来；或按 CARLA 官方
`build-carla-ue58` 流程自行构建。

```powershell
Test-Path D:\Epic\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe   # 必须 True
```

让工具找到这个引擎（优先级：`-EnginePath` > `TESTPLATFORM_UE_ENGINE` > `platform.config.json` 的
`enginePath` > `.uproject` 的 `EngineAssociation` 到注册表的映射 > 常见安装目录）。最省事的做法是
让注册表认识它：

```powershell
$assoc = (Get-Content D:\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject -Raw | ConvertFrom-Json).EngineAssociation
New-Item -Path 'HKCU:\SOFTWARE\Epic Games\Unreal Engine\Builds' -Force | Out-Null
Set-ItemProperty -Path 'HKCU:\SOFTWARE\Epic Games\Unreal Engine\Builds' -Name $assoc -Value 'D:\Epic\UE_5.8_Carla'
```

也可以跳过这步，稍后用 `setup.ps1 -EnginePath D:\Epic\UE_5.8_Carla` 显式指定，结果会写进
`platform.config.json`，之后所有脚本都读它。

### 4. Python 环境与 CARLA 客户端

```powershell
conda env create -f D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\environment.yml
conda activate carla-testplatform
```

`environment.yml` 钉了 python 3.10 和后端依赖（与 `requirements.txt` 一致）。只补依赖可改用
`python -m pip install -r D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\requirements.txt`。

`carla` **不是** PyPI/conda 包，而是由 CMake 目标 `carla-python-api-install` 从本仓库
`PythonAPI/carla` 构建的本地 editable 安装。`PythonAPI/carla/pyproject.toml` 不在 git 里，是
CMake configure 时由 `.in` 模板生成的，所以**必须先 configure 再安装**：

```powershell
Set-Location D:\carla
cmake --preset Release
cmake --build Build\Release --target carla-python-api-install
```

**验证**（必须打印 `1.x`）：

```powershell
python -c "import importlib.metadata as m; print(m.version('carla'))"
```

> `carla` 模块没有 `__version__`，用 `importlib.metadata`。**0.10 客户端连 1.0 服务端会静默失败**：
> 连接成功，之后在运行时死掉。`setup.ps1` 会检查主版本号。

`BehaviorAgent` / `BasicAgent` 不在安装出来的 `carla` 模块里，后端直接从 `CARLA_ROOT\PythonAPI\carla`
读取；`carlaRoot` 默认就是仓库根，`setup.ps1` 会检查这个目录。

### 5. 取得 `Content/Carla`（约 51 GB）

把整个目录复制到 `D:\carla\Unreal\CarlaUnreal\Content\Carla\`。必需子目录：`Static/`（~34 GB）、
`Maps/`（~11 GB）、`__ExternalActors__/`（~4 GB）、`Blueprints/`（~75 MB）、`OpenDrive/`、
`road_xodr/`、`Config/`；`HDMaps/`、`HoudiniEngine/`、`Animations/` 可选。

```powershell
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Blueprints                       # True
Test-Path D:\carla\Unreal\CarlaUnreal\Content\Carla\Maps\Town10HD_Opt.umap           # True
```

缺了这两个，`setup.ps1` 会清晰报 FAIL，并说明 Content 不在 git 里、脚本不会下载。

### 6. 跑 `setup.ps1`（医生 + 引导）

先只读检查（全部 PASS 时退出码为 0，且不写任何文件）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\setup.ps1 -Check
```

它会逐个检查并打印 PASS/FAIL；FAIL 行下面给出确切的修复命令。然后生成配置：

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

**解析优先级（所有脚本一致）**：

| 层 | 例子 |
|---|---|
| 1. 命令行参数 | `-EnginePath`、`-Python`、`-Port` |
| 2. 环境变量 | `TESTPLATFORM_UE_ENGINE`、`TESTPLATFORM_CONDA_ROOT`、`TESTPLATFORM_CONDA_ENV`、`TESTPLATFORM_PYTHON`、`CARLA_ROOT` |
| 3. `platform.config.json` | 仓库根，已 gitignore |
| 4. 发现 | 仓库布局、`.uproject` → 注册表、`conda info --base`、`%USERPROFILE%\.conda\environments.txt`、PATH |
| 5. 内置兜底 | 仅仓库布局派生值（不含任何机器路径） |

**重要**：某一层给了值但路径不存在时，脚本会**报出那个路径和来源并失败**，不会悄悄换成另一个能用的
路径——配置里的 typo 必须响。

### 7. 构建 UE 工程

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

### 8. 跑起来

先确认解析结果（不启动任何东西）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor -Check
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1 -Check
```

两个 `RESOLVED` 行应指向第 6 步写入的引擎和解释器。启动后端 + 编辑器（低画质）：

```powershell
pwsh -NoProfile -File D:\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\tools\run-platform.ps1 -Client editor
```

或者只起后端：`...\run-platform.ps1 -NoClient`（停止：`...\run-platform.ps1 -Stop`）。

**成功标志**：配置面板出现 → 顶栏「已连接」→ 中间显示 Town10HD 俯瞰 → 地图列表有 9 张。
UE 面板也会自动拉起后端：它把解析结果写到 `Unreal\CarlaUnreal\Saved\TestPlatform\backend.json`，
再调用同一个 `launch.ps1`，所以「终端入口」和「面板入口」共用一条启动路径。

### 9. 常见故障对照

| 现象 | 原因 / 修复 |
|---|---|
| 双击 `.uproject` 提示 Missing Plugin | 用的是 Epic 官方 UE 5.8，不是 CARLA fork。装 fork，并用第 3 步注册表/`enginePath` 指向它 |
| `缺少编辑器二进制：Z:\...`（配置里的路径） | `platform.config.json` 的 `enginePath` 写错了。脚本会命名这个路径和来源，不会回退到别的引擎 |
| 编译失败，报找不到 `Definitions.def` | 没先 `cmake --preset Release`，`Build/CMakeCache.txt` 不存在 |
| 编译失败且报原机器的绝对路径 | 没删 `Intermediate`/`Binaries`，见第 7 步 |
| 编辑器起来但地图是空的 | `Content/Carla` 拷漏了 `__ExternalActors__` 或 `Static` |
| 面板不出现 | 当前地图不是入口关卡；或 `Config/DefaultEngine.ini` 的 `GameDefaultMap` 没指向 `L_TestPlatformEntry` |
| 面板显示「配置后端未运行」 | 后端没起，或 `backendPort` 与 `-TestPlatformBackend=` 不一致（默认 8765） |
| `import carla` 失败 | 没跑 `carla-python-api-install`，或 `pythonExe`/`condaEnv` 指错 |
| `setup.ps1` 报 `carla 0.10.x, not 1.x` | 指到了旧环境。0.10 客户端连 1.0 服务端会静默失败；改成含 1.0 客户端的环境 |
| `setup.ps1` 报 `backend deps` FAIL | `python -m pip install -r ...\Platform\backend\requirements.txt` |
| `setup.ps1` 报 `content missing` | `Content/Carla` 不在 git 里，见第 5 步 |
| UE 日志里 `pythonExe unresolved in the client` | 没有任何层提供解释器。跑 `setup.ps1` 生成 `platform.config.json`，或设置 `pythonExe`/`condaEnv` |
| `platform.config.json is not valid JSON` | 修 JSON，或删掉让 `setup.ps1` 重新生成 |
| 改了 `platform.config.json` 但 UE 面板仍用旧值 | 面板运行时写的 `Saved/TestPlatform/backend.json` 优先于它。删掉那个 runtime 文件或通过面板改 |

更多细节与边界情况见
[`Unreal/CarlaUnreal/Docs/SETUP-ON-ANOTHER-MACHINE.md`](Unreal/CarlaUnreal/Docs/SETUP-ON-ANOTHER-MACHINE.md)。

## 分支说明

| 分支 | 用途 |
|---|---|
| `ue58-dev` | 官方 CARLA UE 5.8 基线，保持干净，用于同步上游更新 |
| `dev` | 本项目开发分支，所有新增内容和修改都提交在这里 |

## 目录说明

- `Unreal/CarlaUnreal/Content/UserContent/`：项目自有的蓝图、地图、材质等 Unreal 资产。
- `Unreal/CarlaUnreal/Content/Carla/`：官方 CARLA 资产，来自独立的
  `carla-content` 仓库，不纳入本仓库。
- `Unreal/CarlaUnreal/Source/`、`Unreal/CarlaUnreal/Plugins/`：C++ 源码和插件。
- `Unreal/CarlaUnreal/Source/TestPlatform/Platform/`：Python 后端、启动工具与 `setup.ps1` 等。
- `platform.config.example.json`：每机器配置模板（复制/由 `setup.ps1` 生成 `platform.config.json`）。

## 同步官方更新

```powershell
git switch ue58-dev
git pull --ff-only
git push origin ue58-dev:ue58-dev

git switch dev
git merge ue58-dev
git push
```

如果合并时 `README.md` 冲突，保留本仓库的版本：

```powershell
git checkout --ours README.md
git add README.md
git commit
```

## 参考

- CARLA 官方文档：https://carla.readthedocs.io/
- CARLA 官方仓库：https://github.com/carla-simulator/carla
