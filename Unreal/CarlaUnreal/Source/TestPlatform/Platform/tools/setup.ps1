#requires -Version 7.0
<#
.SYNOPSIS
    Doctor and bootstrapper for the CARLA test platform.

.DESCRIPTION
    Runs standalone on a fresh clone. Each dependency is resolved through
    configuration, environment and discovery, then verified. Every row prints
    PASS, WARN or FAIL; a FAIL carries the exact command or action that fixes
    it, and a WARN prints the command that clears it. The script never throws:
    a broken machine is a list of failed rows, not a stack trace.

    When every row passes, the discovered values are written to
    platform.config.json at the repository root (gitignored). That file is the
    single human-facing configuration the runtime scripts and the UE module read.

    Dependencies checked:
      cmake     CMake >= 3.27.2 (the whole build is CMake-driven)
      ninja     the Ninja generator CMakePresets.json selects
      engine    UnrealEditor.exe of the CARLA UE fork
      project   the .uproject under Unreal\
      python    an interpreter that can import carla 1.x
      backend   fastapi / uvicorn / pillow / numpy / networkx
      conda     the conda launcher README steps 5/6 use (WARN when not on PATH)
      content   Content\Carla\Blueprints and Maps\Town10HD_Opt.umap (not in git)
      source    PythonAPI\carla\agents\navigation (navigation agents)
      inputs    the four .def build inputs and carla-server.lib step 6 generates
      ports     backendPort and carlaRpcPort are in range

    A tool that exists but is NOT on PATH is reported as WARN, not PASS: CMake
    resolves the Ninja generator through PATH (or CMAKE_MAKE_PROGRAM), so "the
    file exists in the Visual Studio tree" is not enough for `cmake --preset`
    to work in the current shell. A WARN row prints the PATH command to run.

.PARAMETER Check
    Read-only: resolve and report, write nothing. Exit code 0 when no row fails
    (WARN rows, such as Ninja present but not on PATH, are allowed).

.PARAMETER Force
    Rewrite platform.config.json even when it already exists.

.PARAMETER EnginePath
    Explicit engine root or UnrealEditor.exe. Outranks every other layer.

.PARAMETER CondaRoot
    Explicit conda installation root.

.PARAMETER CondaEnv
    Explicit environment name under <CondaRoot>\envs.

.PARAMETER PythonExe
    Explicit interpreter. Outranks the conda derivation.

.PARAMETER ContentDir
    Explicit UE Content directory.

.PARAMETER CarlaRoot
    Explicit CARLA checkout (the directory holding PythonAPI\carla).

.PARAMETER BackendPort
    Explicit backend HTTP port.

.PARAMETER CarlaRpcPort
    Explicit CARLA server RPC port.

.EXAMPLE
    pwsh -NoProfile -File setup.ps1 -Check

.EXAMPLE
    pwsh -NoProfile -File setup.ps1

.EXAMPLE
    pwsh -NoProfile -File setup.ps1 -Force -EnginePath G:\Engine\UE_5.8_Carla -CondaEnv my_carla
#>
[CmdletBinding()]
param(
    [switch]$Check,
    [switch]$Force,
    [string]$EnginePath = '',
    [string]$CondaRoot = '',
    [string]$CondaEnv = '',
    [string]$PythonExe = '',
    [string]$ContentDir = '',
    [string]$CarlaRoot = '',
    [int]$BackendPort = 0,
    [int]$CarlaRpcPort = 0
)

$ErrorActionPreference = 'Stop'

function Write-Step([string]$Text) { Write-Host "== $Text" -ForegroundColor Cyan }
function Write-Note([string]$Text) { Write-Host "   $Text" -ForegroundColor DarkGray }

$results = [System.Collections.Generic.List[object]]::new()
function Add-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail, [string]$Fix = '', [switch]$Warn)
    $results.Add([pscustomobject]@{ Name = $Name; Ok = $Ok; Detail = $Detail; Fix = $Fix; Warn = [bool]$Warn })
}

function Get-CondaPairFromPython {
    # "<root>\envs\<name>\python.exe" -> root/name, so a config written from a
    # discovered interpreter also records the conda pair it belongs to.
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { return $null }
    if ($Path -match '(?i)^(.*)[\\/]envs[\\/]([^\\/]+)[\\/]python\.exe$') {
        return [pscustomobject]@{ Root = $Matches[1]; Env = $Matches[2] }
    }
    return $null
}

