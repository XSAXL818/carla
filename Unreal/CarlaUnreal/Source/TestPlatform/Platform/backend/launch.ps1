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
      2. the -Config JSON file     backendRoot / pythonExe / condaRoot / condaEnv / host / port
                                   carlaRoot / carlaMapsDir
      3. this script's own default backendRoot = $PSScriptRoot; host 127.0.0.1; port 8765
                                   carlaRoot / carlaMapsDir derived from the workspace layout

    The interpreter is derived in this order (each layer says so in the output):

      -Python  >  pythonExe  >  condaRoot + condaEnv ("<condaRoot>/envs/<env>/python.exe")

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

Write-Host ''
Write-Host 'CARLA TestPlatform backend launch' -ForegroundColor White
Write-Host ("  config file  = {0}  ({1})" -f $(if ([string]::IsNullOrWhiteSpace($Config)) { '(none)' } else { $Config }), $configSource) -ForegroundColor DarkGray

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
# interpreter: -Python > pythonExe > condaRoot+condaEnv > PATH (said out loud)
#
# A value supplied by -Python / pythonExe / condaRoot+condaEnv that does not
# exist on disk stops the launch and names the layer. Only when *no* layer says
# anything is the built-in default (this project's conda) tried, and only when
# that is missing too does PATH decide -- with a warning, never silently.
# --------------------------------------------------------------------------- #
$builtinCondaRoot = 'C:/SoftWare/MiniConda'
$builtinCondaEnv = 'chat_carla'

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
} else {
    $condaRoot = Get-ConfigValue 'condaRoot'
    $condaEnv = Get-ConfigValue 'condaEnv'
    if ([string]::IsNullOrWhiteSpace($condaRoot) -and [string]::IsNullOrWhiteSpace($condaEnv)) {
        # Layer 4: this project's built-in default. Named as a default, not as
        # configuration, so an operator reading the block knows nothing set it.
        $condaRoot = $builtinCondaRoot
        $condaEnv = $builtinCondaEnv
        $explicitLayer = $false
        $condaSource = 'built-in default'
    } else {
        $condaSource = 'from config file'
    }
    if (-not [string]::IsNullOrWhiteSpace($condaRoot) -and -not [string]::IsNullOrWhiteSpace($condaEnv)) {
        $pythonExe = Join-Path (Join-Path (Join-Path $condaRoot 'envs') $condaEnv) 'python.exe'
        $pythonSource = "from condaRoot+condaEnv ($condaRoot + $condaEnv, $condaSource)"
    } elseif (-not [string]::IsNullOrWhiteSpace($condaRoot)) {
        # condaRoot without condaEnv: the base environment, still a derivation
        # rather than a guess, and named as such.
        $pythonExe = Join-Path $condaRoot 'python.exe'
        $pythonSource = "from condaRoot only, no condaEnv ($condaRoot, $condaSource)"
    }
}

if (-not [string]::IsNullOrWhiteSpace($pythonExe) -and
    -not (Test-Path -LiteralPath $pythonExe -PathType Leaf)) {
    if ($explicitLayer) {
        Stop-Unresolved 'python' $pythonExe $pythonSource `
            'that interpreter does not exist; fix the layer named above (-Python, pythonExe, or condaRoot/condaEnv)'
    }
    # The built-in default conda is not installed here. Say exactly what was
    # missing before falling through, so "why is it running that python?" has
    # an answer in the log rather than being a mystery.
    Write-Host ("  WARNING: built-in default interpreter is missing: {0} (condaRoot {1}, condaEnv {2})" -f `
        $pythonExe, $condaRoot, $condaEnv) -ForegroundColor Yellow
    $pythonExe = $null
    $pythonSource = $null
}

if ([string]::IsNullOrWhiteSpace($pythonExe)) {
    # Last resort, and it announces itself. run.py needs fastapi/uvicorn, so a
    # PATH python is usually the wrong one -- hence the warning, not silence.
    $onPath = Get-Command 'python.exe' -ErrorAction SilentlyContinue
    if ($null -eq $onPath) {
        Stop-Unresolved 'python' '(nothing configured, no built-in default on disk, python.exe not on PATH)' `
            'no layer supplied a usable interpreter' `
            'pass -Python, or set pythonExe or condaRoot+condaEnv in the config file'
    }
    $pythonExe = $onPath.Source
    $pythonSource = 'from PATH (fallback: no configured interpreter, built-in default missing)'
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

if ($PortNumber -gt 0) {
    $portSource = 'from -Port'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'port'))) {
    $PortNumber = [int](Get-ConfigValue 'port')
    $portSource = 'from config file'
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

if (-not [string]::IsNullOrWhiteSpace($CarlaMapsDir)) {
    $mapsSource = 'from -CarlaMapsDir'
} elseif (-not [string]::IsNullOrWhiteSpace((Get-ConfigValue 'carlaMapsDir'))) {
    $CarlaMapsDir = Get-ConfigValue 'carlaMapsDir'
    $mapsSource = 'from config file'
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
} else {
    $CarlaRoot = $workspaceRoot
    $carlaRootSource = 'built-in default (workspace layout)'
}
if (-not (Test-Path -LiteralPath $CarlaRoot -PathType Container)) {
    Write-Host ("  WARNING: carlaRoot does not exist: {0}  ({1})" -f $CarlaRoot, $carlaRootSource) -ForegroundColor Yellow
}
Write-Resolved 'carlaRoot' $CarlaRoot $carlaRootSource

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

Push-Location -LiteralPath $BackendRoot
try {
    # Foreground, no redirection: the log has to be readable in this window,
    # which is how the operator sees a traceback instead of a silent exit.
    & $pythonExe 'run.py'
    $code = $LASTEXITCODE
} finally {
    Pop-Location
}
exit $code
