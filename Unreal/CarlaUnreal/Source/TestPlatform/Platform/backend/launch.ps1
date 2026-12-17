#requires -Version 7.0
<#
.SYNOPSIS
    The one and only way to start the test-platform backend.

.DESCRIPTION
    Resolves *where* the backend lives and *which* interpreter runs it, then
    execs `run.py` in the foreground so its log stays in this terminal.

    Nothing here is specific to one machine: the UE client no longer builds a
    "python run.py" command line (that hard-coded a conda env path and the
    project-relative backend directory into the client binary). It writes the
    values it resolved to Saved/TestPlatform/backend.json and calls this script,
    and the terminal entry point (tools/run-platform.ps1) calls the same script.
    One launch path, three callers.

    Resolution order, per value, highest first:

      1. explicit parameter        -BackendRoot / -Python / -Host / -Port
      2. the -Config JSON file     the UE panel's runtime override
                                   (Saved/TestPlatform/backend.json)
      3. environment               TESTPLATFORM_PYTHON / TESTPLATFORM_CONDA_ROOT /
                                   TESTPLATFORM_CONDA_ENV / TESTPLATFORM_CARLA_MAPS_DIR /
                                   CARLA_ROOT / CARLA_PORT
      4. platform.config.json      the human-facing file at the repository root
                                   (setup.ps1 writes it; gitignored)
      5. discovery                 workspace layout, `conda info --base`,
                                   conda's environment list, PATH

    The interpreter is derived in this order (each layer says so in the output):

      -Python  >  Saved pythonExe  >  TESTPLATFORM_PYTHON  >  platform pythonExe
      >  condaRoot + condaEnv ("<condaRoot>/envs/<env>/python.exe", from the same
         layers)  >  shared discovery (conda environment list, then PATH)

    There is deliberately no machine-literal conda pair. When no layer names an
    interpreter, the same resolve-config.ps1 discovery setup.ps1 uses decides, so
    a fresh clone never inherits this machine's conda.

    carlaRoot / carlaMapsDir are not consumed by this script -- they are exported
    as CARLA_ROOT / CARLA_MAPS_DIR, which is what the backend's app/paths.py reads.
    The keys exist so "the backend still points at another machine's project" has
    an answer in the config file instead of "edit an environment variable by hand".

    A value that a layer supplied but that does not exist on disk is a hard
    error naming the layer: no silent substitution. Only when *no* layer says
    anything about the interpreter does the script fall back to `python.exe` on
    PATH, and it says so on its own line plus a warning.

.PARAMETER Config
    Path to the JSON written by the UE client (Saved/TestPlatform/backend.json).
    Missing file is an error; omitting the parameter entirely is not.
    The UE client passes this path through TESTPLATFORM_LAUNCH_CONFIG instead,
    because a path with spaces cannot survive wt.exe's re-tokenisation (see the
    comment on the spawn in TestPlatformModule.cpp).

.PARAMETER BackendRoot
    Directory containing run.py. Overrides the JSON and the script default.

.PARAMETER Python
    Interpreter to run run.py with. Outranks pythonExe and the conda derivation.

.PARAMETER Host
    Bind address for the HTTP API. `-Host` is an automatic PowerShell variable,
    so the parameter is declared as $HostName with an alias.

.PARAMETER Port
    Listen port for the HTTP API.

.PARAMETER Check
    Resolve and print everything, then exit without starting anything. Used by
    automation: the last line is machine readable.

.EXAMPLE
    pwsh -NoProfile -File launch.ps1

.EXAMPLE
    pwsh -NoProfile -File launch.ps1 -Config ..\..\..\Saved\TestPlatform\backend.json -Check

.EXAMPLE
    pwsh -NoProfile -File launch.ps1 -BackendRoot D:\backend -Python C:\Python312\python.exe -Port 8765
#>
[CmdletBinding()]
param(
    [string]$Config,

    [string]$BackendRoot,

    [string]$Python,

    [Alias('Host')]
    [string]$HostName,

    [Alias('Port')]
    [int]$PortNumber = 0,

    # Content/Carla/Maps of the UE project and the CARLA checkout. Parameters so a
    # caller can override the config file; normally they come from the file.
    [string]$CarlaMapsDir,

    [string]$CarlaRoot,

    [switch]$Check
)

$ErrorActionPreference = 'Stop'