function Get-PortValue {
    param([string]$Cli, [string]$ConfigKey, [string]$EnvName, [int]$Default)
    if ($Cli -gt 0) { return [pscustomobject]@{ Value = $Cli; Source = 'command line' } }
    $configValue = Get-PlatformConfigValue $script:Config $ConfigKey
    if (-not [string]::IsNullOrWhiteSpace($configValue)) {
        $number = 0
        if (-not [int]::TryParse($configValue, [ref]$number)) {
            return [pscustomobject]@{ Value = 0; Source = "platform.config.json ($ConfigKey) is not a number: $configValue" }
        }
        # 0 means "not configured" (the example file ships 0), so keep looking.
        if ($number -gt 0) {
            return [pscustomobject]@{ Value = $number; Source = "platform.config.json ($ConfigKey)" }
        }
    }
    $envValue = [Environment]::GetEnvironmentVariable($EnvName)
    if (-not [string]::IsNullOrWhiteSpace($envValue)) {
        $number = 0
        if (-not [int]::TryParse($envValue, [ref]$number)) {
            return [pscustomobject]@{ Value = 0; Source = "env $EnvName is not a number: $envValue" }
        }
        if ($number -gt 0) {
            return [pscustomobject]@{ Value = $number; Source = "env $EnvName" }
        }
    }
    return [pscustomobject]@{ Value = $Default; Source = 'default' }
}

Write-Host ''
Write-Host 'CARLA TestPlatform setup' -ForegroundColor White
if ($Check) { Write-Note 'read-only: -Check writes nothing' }

# --------------------------------------------------------------------------- #
# helper library
# --------------------------------------------------------------------------- #
$helper = Join-Path $PSScriptRoot 'lib\resolve-config.ps1'
if (-not (Test-Path -LiteralPath $helper -PathType Leaf)) {
    Add-Result 'helper library' $false "missing $helper" 'restore Platform\tools\lib\resolve-config.ps1 from git'
    Write-Host ("FAIL  helper library  {0}" -f $helper) -ForegroundColor Red
    exit 1
}
try {
    . $helper
} catch {
    Add-Result 'helper library' $false "cannot load $helper ($($_.Exception.Message))" 'restore the file from git'
    Write-Host ("FAIL  helper library  {0}" -f $_.Exception.Message) -ForegroundColor Red
    exit 1
}

# --------------------------------------------------------------------------- #
# 0. build tools: CMake + Ninja (the build is CMake/Ninja driven)
# --------------------------------------------------------------------------- #
function Find-BuildTool {
    # PATH first, then explicit install locations (VS bundles both). Globs let
    # one pattern cover every Visual Studio edition/version directory. The
    # FromPath flag matters: a hit in the VS tree is not visible to CMake, so
    # callers report those as WARN rather than PASS.
    param(
        [Parameter(Mandatory)][string]$Name,
        [string[]]$FallbackGlobs = @()
    )
    $cmd = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($null -ne $cmd) { return [pscustomobject]@{ Path = $cmd.Source; FromPath = $true } }
    foreach ($glob in $FallbackGlobs) {
        $hit = Get-ChildItem -Path $glob -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($null -ne $hit) { return [pscustomobject]@{ Path = $hit.FullName; FromPath = $false } }
    }
    return $null
}

$vsRoots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }
$cmakeGlobs = @((Join-Path $env:ProgramFiles 'CMake\bin\cmake.exe'))
$ninjaGlobs = @()
foreach ($vsRoot in $vsRoots) {
    $cmakeGlobs += (Join-Path $vsRoot 'Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe')
    $ninjaGlobs += (Join-Path $vsRoot 'Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe')
}
$ninjaGlobs += (Join-Path $env:ProgramFiles 'CMake\bin\ninja.exe')