# --------------------------------------------------------------------------- #
# output
# --------------------------------------------------------------------------- #
function Write-Resolved([string]$Name, [string]$Value, [string]$Source) {
    # Fixed columns so a human can scan the block and a diff of two runs is
    # readable: what was resolved, then where it came from.
    Write-Host ('  {0,-12} = {1}  ({2})' -f $Name, $Value, $Source)
}

function Stop-Unresolved([string]$Name, [string]$Value, [string]$Source, [string]$Hint) {
    Write-Host ''
    Write-Host "launch.ps1: cannot resolve $Name" -ForegroundColor Red
    Write-Host "  $Name  = $Value" -ForegroundColor Red
    Write-Host "  came from: $Source" -ForegroundColor Red
    if (-not [string]::IsNullOrWhiteSpace($Hint)) {
        Write-Host "  fix: $Hint" -ForegroundColor Yellow
    }
    exit 2
}

# Shared resolver for the repo-root platform.config.json. Same file setup.ps1
# writes and the UE module reads; no second convention.
$resolver = Join-Path $PSScriptRoot '..\tools\lib\resolve-config.ps1'
if (-not (Test-Path -LiteralPath $resolver -PathType Leaf)) {
    Stop-Unresolved 'resolve-config.ps1' $resolver 'installed layout' 'restore Platform\tools\lib\resolve-config.ps1 from git'
}
. $resolver

# --------------------------------------------------------------------------- #
# layer 2: the config file
# --------------------------------------------------------------------------- #
# The UE client cannot always pass -Config on the command line (see .PARAMETER
# Config), so the same path also arrives in the environment. An explicit
# -Config wins over it.
if ([string]::IsNullOrWhiteSpace($Config)) {
    $Config = [Environment]::GetEnvironmentVariable('TESTPLATFORM_LAUNCH_CONFIG')
}
$configSource = if ($PSBoundParameters.ContainsKey('Config')) {
    'from -Config'
} elseif (-not [string]::IsNullOrWhiteSpace($Config)) {
    'from TESTPLATFORM_LAUNCH_CONFIG'
} else {
    'not given'
}