$cmakeMin = [version]'3.27.2'
$cmakeHit = Find-BuildTool -Name 'cmake' -FallbackGlobs $cmakeGlobs
$cmakeExe = if ($null -ne $cmakeHit) { $cmakeHit.Path } else { $null }
if ($null -eq $cmakeExe) {
    Add-Result 'cmake' $false 'not found on PATH or in a standard install location' `
        'install CMake >= 3.27.2 (https://cmake.org/download/) and put its bin directory on PATH'
} else {
    $cmakeVersion = $null
    try {
        $cmakeVersionText = (& $cmakeExe --version 2>&1 | Select-Object -First 1)
        if ($cmakeVersionText -match '(\d+\.\d+\.\d+)') { $cmakeVersion = [version]$Matches[1] }
    } catch {
        $cmakeVersionText = $_.Exception.Message
    }
    if ($null -eq $cmakeVersion) {
        Add-Result 'cmake' $false ("could not read its version: {0} ({1})" -f $cmakeVersionText, $cmakeExe) `
            'reinstall CMake >= 3.27.2'
    } elseif ($cmakeVersion -lt $cmakeMin) {
        Add-Result 'cmake' $false ("{0} is too old ({1}); need >= {2}" -f $cmakeExe, $cmakeVersion, $cmakeMin) `
            'install CMake >= 3.27.2 and put it first on PATH'
    } else {
        $cmakeDetail = ("{0} ({1})" -f $cmakeExe, $cmakeVersion)
        if ($cmakeHit.FromPath) {
            Add-Result 'cmake' $true $cmakeDetail
        } else {
            Add-Result 'cmake' $true ("{0} (NOT on PATH)" -f $cmakeDetail) `
                ("`$env:PATH = '{0};' + `$env:PATH" -f (Split-Path -Parent $cmakeExe)) -Warn
        }
    }
}

$ninjaHit = Find-BuildTool -Name 'ninja' -FallbackGlobs $ninjaGlobs
$ninjaExe = if ($null -ne $ninjaHit) { $ninjaHit.Path } else { $null }
if ($null -eq $ninjaExe) {
    Add-Result 'ninja' $false 'not found on PATH or in a Visual Studio CMake component' `
        'install Ninja (winget install Ninja-build.Ninja, or pip install ninja), or add the VS 2022 "C++ CMake tools" component; then put ninja on PATH'
} else {
    $ninjaVersion = ''
    try { $ninjaVersion = (& $ninjaExe --version 2>&1 | Select-Object -First 1) } catch { $ninjaVersion = $_.Exception.Message }
    $ninjaDetail = ("{0} ({1})" -f $ninjaExe, $ninjaVersion)
    if ($ninjaHit.FromPath) {
        Add-Result 'ninja' $true $ninjaDetail
    } else {
        Add-Result 'ninja' $true ("{0} (NOT on PATH)" -f $ninjaDetail) `
            ("`$env:PATH = '{0};' + `$env:PATH   (or run step 6 in `"Developer PowerShell for VS`")" -f (Split-Path -Parent $ninjaExe)) -Warn
    }
}

# --------------------------------------------------------------------------- #
# repository and configuration
# --------------------------------------------------------------------------- #
$repoRoot = $null
try { $repoRoot = Get-PlatformRepoRoot -StartDir $PSScriptRoot } catch { }
if ([string]::IsNullOrWhiteSpace($repoRoot)) {
    Add-Result 'repository' $false "no directory above $PSScriptRoot contains both PythonAPI and Unreal" `
        'run setup.ps1 from inside the CARLA checkout'
} else {
    Add-Result 'repository' $true $repoRoot
}

$uproject = $null
if (-not [string]::IsNullOrWhiteSpace($repoRoot)) {
    try { $uproject = Find-PlatformUproject -RepoRoot $repoRoot } catch { }
}
if ([string]::IsNullOrWhiteSpace($uproject)) {
    Add-Result 'project' $false 'no *.uproject under Unreal\' 'clone the full repository (the UE project is tracked)'
} else {
    Add-Result 'project' $true $uproject
}

$configInfo = Get-PlatformConfigInfo -RepoRoot $repoRoot
$Config = $null
try {
    $Config = Read-PlatformConfig -Info $configInfo
} catch {
    Add-Result 'config file' $false $_.Exception.Message 'fix the JSON, or delete platform.config.json so setup.ps1 can regenerate it'
}
$script:Config = $Config
if ($null -ne $Config) {
    Add-Result 'config file' $true "$($configInfo.Path) ($($configInfo.Source))"
} elseif (-not [string]::IsNullOrWhiteSpace($configInfo.Path) -and -not $configInfo.Exists -and $configInfo.Explicit) {
    Add-Result 'config file' $false "TESTPLATFORM_CONFIG points at a missing file: $($configInfo.Path)" `
        'unset TESTPLATFORM_CONFIG or create that file'
}

# --------------------------------------------------------------------------- #
# 1. engine
# --------------------------------------------------------------------------- #
$engine = $null
try {
    $engine = Resolve-PlatformEngine -CliPath $EnginePath -RepoRoot $repoRoot -Uproject $uproject -Config $Config -PreferConfig
} catch {
    Add-Result 'engine' $false $_.Exception.Message 'fix the value that could not be read'
}
if ($null -ne $engine) {
    if ($engine.Exists) {
        Add-Result 'engine' $true ("{0} ({1})" -f $engine.Root, $engine.Source)
    } elseif ($engine.Supplied) {
        Add-Result 'engine' $false ("configured path does not contain Engine\Binaries\Win64\UnrealEditor.exe: {0} (from {1})" -f $engine.Root, $engine.Source) `
            ("fix the {0} value, or unset it to let registry/InstalledDir discovery run" -f $engine.Source)
    } else {
        Add-Result 'engine' $false 'no CARLA UE 5.8 fork found via configuration, registry, or common install directories' `
            'install the CARLA UE 5.8 fork and set CARLA_UNREAL_ENGINE_PATH to its root (or set enginePath in platform.config.json)'
    }
    foreach ($skip in @($engine.Skipped)) {
        if (-not [string]::IsNullOrWhiteSpace($skip)) { Write-Note "engine hint skipped: $skip" }
    }
}

# --------------------------------------------------------------------------- #
# 2. python + carla client
# --------------------------------------------------------------------------- #
$python = $null
try {
    $python = Resolve-PlatformPython -CliPath $PythonExe -CliCondaRoot $CondaRoot -CliCondaEnv $CondaEnv `
        -Config $Config -PreferConfig -ProbeInstalledCarla
} catch {
    Add-Result 'python' $false $_.Exception.Message 'fix the value that could not be read'
}
if ($null -ne $python) {
    if ($python.Exists) {
        $version = Get-CarlaClientVersion -Python $python.Value
        if ($null -eq $version) {
            Add-Result 'python' $false ("{0} cannot import carla (from {1})" -f $python.Value, $python.Source) `
                'build the client with: cmake --preset Release ; cmake --build Build/Release --target carla-python-api-install ; then re-run setup.ps1'
        } elseif ($version.Major -ne 1) {
            Add-Result 'python' $false ("{0} has carla {1}, not 1.x (from {2})" -f $python.Value, $version, $python.Source) `
                'point pythonExe/condaEnv at an environment with the CARLA 1.0 client (a 0.10 client against a 1.0 server dies at runtime)'
        } else {
            Add-Result 'python' $true ("{0} (carla {1}, from {2})" -f $python.Value, $version, $python.Source)
        }
    } elseif ($python.Supplied) {
        Add-Result 'python' $false ("configured interpreter does not exist: {0} (from {1})" -f $python.Value, $python.Source) `
            ("fix the {0} value, or unset it to let conda/PATH discovery run" -f $python.Source)
    } else {
        Add-Result 'python' $false 'no python.exe found through configuration, conda, or PATH' `
            'create the environment (conda env create -f Platform\backend\environment.yml), then re-run setup.ps1'
    }
}

if ($null -ne $python -and $python.Exists) {
    try {
        $importCheck = & $python.Value -c "import fastapi, uvicorn, PIL, numpy, networkx" 2>&1
        if ($LASTEXITCODE -eq 0) {
            Add-Result 'backend deps' $true 'fastapi / uvicorn / pillow / numpy / networkx import'
        } else {
            Add-Result 'backend deps' $false 'one or more backend dependencies are missing' `
                ("install them: `"{0}`" -m pip install -r `"{1}`"" -f $python.Value, (Join-Path $PSScriptRoot '..\backend\requirements.txt'))
        }
    } catch {
        Add-Result 'backend deps' $false "could not run $($python.Value): $($_.Exception.Message)" `
            'verify the interpreter runs from a terminal'
    }
}

# conda launcher: README steps 5/6 use `conda env create` / `conda activate`.
# The runtime scripts resolve python directly, so a missing conda is a warning,
# not a failure -- but the README commands would not run in this shell.
$condaCmd = Get-Command 'conda' -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($null -ne $condaCmd) {
    Add-Result 'conda' $true $condaCmd.Source
} else {
    $condaRootHint = ''
    if ($null -ne $python -and -not [string]::IsNullOrWhiteSpace($python.CondaRoot)) { $condaRootHint = $python.CondaRoot }
    if ([string]::IsNullOrWhiteSpace($condaRootHint)) { $condaRootHint = Get-PlatformConfigValue $Config 'condaRoot' }
    if ([string]::IsNullOrWhiteSpace($condaRootHint)) { $condaRootHint = Get-CondaInfoBase }
    if (-not [string]::IsNullOrWhiteSpace($condaRootHint)) {
        $condabin = Join-Path $condaRootHint 'condabin'
        Add-Result 'conda' $true ("not on PATH; add {0} to PATH or open the Anaconda Prompt" -f $condabin) `
            ("`$env:PATH = '{0};' + `$env:PATH" -f $condabin) -Warn
    } else {
        Add-Result 'conda' $true 'not on PATH (python is configured directly; README conda steps need the Anaconda Prompt)' -Warn
    }
}