$json = $null
if (-not [string]::IsNullOrWhiteSpace($Config)) {
    if (-not (Test-Path -LiteralPath $Config -PathType Leaf)) {
        Stop-Unresolved 'config file' $Config $configSource `
            'the file the client wrote is gone; start the backend from the panel again, or pass -Config explicitly'
    }
    try {
        $json = Get-Content -LiteralPath $Config -Raw -Encoding UTF8 | ConvertFrom-Json
    } catch {
        Stop-Unresolved 'config file' $Config $configSource "not valid JSON: $($_.Exception.Message)"
    }
}

function Get-ConfigValue([string]$Key) {
    # $null when the file does not carry the key at all, which is different from
    # carrying an empty string: an empty string is "deliberately unset here".
    if ($null -eq $json) { return $null }
    $prop = $json.PSObject.Properties[$Key]
    if ($null -eq $prop) { return $null }
    if ($null -eq $prop.Value) { return $null }
    return [string]$prop.Value
}

# The repo-root platform.config.json (the file setup.ps1 writes). It sits below the
# Saved runtime file above and above discovery/built-ins, and is the same file the
# tools scripts read. Missing is not an error; malformed is.
$platformRepoRoot = Get-PlatformRepoRoot -StartDir $PSScriptRoot
$platformInfo = Get-PlatformConfigInfo -RepoRoot $platformRepoRoot
$platformConfig = $null
try {
    $platformConfig = Read-PlatformConfig -Info $platformInfo
} catch {
    Stop-Unresolved 'platform.config.json' $platformInfo.Path $platformInfo.Source $_.Exception.Message
}
function Get-PlatformValue([string]$Key) { return (Get-PlatformConfigValue $platformConfig $Key) }

Write-Host ''
Write-Host 'CARLA TestPlatform backend launch' -ForegroundColor White
Write-Host ("  config file  = {0}  ({1})" -f $(if ([string]::IsNullOrWhiteSpace($Config)) { '(none)' } else { $Config }), $configSource) -ForegroundColor DarkGray
Write-Host ("  platform cfg = {0}  ({1})" -f $(if ([string]::IsNullOrWhiteSpace($platformInfo.Path)) { '(none)' } else { $platformInfo.Path }), $platformInfo.Source) -ForegroundColor DarkGray

# --------------------------------------------------------------------------- #
# backendRoot: parameter > config file > this script's own directory
# --------------------------------------------------------------------------- #
if (-not [string]::IsNullOrWhiteSpace($BackendRoot)) {
    $rootSource = 'from -BackendRoot'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'backendRoot'))) {
    $BackendRoot = Get-ConfigValue 'backendRoot'
    $rootSource = 'from config file'
} else {
    $BackendRoot = $PSScriptRoot
    $rootSource = 'from $PSScriptRoot (this script''s own directory)'
}
if (-not (Test-Path -LiteralPath $BackendRoot -PathType Container)) {
    Stop-Unresolved 'backendRoot' $BackendRoot $rootSource 'the directory does not exist'
}
$BackendRoot = (Resolve-Path -LiteralPath $BackendRoot).Path
$runPy = Join-Path $BackendRoot 'run.py'
if (-not (Test-Path -LiteralPath $runPy -PathType Leaf)) {
    Stop-Unresolved 'backendRoot' $BackendRoot $rootSource "no run.py in it (looked for $runPy)"
}
Write-Resolved 'backendRoot' $BackendRoot $rootSource

# --------------------------------------------------------------------------- #
# interpreter:
#   -Python > Saved pythonExe > env TESTPLATFORM_PYTHON > platform pythonExe
#   > conda pair (Saved > env > platform.config.json > conda discovery)
#   > shared discovery (conda environment list, PATH)
#
# A value supplied by an explicit layer that does not exist on disk stops the
# launch and names that layer. When no explicit layer says anything, the shared
# resolve-config.ps1 discovery decides; only when it finds nothing either does
# PATH decide -- with a warning, never silently. There is no machine-literal
# conda pair here (the C++ client and setup.ps1 have none either).
# --------------------------------------------------------------------------- #

function Get-CondaLayer {
    # First layer that names a root or an environment, as one pair so a root and
    # an environment from different layers are never mixed by accident.
    $savedRoot = Get-ConfigValue 'condaRoot'
    $savedEnv = Get-ConfigValue 'condaEnv'
    if (-not [string]::IsNullOrWhiteSpace($savedRoot) -or -not [string]::IsNullOrWhiteSpace($savedEnv)) {
        return [pscustomobject]@{ Root = $savedRoot; Env = $savedEnv; Source = 'config file'; Explicit = $true }
    }
    $envRoot = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CONDA_ROOT')
    $envEnv = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CONDA_ENV')
    if (-not [string]::IsNullOrWhiteSpace($envRoot) -or -not [string]::IsNullOrWhiteSpace($envEnv)) {
        return [pscustomobject]@{ Root = $envRoot; Env = $envEnv; Source = 'environment'; Explicit = $true }
    }
    $platformRoot = Get-PlatformValue 'condaRoot'
    $platformEnv = Get-PlatformValue 'condaEnv'
    if (-not [string]::IsNullOrWhiteSpace($platformRoot) -or -not [string]::IsNullOrWhiteSpace($platformEnv)) {
        return [pscustomobject]@{ Root = $platformRoot; Env = $platformEnv; Source = 'platform.config.json'; Explicit = $true }
    }
    $discoveredRoot = Get-CondaInfoBase
    $discoveredEnv = [Environment]::GetEnvironmentVariable('CONDA_DEFAULT_ENV')
    if ($discoveredEnv -eq 'base') { $discoveredEnv = $null }
    if (-not [string]::IsNullOrWhiteSpace($discoveredRoot) -or -not [string]::IsNullOrWhiteSpace($discoveredEnv)) {
        return [pscustomobject]@{ Root = $discoveredRoot; Env = $discoveredEnv; Source = 'conda discovery'; Explicit = $false }
    }
    return $null
}

$pythonExe = $null
$pythonSource = $null
$condaRoot = $null
$condaEnv = $null
$explicitLayer = $true
if (-not [string]::IsNullOrWhiteSpace($Python)) {
    $pythonExe = $Python
    $pythonSource = 'from -Python'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'pythonExe'))) {
    $pythonExe = Get-ConfigValue 'pythonExe'
    $pythonSource = 'from config file (pythonExe)'
} elseif (-not [string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable('TESTPLATFORM_PYTHON'))) {
    $pythonExe = [Environment]::GetEnvironmentVariable('TESTPLATFORM_PYTHON')
    $pythonSource = 'from env TESTPLATFORM_PYTHON'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-PlatformValue 'pythonExe'))) {
    $pythonExe = Get-PlatformValue 'pythonExe'
    $pythonSource = 'from platform.config.json (pythonExe)'
} else {
    $pair = Get-CondaLayer
    if ($null -ne $pair) {
        $condaRoot = $pair.Root
        $condaEnv = $pair.Env
        $condaSource = $pair.Source
        $explicitLayer = $pair.Explicit
        if (-not [string]::IsNullOrWhiteSpace($condaRoot) -and -not [string]::IsNullOrWhiteSpace($condaEnv)) {
            $pythonExe = Join-Path (Join-Path (Join-Path $condaRoot 'envs') $condaEnv) 'python.exe'
            $pythonSource = "from condaRoot+condaEnv ($condaRoot + $condaEnv, $condaSource)"
        } elseif (-not [string]::IsNullOrWhiteSpace($condaRoot)) {
            # condaRoot without condaEnv: the base environment, still a derivation
            # rather than a guess, and named as such.
            $pythonExe = Join-Path $condaRoot 'python.exe'
            $pythonSource = "from condaRoot only, no condaEnv ($condaRoot, $condaSource)"
        }
    } else {
        # No explicit layer and conda is not on PATH. Discover through the same
        # shared resolver setup.ps1 uses: conda's environment list first, then
        # PATH. A conda discovery that is not just PATH is taken here; a plain
        # PATH hit is left to the explicit fallback below so it still prints its
        # warning.
        $discovered = Resolve-PlatformPython -Config $platformConfig -ProbeInstalledCarla
        if (-not [string]::IsNullOrWhiteSpace($discovered.Value) -and $discovered.Source -ne 'PATH') {
            $pythonExe = $discovered.Value
            $pythonSource = "from $($discovered.Source) (shared resolver)"
            $explicitLayer = $false
        }
    }
}

if (-not [string]::IsNullOrWhiteSpace($pythonExe) -and
    -not (Test-Path -LiteralPath $pythonExe -PathType Leaf)) {
    if ($explicitLayer) {
        Stop-Unresolved 'python' $pythonExe $pythonSource `
            'that interpreter does not exist; fix the layer named above (-Python, pythonExe, or condaRoot/condaEnv)'
    }
    # A conda discovery supplied this path but it is not on disk. Say exactly
    # what was missing before falling through, so "why is it running that
    # python?" has an answer in the log rather than being a mystery.
    Write-Host ("  WARNING: conda-discovered interpreter is missing: {0} (condaRoot {1}, condaEnv {2}); run tools\setup.ps1 to record this machine's interpreter" -f `
        $pythonExe, $condaRoot, $condaEnv) -ForegroundColor Yellow
    $pythonExe = $null
    $pythonSource = $null
}

if ([string]::IsNullOrWhiteSpace($pythonExe)) {
    # Last resort, and it announces itself. run.py needs fastapi/uvicorn, so a
    # PATH python is usually the wrong one -- hence the warning, not silence.
    $onPath = Get-Command 'python.exe' -ErrorAction SilentlyContinue
    if ($null -eq $onPath) {
        Stop-Unresolved 'python' '(nothing configured, discovery found no conda environment, python.exe not on PATH)' `
            'no layer supplied a usable interpreter' `
            'pass -Python, or set pythonExe or condaRoot+condaEnv in the config file'
    }
    $pythonExe = $onPath.Source
    $pythonSource = 'from PATH (fallback: no configured interpreter and discovery found none)'
    Write-Host '  WARNING: falling back to python.exe on PATH; it may not have the backend dependencies.' -ForegroundColor Yellow
}
$pythonExe = (Resolve-Path -LiteralPath $pythonExe).Path
Write-Resolved 'python' $pythonExe $pythonSource

# --------------------------------------------------------------------------- #
# endpoint: -Host/-Port > config file > 127.0.0.1:8765
# --------------------------------------------------------------------------- #
if (-not [string]::IsNullOrWhiteSpace($HostName)) {
    $hostSource = 'from -Host'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'host'))) {
    $HostName = Get-ConfigValue 'host'
    $hostSource = 'from config file'
} else {
    $HostName = '127.0.0.1'
    $hostSource = 'built-in default'
}
Write-Resolved 'host' $HostName $hostSource

$platformPort = Get-PlatformValue 'backendPort'
if ($PortNumber -gt 0) {
    $portSource = 'from -Port'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'port'))) {
    $PortNumber = [int](Get-ConfigValue 'port')
    $portSource = 'from config file'
} elseif (-not [string]::IsNullOrWhiteSpace($platformPort) -and
          $platformPort -match '^\d+$' -and [int]$platformPort -gt 0) {
    $PortNumber = [int]$platformPort
    $portSource = 'from platform.config.json (backendPort)'
} else {
    $PortNumber = 8765
    $portSource = 'built-in default'
}
if ($PortNumber -le 0 -or $PortNumber -gt 65535) {
    Stop-Unresolved 'port' "$PortNumber" $portSource 'must be 1..65535'
}
Write-Resolved 'port' "$PortNumber" $portSource

# --------------------------------------------------------------------------- #
# carlaMapsDir / carlaRoot: parameter > config file > layout-derived default
#
# These two are what the backend reads as CARLA_MAPS_DIR / CARLA_ROOT. They used
# to be machine-literal constants inside app/paths.py, reachable only by hand-
# exporting an environment variable, so a backend copied out of the project kept
# reading this machine's Content/Carla/Maps -- "configurable" that did not close.
# --------------------------------------------------------------------------- #
# $PSScriptRoot is <workspace>/Unreal/CarlaUnreal/Source/TestPlatform/Platform/backend,
# so the workspace is six levels up (backend → Platform → TestPlatform → Source →
# CarlaUnreal → Unreal → workspace).
$workspaceRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../../../../..')).Path
$layoutMapsDir = Join-Path $workspaceRoot 'Unreal/CarlaUnreal/Content/Carla/Maps'

# platform.config.json names either the Maps directory directly or the Content
# directory it lives under; both are accepted.
$platformMaps = Get-PlatformValue 'carlaMapsDir'
if ([string]::IsNullOrWhiteSpace($platformMaps)) {
    $platformContent = Get-PlatformValue 'contentDir'
    if (-not [string]::IsNullOrWhiteSpace($platformContent)) {
        $platformMaps = Join-Path $platformContent 'Carla\Maps'
    }
}

if (-not [string]::IsNullOrWhiteSpace($CarlaMapsDir)) {
    $mapsSource = 'from -CarlaMapsDir'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'carlaMapsDir'))) {
    $CarlaMapsDir = Get-ConfigValue 'carlaMapsDir'
    $mapsSource = 'from config file'
} elseif (-not [string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable('TESTPLATFORM_CARLA_MAPS_DIR'))) {
    $CarlaMapsDir = [Environment]::GetEnvironmentVariable('TESTPLATFORM_CARLA_MAPS_DIR')
    $mapsSource = 'from env TESTPLATFORM_CARLA_MAPS_DIR'
} elseif (-not [string]::IsNullOrWhiteSpace($platformMaps)) {
    $CarlaMapsDir = $platformMaps
    $mapsSource = 'from platform.config.json (carlaMapsDir/contentDir)'
} else {
    $CarlaMapsDir = $layoutMapsDir
    $mapsSource = 'built-in default (workspace layout)'
}
# A configured directory that does not exist is worth saying out loud, but it is
# not fatal at launch time: the backend still serves its catalog and reports the
# empty map list, which is the honest answer, and a hard stop here would make a
# panel that cannot start look like a broken launcher.
if (-not (Test-Path -LiteralPath $CarlaMapsDir -PathType Container)) {
    Write-Host ("  WARNING: carlaMapsDir does not exist: {0}  ({1})" -f $CarlaMapsDir, $mapsSource) -ForegroundColor Yellow
}
Write-Resolved 'carlaMapsDir' $CarlaMapsDir $mapsSource

if (-not [string]::IsNullOrWhiteSpace($CarlaRoot)) {
    $carlaRootSource = 'from -CarlaRoot'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'carlaRoot'))) {
    $CarlaRoot = Get-ConfigValue 'carlaRoot'
    $carlaRootSource = 'from config file'
} elseif (-not [string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable('CARLA_ROOT'))) {
    $CarlaRoot = [Environment]::GetEnvironmentVariable('CARLA_ROOT')
    $carlaRootSource = 'from env CARLA_ROOT'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-PlatformValue 'carlaRoot'))) {
    $CarlaRoot = Get-PlatformValue 'carlaRoot'
    $carlaRootSource = 'from platform.config.json (carlaRoot)'
} else {
    $CarlaRoot = $workspaceRoot
    $carlaRootSource = 'built-in default (workspace layout)'
}
if (-not (Test-Path -LiteralPath $CarlaRoot -PathType Container)) {
    Write-Host ("  WARNING: carlaRoot does not exist: {0}  ({1})" -f $CarlaRoot, $carlaRootSource) -ForegroundColor Yellow
}
Write-Resolved 'carlaRoot' $CarlaRoot $carlaRootSource

# --------------------------------------------------------------------------- #
# carlaRpcPort: platform.config.json > env CARLA_PORT > 2000
# What app/paths.py reads as CARLA_PORT when it connects to the simulator.
# --------------------------------------------------------------------------- #
$platformRpcPort = Get-PlatformValue 'carlaRpcPort'
$envRpcPort = [Environment]::GetEnvironmentVariable('CARLA_PORT')
if (-not [string]::IsNullOrWhiteSpace($platformRpcPort) -and
    $platformRpcPort -match '^\d+$' -and [int]$platformRpcPort -gt 0) {
    $carlaRpcPort = [int]$platformRpcPort
    $rpcSource = 'from platform.config.json (carlaRpcPort)'
} elseif (-not [string]::IsNullOrWhiteSpace($envRpcPort) -and
          $envRpcPort -match '^\d+$' -and [int]$envRpcPort -gt 0) {
    $carlaRpcPort = [int]$envRpcPort
    $rpcSource = 'from env CARLA_PORT'
} else {
    $carlaRpcPort = 2000
    $rpcSource = 'built-in default'
}
if ($carlaRpcPort -le 0 -or $carlaRpcPort -gt 65535) {
    Stop-Unresolved 'carlaRpcPort' "$carlaRpcPort" $rpcSource 'must be 1..65535'
}
Write-Resolved 'carlaRpcPort' "$carlaRpcPort" $rpcSource

# --------------------------------------------------------------------------- #
# start (or just report)
# --------------------------------------------------------------------------- #
# run.py reads these at import time (app/paths.py). Set them here rather than
# relying on the caller's environment: the client spawns this through
# Windows Terminal, which does not inherit the editor's environment.
$env:TESTPLATFORM_HOST = $HostName
$env:TESTPLATFORM_PORT = "$PortNumber"
$env:CARLA_MAPS_DIR = $CarlaMapsDir
$env:CARLA_ROOT = $CarlaRoot
$env:CARLA_PORT = "$carlaRpcPort"

if ($Check) {
    # One machine-readable line for automation to assert on. Keep the shape
    # stable: "RESOLVED key=value key=value ...".
    Write-Host ''
    Write-Host ("RESOLVED backendRoot={0} python={1} host={2} port={3} carlaMapsDir={4} carlaRoot={5}" -f `
        $BackendRoot, $pythonExe, $HostName, $PortNumber, $CarlaMapsDir, $CarlaRoot)
    exit 0
}