# --------------------------------------------------------------------------- #
# 3. CARLA content (not in git)
# --------------------------------------------------------------------------- #
$content = $null
try {
    $content = Resolve-PlatformContentDir -CliPath $ContentDir -Config $Config -Uproject $uproject
} catch {
    Add-Result 'content' $false $_.Exception.Message 'fix the contentDir value'
}
if ($null -ne $content) {
    if ([string]::IsNullOrWhiteSpace($content.Value)) {
        Add-Result 'content' $false 'no Content directory could be resolved' `
            'set contentDir in platform.config.json to <uproject dir>\Content'
    } else {
        $blueprints = Join-Path $content.Value 'Carla\Blueprints'
        $townMap = Join-Path $content.Value 'Carla\Maps\Town10HD_Opt.umap'
        $missing = @()
        if (-not (Test-Path -LiteralPath $blueprints -PathType Container)) { $missing += $blueprints }
        if (-not (Test-Path -LiteralPath $townMap -PathType Leaf)) { $missing += $townMap }
        if ($missing.Count -eq 0) {
            Add-Result 'content' $true ("{0} (from {1})" -f $content.Value, $content.Source)
        } else {
            Add-Result 'content' $false ("missing: {0} (Content resolved from {1})" -f ($missing -join '; '), $content.Source) `
                'Content\Carla (51 GB) is not in git: copy it from the original machine or the CARLA assets source; setup.ps1 will not download it'
        }
    }
}

# --------------------------------------------------------------------------- #
# 4. CARLA source tree (navigation agents)
# --------------------------------------------------------------------------- #
$carlaSource = $null
try {
    $carlaSource = Resolve-PlatformCarlaRoot -CliPath $CarlaRoot -Config $Config -RepoRoot $repoRoot
} catch {
    Add-Result 'source tree' $false $_.Exception.Message 'fix the carlaRoot value'
}
if ($null -ne $carlaSource) {
    $agents = if ([string]::IsNullOrWhiteSpace($carlaSource.Value)) { '' } else { Join-Path $carlaSource.Value 'PythonAPI\carla\agents\navigation' }
    if (-not [string]::IsNullOrWhiteSpace($agents) -and (Test-Path -LiteralPath $agents -PathType Container)) {
        Add-Result 'source tree' $true ("{0} (from {1})" -f $carlaSource.Value, $carlaSource.Source)
    } elseif ($carlaSource.Supplied) {
        Add-Result 'source tree' $false ("configured carlaRoot has no PythonAPI\carla\agents\navigation: {0} (from {1})" -f $carlaSource.Value, $carlaSource.Source) `
            'point carlaRoot/CARLA_ROOT at the checkout that contains PythonAPI\carla'
    } else {
        Add-Result 'source tree' $false 'PythonAPI\carla\agents\navigation not found' `
            'clone the full CARLA repository (the agents are tracked) or set carlaRoot/CARLA_ROOT'
    }
}