Write-Host ''
Write-Host "starting: `"$pythonExe`" run.py  (cwd $BackendRoot, endpoint $HostName`:$PortNumber)" -ForegroundColor Cyan
Write-Host ''

# OS-level single-instance guard per port: prevents a second terminal window
# (e.g. a concurrent auto-start or accidental double launch) from racing the
# first backend while Python / preflight / uvicorn is still binding the port.
$launchMutexName = "Local\CarlaTestPlatformBackend_Launch_$PortNumber"
$createdNewMutex = $false
$launchMutex = [System.Threading.Mutex]::new($true, $launchMutexName, [ref]$createdNewMutex)
if (-not $createdNewMutex) {
    $acquired = $false
    try {
        $acquired = $launchMutex.WaitOne(0)
    } catch [System.Threading.AbandonedMutexException] {
        # Previous holder crashed without releasing; we now own the mutex.
        $acquired = $true
    }
    if (-not $acquired) {
        Write-Host "已有另一个 TestPlatform 后端正在端口 $PortNumber 启动或运行（$launchMutexName），自动跳过重复启动。" -ForegroundColor Yellow
        $launchMutex.Dispose()
        exit 0
    }
}

Push-Location -LiteralPath $BackendRoot
try {
    # Foreground, no redirection: the log has to be readable in this window,
    # which is how the operator sees a traceback instead of a silent exit.
    & $pythonExe 'run.py'
    $code = $LASTEXITCODE
} finally {
    Pop-Location
    try {
        $launchMutex.ReleaseMutex()
    } catch {
    }
    $launchMutex.Dispose()
}
exit $code