# --------------------------------------------------------------------------- #
# 4b. step-6 build inputs (generated by CMake; not in git)
# --------------------------------------------------------------------------- #
# A fresh clone passes every other row yet cannot compile: Plugins/Carla reads
# these four .def files, and the plugin links carla-server.lib. Both are
# produced by README step 6, so report their absence instead of a false
# "all checks passed".
if (-not [string]::IsNullOrWhiteSpace($uproject)) {
    $pluginDir = Join-Path (Split-Path -Parent $uproject) 'Plugins\Carla'
    $missingInputs = @()
    $nonSymlink = @()
    foreach ($defName in @('Definitions.def', 'Includes.def', 'Libraries.def', 'Options.def')) {
        $defPath = Join-Path $pluginDir $defName
        if (-not (Test-Path -LiteralPath $defPath -PathType Leaf)) {
            $missingInputs += "Plugins\Carla\$defName"
        } else {
            $linkType = (Get-Item -LiteralPath $defPath -Force).LinkType
            if ($linkType -ne 'SymbolicLink') { $nonSymlink += $defName }
        }
    }
    $serverLib = Join-Path $pluginDir 'Binaries\Win64\carla-server.lib'
    if (-not (Test-Path -LiteralPath $serverLib -PathType Leaf)) {
        $missingInputs += 'Plugins\Carla\Binaries\Win64\carla-server.lib'
    }
    $step6Fix = 'run step 6: set CARLA_UNREAL_ENGINE_PATH, then `cmake --preset Release` and ' +
        '`cmake --build Build\Release --target carla-unreal-configure carla-unreal-stage-libraries`'
    if ($missingInputs.Count -gt 0) {
        Add-Result 'build inputs' $false ("missing: {0}" -f ($missingInputs -join '; ')) $step6Fix
    } elseif ($nonSymlink.Count -gt 0) {
        Add-Result 'build inputs' $true ("present, but not symbolic links: {0} (regular copies can go stale after re-configure)" -f ($nonSymlink -join ', ')) `
            're-run step 6 (carla-unreal-configure) to recreate them as symlinks' -Warn
    } else {
        Add-Result 'build inputs' $true '4 .def symlinks + carla-server.lib present'
    }
}

# --------------------------------------------------------------------------- #
# 5. ports
# --------------------------------------------------------------------------- #
$portsOk = $true
$portDetail = @()
foreach ($pair in @(
    @{ Name = 'backendPort'; Env = 'TESTPLATFORM_PORT'; Default = 8765; Value = $BackendPort },
    @{ Name = 'carlaRpcPort'; Env = 'CARLA_PORT'; Default = 2000; Value = $CarlaRpcPort }
)) {
    $resolved = Get-PortValue -Cli $pair.Value -ConfigKey $pair.Name -EnvName $pair.Env -Default $pair.Default
    if ($resolved.Value -le 0 -or $resolved.Value -gt 65535) { $portsOk = $false }
    $portDetail += ("{0}={1} ({2})" -f $pair.Name, $resolved.Value, $resolved.Source)
}
Add-Result 'ports' $portsOk ($portDetail -join ', ') 'both ports must be 1..65535'

# --------------------------------------------------------------------------- #
# report
# --------------------------------------------------------------------------- #
Write-Host ''
$failed = 0
$warned = 0
foreach ($result in $results) {
    if (-not $result.Ok) {
        $failed++
        Write-Host ("FAIL  {0,-12} {1}" -f $result.Name, $result.Detail) -ForegroundColor Red
        if (-not [string]::IsNullOrWhiteSpace($result.Fix)) {
            Write-Host ("      fix: {0}" -f $result.Fix) -ForegroundColor Yellow
        }
    } elseif ($result.Warn) {
        $warned++
        Write-Host ("WARN  {0,-12} {1}" -f $result.Name, $result.Detail) -ForegroundColor Yellow
        if (-not [string]::IsNullOrWhiteSpace($result.Fix)) {
            Write-Host ("      fix: {0}" -f $result.Fix) -ForegroundColor Yellow
        }
    } else {
        Write-Host ("PASS  {0,-12} {1}" -f $result.Name, $result.Detail) -ForegroundColor Green
    }
}
Write-Host ''

if ($failed -gt 0) {
    Write-Host ("{0} check(s) failed; platform.config.json was not written." -f $failed) -ForegroundColor Red
    exit 1
}

if ($warned -gt 0) {
    Write-Host ("all checks passed with {0} warning(s)." -f $warned) -ForegroundColor Yellow
} else {
    Write-Host 'all checks passed.' -ForegroundColor Green
}
# The delivery gate is the only part of this project's review discipline that
# does not depend on anyone remembering it: it refuses a commit that ships
# product code without a PASS acceptance report. It lives in .githooks/ because
# git does not version .git/hooks, so each clone has to arm it once.
$hooksScript = Join-Path $PSScriptRoot 'install-git-hooks.ps1'
function Invoke-GitHooksStep {
    param([switch]$ReadOnly)
    if (-not (Test-Path -LiteralPath $hooksScript)) {
        Write-Host 'WARN  git-hooks   install-git-hooks.ps1 missing from tools/' -ForegroundColor Yellow
        return
    }
    if ($ReadOnly) {
        & $hooksScript -Check
    } else {
        & $hooksScript
    }
}

if ($Check) {
    Invoke-GitHooksStep -ReadOnly
    Write-Host 'read-only (-Check): platform.config.json was not written.' -ForegroundColor DarkGray
    exit 0
}

# --------------------------------------------------------------------------- #
# write platform.config.json
# --------------------------------------------------------------------------- #
$target = $configInfo.Path
if ([string]::IsNullOrWhiteSpace($target)) {
    $target = Join-Path $repoRoot 'platform.config.json'
}
if ((Test-Path -LiteralPath $target -PathType Leaf) -and -not $Force) {
    Write-Host "platform.config.json already exists: $target" -ForegroundColor DarkGray
    Write-Host 'not rewritten (pass -Force to overwrite it with the values detected now).' -ForegroundColor DarkGray
    Invoke-GitHooksStep
    exit 0
}

$condaRootValue = $CondaRoot
$condaEnvValue = $CondaEnv
if ([string]::IsNullOrWhiteSpace($condaRootValue)) { $condaRootValue = $python.CondaRoot }
if ([string]::IsNullOrWhiteSpace($condaEnvValue)) { $condaEnvValue = $python.CondaEnv }
if ([string]::IsNullOrWhiteSpace($condaRootValue) -and -not [string]::IsNullOrWhiteSpace($python.Value)) {
    $pair = Get-CondaPairFromPython -Path $python.Value
    if ($null -ne $pair) { $condaRootValue = $pair.Root; $condaEnvValue = $pair.Env }
}

$backendPortValue = (Get-PortValue -Cli $BackendPort -ConfigKey 'backendPort' -EnvName 'TESTPLATFORM_PORT' -Default 8765).Value
$carlaRpcPortValue = (Get-PortValue -Cli $CarlaRpcPort -ConfigKey 'carlaRpcPort' -EnvName 'CARLA_PORT' -Default 2000).Value

$document = [ordered]@{
    '_generatedBy' = 'tools/setup.ps1'
    '_note'        = 'Detected values. Every key is optional; delete a key to let discovery handle it. See platform.config.example.json for the detection order.'
    'enginePath'   = $engine.Root
    'condaRoot'    = $condaRootValue
    'condaEnv'     = $condaEnvValue
    'pythonExe'    = $python.Value
    'carlaRoot'    = $carlaSource.Value
    'contentDir'   = $content.Value
    'backendPort'  = $backendPortValue
    'carlaRpcPort' = $carlaRpcPortValue
}
try {
    $json = $document | ConvertTo-Json -Depth 4
    Set-Content -LiteralPath $target -Value $json -Encoding utf8
    Write-Host "wrote $target" -ForegroundColor Green
    Write-Host '  run this again with -Check to confirm the file resolves every value.' -ForegroundColor DarkGray
} catch {
    Write-Host ("FAIL  could not write {0}: {1}" -f $target, $_.Exception.Message) -ForegroundColor Red
    exit 1
}

# --------------------------------------------------------------------------- #
# git hooks
# --------------------------------------------------------------------------- #
Write-Host ''
Invoke-GitHooksStep
exit 0
