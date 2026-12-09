#requires -Version 7.0
<#
.SYNOPSIS
    One-shot entry point for the CARLA test platform: backend + UE client.

.DESCRIPTION
    Opens the FastAPI backend in a split pane of the current Windows Terminal
    window (or a log file when Windows Terminal is not usable), waits until
    GET /health answers, then starts the UE client. The panel polls the backend
    the moment it comes up, so the backend is always proven healthy first.

    One UE client at a time: the editor is a singleton and a second instance
    blocks both. An existing UnrealEditor / CarlaUnreal / CarlaUnreal-Win64-Shipping
    process is reported as an error instead of being killed; -KillExisting is the
    explicit opt-in that prints each one (pid / start time / path) and ends it.
    This script starts the client itself (it does not run
    run-editor-lowquality.ps1), so the switch is applied here, not forwarded.

    Exiting this script does NOT stop the backend (the panel keeps polling it).
    The stop switch is -Stop.

.PARAMETER Client
    package = the shipping build under Build/Package (default, fast)
    editor  = UnrealEditor.exe -game (engine default quality unless -LowQuality)

.PARAMETER Screen
    r.ScreenPercentage override for -Client editor only (0 = keep engine default,
    or 70 when -LowQuality is set without -Screen).

.PARAMETER LowQuality
    For -Client editor: apply the lowest-quality cvars from
    Docs/LOW-QUALITY-LAUNCH.md instead of the engine's default quality.

.PARAMETER NoClient
    Backend only. Useful when the client is already running or being debugged.

.PARAMETER Config
    The backend launch configuration JSON (same file the UE client writes to
    Saved/TestPlatform/backend.json). Default: that path when it exists. The
    backend is started through Platform/backend/launch.ps1 with this file, which
    is the same path the client uses -- one launch path, two entry points.

.PARAMETER Stop
    Stop the backend listening on the -Backend endpoint, then exit.

.PARAMETER KillExisting
    Kill an already running UE client (UnrealEditor / UnrealEditor-Cmd /
    CarlaUnreal / CarlaUnreal-Win64-Shipping) before starting one, after
    printing each process's pid, start time and path. Without it such a process
    is an error (exit 1): an open editor may hold unsaved work. Ignored, with a
    note, under -Check, which starts nothing and kills nothing.

.EXAMPLE
    pwsh -NoProfile -File run-platform.ps1
    pwsh -NoProfile -File run-platform.ps1 -Client editor
    pwsh -NoProfile -File run-platform.ps1 -Client editor -ResX 1600 -ResY 900 -Screen 50
    pwsh -NoProfile -File run-platform.ps1 -NoClient
    pwsh -NoProfile -File run-platform.ps1 -Stop
    pwsh -NoProfile -File run-platform.ps1 -Client editor -KillExisting

.NOTES
    Paths are resolved through lib\resolve-config.ps1: command line > environment
    variable > platform.config.json at the repository root > discovery (repository
    layout, .uproject EngineAssociation -> registry) > built-in layout defaults.
    A value that wins but does not exist is a hard error naming its layer.

    Environment variables: CARLA_ROOT, TESTPLATFORM_PROJECT,
    TESTPLATFORM_UE_ENGINE, TESTPLATFORM_PACKAGE_EXE, TESTPLATFORM_BACKEND_DIR,
    TESTPLATFORM_LOG_DIR, and TESTPLATFORM_WT (a launcher path, or "none" to
    force the log-file fallback). The interpreter and the other backend paths are
    resolved by launch.ps1 from the same layers.
#>
[CmdletBinding()]
param(
    [ValidateSet('editor', 'package')]
    [string]$Client = 'package',

    [int]$ResX = 1280,
    [int]$ResY = 720,

    # editor only: r.ScreenPercentage override (0 = engine default, or 70 with -LowQuality)
    [int]$Screen = 0,

    # editor only: opt in to the lowest-quality cvars from Docs/LOW-QUALITY-LAUNCH.md
    [switch]$LowQuality,

    [string]$Backend = 'http://127.0.0.1:8765',

    # The backend launch configuration. Empty = use Saved/TestPlatform/backend.json
    # when the UE client has written it, otherwise launch.ps1's own defaults.
    [string]$Config = '',

    # empty = the project/package default map (the entry level with the panel).
    # A short name is expanded against Config\DefaultGame.ini's +EntryMaps before
    # it reaches the engine; a name the engine cannot resolve is reported before
    # launch instead of silently becoming the default map.
    [string]$Map = '',

    [switch]$ForceUI,
    [switch]$NoClient,
    [switch]$Stop,

    # kill an already running UE client before starting one (off by default:
    # an open editor may hold unsaved work, so it is reported instead). Same
    # switch and meaning as run-editor-lowquality.ps1's; this script applies it
    # itself before Start-Process, it does not forward it anywhere.
    [switch]$KillExisting,

    # how long to wait for the client's readiness marker before giving up on it
    # (the client keeps running either way)
    [int]$ReadyTimeoutSeconds = 300,

    # how long to wait for the backend to answer /health after starting it
    [int]$BackendTimeoutSeconds = 45,

    # explicit engine override; otherwise platform.config.json, the environment,
    # the .uproject association registry entry, or a common install directory decide.
    [string]$EnginePath = '',

    # resolve and print every path, then exit without starting anything
    [switch]$Check
)

$ErrorActionPreference = 'Continue'

# Shared config/env/discovery resolver, also used by setup.ps1, launch.ps1 and
# run-editor-lowquality.ps1. Paths are never machine literals.
. (Join-Path $PSScriptRoot 'lib\resolve-config.ps1')
. (Join-Path $PSScriptRoot 'lib\quality.ps1')

# --------------------------------------------------------------------------- #
# output helpers
# --------------------------------------------------------------------------- #
function Write-Step([string]$Text) { Write-Host "== $Text" -ForegroundColor Cyan }
function Write-Ok([string]$Text) { Write-Host "   $Text" -ForegroundColor Green }
function Write-Info([string]$Text) { Write-Host "   $Text" -ForegroundColor DarkGray }
function Write-Note([string]$Text) { Write-Host "   $Text" -ForegroundColor Yellow }
function Stop-Here([string]$Text) {
    Write-Host "   $Text" -ForegroundColor Red
    exit 1
}

# --------------------------------------------------------------------------- #
# path resolution: default for this machine, overridable by an env var
# --------------------------------------------------------------------------- #
# Walk up from this script to the CARLA checkout (the directory that holds both
# PythonAPI/ and Unreal/), so the repository can move without editing the script.
function Find-RepoRoot {
    $dir = $PSScriptRoot
    for ($i = 0; $i -lt 8 -and -not [string]::IsNullOrEmpty($dir); $i++) {
        if ((Test-Path (Join-Path $dir 'PythonAPI')) -and (Test-Path (Join-Path $dir 'Unreal'))) {
            return $dir
        }
        $parent = Split-Path $dir -Parent
        if ($parent -eq $dir) { break }
        $dir = $parent
    }
    return $null
}

function Resolve-Setting {
    param(
        [Parameter(Mandatory)][string]$EnvName,
        [Parameter(Mandatory)][string]$Default,
        [Parameter(Mandatory)][string]$Label
    )
    $value = [Environment]::GetEnvironmentVariable($EnvName)
    if (-not [string]::IsNullOrWhiteSpace($value)) {
        return [pscustomobject]@{ Label = $Label; Value = $value; Source = "环境变量 $EnvName"; EnvName = $EnvName }
    }
    return [pscustomobject]@{ Label = $Label; Value = $Default; Source = '默认值'; EnvName = $EnvName }
}

function Assert-ExistingFile {
    param($Setting, [string]$Kind = '文件')
    if (-not (Test-Path -LiteralPath $Setting.Value)) {
        throw (Format-Missing $Setting)
    }
    return $Setting.Value
}

# One message shape for every missing path: what is missing, the exact path, and
# where the value came from. The "override it" hint is only useful when the value
# is the built-in default - repeating it back at someone who already set the
# variable is noise.
function Format-Missing($Setting) {
    if ($Setting.Source -eq '默认值') {
        return "缺少$($Setting.Label)：$($Setting.Value)（内置默认值；可用环境变量 $($Setting.EnvName) 覆盖）"
    }
    return "缺少$($Setting.Label)：$($Setting.Value)（来自 $($Setting.Source)）"
}

function Assert-ExistingDir {
    param($Setting)
    if (-not (Test-Path -LiteralPath $Setting.Value -PathType Container)) {
        throw (Format-Missing $Setting)
    }
    return $Setting.Value
}

# --------------------------------------------------------------------------- #
# backend endpoint
# --------------------------------------------------------------------------- #
# Same normalisation as run-editor-lowquality.ps1 / FTestPlatformApi::RootUrl():
# trim, add http:// when the scheme is missing, drop the trailing slash. A value
# that is not an absolute URL with a host stops the launch instead of silently
# probing an endpoint that was never asked for.
function ConvertTo-BackendUrl {
    param([string]$Url)
    $text = "$Url".Trim()
    if (-not $text.Contains('://')) { $text = "http://$text" }
    $text = $text.TrimEnd('/')
    if ([string]::IsNullOrWhiteSpace($text) -or $text.EndsWith(':')) {
        throw "invalid -Backend value: '$Url'"
    }
    return $text
}

function Get-BackendPaneProcess {
    # The pane that our launch created, identified by the endpoint it was told to
    # bind. Matched on the port as well, so a pane left over from a run against a
    # different port is never mistaken for ours. CIM rather than Get-Process:
    # its CommandLine is readable for other users' and elevated processes too.
    #
    # The pane runs launch.ps1 now (not run.py directly); the run.py alternative
    # keeps a pane started by an older build findable for -Stop.
    param([int]$Port)
    return @(Get-CimInstance Win32_Process -Filter "Name='cmd.exe'" -ErrorAction SilentlyContinue |
        Where-Object {
            ($_.CommandLine -like '*launch.ps1*' -or $_.CommandLine -like '*run.py*') -and
            $_.CommandLine -like "*TESTPLATFORM_PORT=$Port*"
        })
}

function Test-BackendHealthy {
    param([string]$Url, [int]$TimeoutSeconds = 3)
    try {
        $response = Invoke-WebRequest "$Url/health" -TimeoutSec $TimeoutSeconds -ErrorAction Stop
        return ($response.StatusCode -eq 200)
    } catch {
        return $false
    }
}

function Wait-BackendHealthy {
    # Fails as soon as the pane process that was supposed to bring the backend up
    # has gone: waiting the full timeout for a process that is already dead only
    # hides the reason. -Port 0 skips that check (used when the backend was not
    # started by a pane). PaneGraceSeconds covers the gap between "wt.exe
    # returned" and "the pane's cmd.exe exists" - checking before that would call
    # a healthy launch dead.
    param([string]$Url, [int]$TimeoutSeconds, [int]$Port = 0, [int]$PaneGraceSeconds = 0)
    $start = Get-Date
    $deadline = $start.AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        if (Test-BackendHealthy $Url 2) { return $true }
        if ($Port -gt 0 -and ((Get-Date) - $start).TotalSeconds -ge $PaneGraceSeconds -and
            (Get-BackendPaneProcess -Port $Port).Count -eq 0) {
            return $false
        }
        Start-Sleep -Milliseconds 750
    }
    return $false
}

# --------------------------------------------------------------------------- #
# process helpers
# --------------------------------------------------------------------------- #
$UeProcessNames = @('UnrealEditor', 'UnrealEditor-Cmd', 'CarlaUnreal', 'CarlaUnreal-Win64-Shipping')

function Get-UeProcesses {
    return @(Get-Process -Name $UeProcessNames -ErrorAction SilentlyContinue)
}

function Format-UeProcessLine([System.Diagnostics.Process]$Process) {
    # StartTime and Path throw for a process this user may not open (another
    # user's, or elevated), so each one is guarded instead of aborting the report.
    $started = '(无法读取)'
    try { $started = $Process.StartTime.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
    $path = '(无法读取)'
    try { $path = $Process.Path } catch { }
    return ("{0} pid {1} 启动时间 {2} 路径 {3}" -f $Process.ProcessName, $Process.Id, $started, $path)
}

function Get-ListenerPids {
    param([int]$Port)
    $found = @()
    # Get-NetTCPConnection is the precise source but is not available everywhere;
    # netstat is the fallback and both are unioned so neither alone decides.
    $conns = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
    if ($conns) { $found += @($conns | ForEach-Object { $_.OwningProcess }) }
    # Anchored on the local-address column: a bare "[:.]8765" would also match a
    # foreign address whose port happens to be 8765.
    $lines = & netstat -ano -p TCP 2>$null
    foreach ($line in @($lines)) {
        if ($line -match "^\s*TCP\s+\S+[:.]$Port\s+\S+\s+LISTENING\s+(\d+)\s*$") {
            $found += [int]$Matches[1]
        }
    }
    return @($found | Where-Object { $_ -gt 0 } | Sort-Object -Unique)
}

function Wait-ClientExit {
    param([string]$Pid_, [string[]]$Names)
    # The shipping bootstrap CarlaUnreal.exe hands off to
    # CarlaUnreal-Win64-Shipping.exe and exits, so the pid alone is not enough.
    while ($true) {
        $alive = $null -ne (Get-Process -Id $Pid_ -ErrorAction SilentlyContinue)
        if (-not $alive -and $Names.Count -gt 0) {
            $alive = @(Get-Process -Name $Names -ErrorAction SilentlyContinue).Count -gt 0
        }
        if (-not $alive) { return }
        Start-Sleep -Seconds 1
    }
}

# --------------------------------------------------------------------------- #
# backend: pane / log-file fallback / stop
# --------------------------------------------------------------------------- #
function Find-WtExe {
    # Testing knob: TESTPLATFORM_WT=<path> points at a specific launcher, and
    # TESTPLATFORM_WT=none forces the "no Windows Terminal" path so the log-file
    # fallback can be exercised on a machine that does have wt.exe.
    $override = [Environment]::GetEnvironmentVariable('TESTPLATFORM_WT')
    if (-not [string]::IsNullOrWhiteSpace($override)) {
        if ($override -eq 'none') { return $null }
        if (Test-Path -LiteralPath $override) { return $override }
        Write-Note "TESTPLATFORM_WT 指向的启动器不存在：$override（按没有 wt.exe 处理）"
        return $null
    }
    $alias = Join-Path $env:LOCALAPPDATA 'Microsoft\WindowsApps\wt.exe'
    if (Test-Path -LiteralPath $alias) { return $alias }
    $command = Get-Command wt.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    return $null
}

function Start-BackendInPane {
    param(
        [string]$Wt, [string]$Title, [string]$Dir, [string]$LaunchScript,
        [string]$ConfigFile, [string]$Host_, [int]$Port, [string]$LogDir
    )
    # Inside Windows Terminal, "-w 0" is this window: the backend lands beside
    # this tab. Outside it (a plain console, or a script run by another host)
    # there is no "this window", so ask for one of its own rather than dropping
    # the pane into whichever window happened to be last used.
    if (-not [string]::IsNullOrWhiteSpace($env:WT_SESSION)) {
        $verb = '-w 0 split-pane'
    } else {
        $verb = '-w -1 new-tab'
    }
    # The launch itself is launch.ps1's job (the same script the UE client runs),
    # so this pane only carries what launch.ps1 cannot derive for itself: which
    # config file, and which endpoint to bind.
    #
    # wt.exe is an execution alias: it hands the request to the already running
    # WindowsTerminal.exe and exits 0 whatever happens. That terminal does not
    # inherit this process's environment, so both values go on the command line.
    #
    # The endpoint is passed as -Host/-Port rather than through TESTPLATFORM_HOST/
    # PORT: this script's -Backend is the authority for the endpoint, and an
    # explicit parameter is the layer that outranks the config file's own host and
    # port. (Handing it over as an environment variable would instead make the
    # config file win, because launch.ps1 does not read those as a layer.)
    #
    # The config path travels in TESTPLATFORM_LAUNCH_CONFIG rather than as
    # "-Config <path>": wt re-tokenises the line and strips one level of quotes,
    # so a path with a space in it cannot survive as a quoted argument (verified
    # on this machine). An environment value keeps its spaces.
    # No spaces around "&&": "set X=1 && ..." would put the space in the value.
    $envPrefix = "chcp 65001>nul"
    if (-not [string]::IsNullOrWhiteSpace($ConfigFile)) {
        $envPrefix += "&&set TESTPLATFORM_LAUNCH_CONFIG=$ConfigFile"
    }
    # launch.ps1 is invoked by bare name from -d <backend dir>: that is what keeps
    # a quoted path out of the command line entirely.
    $inner = "$envPrefix&&pwsh -NoProfile -ExecutionPolicy Bypass -File launch.ps1 -Host $Host_ -Port $Port"
    # One pre-quoted string, not an array: Start-Process joins an array with
    # single spaces and adds no quotes, so the space inside the title would
    # split the command line. wt.exe then exits 0 without opening anything -
    # a silent no-op, which is exactly what the first version did.
    $wtLine = '{0} --title "{1}" --suppressApplicationTitle -d "{2}" cmd /k "{3}"' -f $verb, $Title, $Dir, $inner
    # wt's own stdio goes to a file: the pane inherits whatever handles wt has,
    # and a pane holding this script's stdout open would keep a caller that
    # captures our output (a wrapper, a CI step) waiting after we have exited.
    New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
    $wtLog = Join-Path $LogDir 'wt-launch.log'
    Start-Process -FilePath $Wt -ArgumentList $wtLine `
        -RedirectStandardOutput $wtLog -RedirectStandardError "$wtLog.err" | Out-Null
    return $verb
}

function Start-BackendHeadless {
    param([string]$Dir, [string]$LaunchScript, [string]$ConfigFile,
          [string]$Host_, [int]$Port, [string]$LogDir)
    New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $outLog = Join-Path $LogDir "backend-$stamp.out.log"
    $errLog = Join-Path $LogDir "backend-$stamp.err.log"
    # Still launch.ps1, only without a visible pane: the resolution logic (which
    # interpreter, which backend root) must not fork into a second copy here.
    # -Host/-Port are explicit parameters for the same reason as in the pane:
    # this script's -Backend outranks whatever host/port the config file carries.
    $previousConfig = $env:TESTPLATFORM_LAUNCH_CONFIG
    if (-not [string]::IsNullOrWhiteSpace($ConfigFile)) {
        $env:TESTPLATFORM_LAUNCH_CONFIG = $ConfigFile
    }
    $pwshExe = (Get-Command pwsh.exe -ErrorAction SilentlyContinue).Source
    if ([string]::IsNullOrWhiteSpace($pwshExe)) { $pwshExe = 'pwsh.exe' }
    try {
        $process = Start-Process -FilePath $pwshExe `
            -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $LaunchScript,
                            '-Host', $Host_, '-Port', "$Port") `
            -WorkingDirectory $Dir -WindowStyle Hidden `
            -RedirectStandardOutput $outLog -RedirectStandardError $errLog -PassThru
    } finally {
        $env:TESTPLATFORM_LAUNCH_CONFIG = $previousConfig
    }
    return [pscustomobject]@{ Process = $process; StdOut = $outLog; StdErr = $errLog }
}

function Stop-Backend {
    param([string]$Url, [int]$Port)
    Write-Step "停止后端 $Url"
    $targets = @(Get-ListenerPids -Port $Port)
    foreach ($targetPid in $targets) {
        $process = Get-Process -Id $targetPid -ErrorAction SilentlyContinue
        if (-not $process) { continue }
        if ($process.ProcessName -notlike 'python*') {
            Write-Note "跳过 pid $targetPid（$($process.ProcessName)）：不是 python，端口 $Port 被别的程序占着"
            continue
        }
        Stop-Process -Id $targetPid -Force -ErrorAction SilentlyContinue
        Write-Ok "已停止 pid $targetPid（$($process.ProcessName)）"
    }
    if ($targets.Count -eq 0) {
        Write-Ok "端口 $Port 上没有监听进程，后端本来就没在跑"
    }
    Start-Sleep -Milliseconds 800

    # The pane's cmd /k outlives its python by design (it exists so a traceback
    # stays readable). Left behind after -Stop it is just a window titled
    # "CARLA 后端" that serves nothing, so it goes too.
    $panes = @(Get-BackendPaneProcess -Port $Port)
    foreach ($pane in $panes) {
        Stop-Process -Id $pane.ProcessId -Force -ErrorAction SilentlyContinue
        Write-Ok "已关闭后端分栏（cmd pid $($pane.ProcessId)）"
    }

    $left = @(Get-ListenerPids -Port $Port)
    if ($left.Count -gt 0) {
        Write-Note "端口 $Port 仍被占用：$($left -join ', ')"
    } elseif (Test-BackendHealthy $Url 2) {
        Write-Note "$Url/health 仍然应答，后端可能由另一个进程提供（不在端口 $Port 上）"
    } else {
        Write-Ok "端口 $Port 已释放，$Url/health 不再应答"
    }
}

# --------------------------------------------------------------------------- #
# main
# --------------------------------------------------------------------------- #
# The repo-root config is read before the endpoint is normalised: backendPort in
# this file is the default when -Backend was not given explicitly.
$earlyRepoRoot = Find-RepoRoot
$platformInfo = Get-PlatformConfigInfo -RepoRoot $earlyRepoRoot
$platformConfig = $null
try {
    $platformConfig = Read-PlatformConfig -Info $platformInfo
} catch {
    Stop-Here ("平台配置文件错误：{0}" -f $_.Exception.Message)
}
if (-not $PSBoundParameters.ContainsKey('Backend')) {
    $configuredPort = Get-PlatformConfigValue $platformConfig 'backendPort'
    # 0 means "not configured" (the example file ships 0), not port zero.
    if (-not [string]::IsNullOrWhiteSpace($configuredPort) -and
        $configuredPort -match '^\d+$' -and [int]$configuredPort -gt 0) {
        $Backend = "http://127.0.0.1:$configuredPort"
    }
}

$backendUrl = $null
try {
    $backendUrl = ConvertTo-BackendUrl $Backend
    $backendUri = $null
    if (-not [System.Uri]::TryCreate($backendUrl, [System.UriKind]::Absolute, [ref]$backendUri) -or
        -not $backendUri.IsAbsoluteUri -or $backendUri.Host -eq '') {
        throw "invalid -Backend value: '$Backend'"
    }
} catch {
    Stop-Here $_.Exception.Message
}
$backendHost = $backendUri.Host
$backendPort = $backendUri.Port

if ($Stop) {
    # -Check promises to change nothing ("resolve and print, start nothing"), and
    # -Stop ends the backend. Given together they would make -Check kill a
    # process, so the combination is rejected before Stop-Backend is reached.
    if ($Check) {
        Stop-Here '-Check 与 -Stop 一起给没有意义：-Check 只解析并上报，-Stop 会停止后端。请只给其中一个。'
    }
    Stop-Backend -Url $backendUrl -Port $backendPort
    exit 0
}

Write-Host ''
Write-Host "CARLA 测试平台" -ForegroundColor White
Write-Host "  后端 $backendUrl   客户端 $Client" -ForegroundColor DarkGray

# ---- 1. resolve every path up front, so a missing piece fails before anything starts
$repoRootSetting = Resolve-Setting -EnvName 'CARLA_ROOT' -Default (Find-RepoRoot) -Label 'CARLA 仓库根'
if ([string]::IsNullOrWhiteSpace($repoRootSetting.Value)) {
    Stop-Here '找不到 CARLA 仓库根（从脚本位置向上没有同时含 PythonAPI 与 Unreal 的目录）；请设置环境变量 CARLA_ROOT'
}
$repoRoot = $repoRootSetting.Value
$ueRoot = Join-Path $repoRoot 'Unreal\CarlaUnreal'
$platformRoot = Join-Path $ueRoot 'Source\TestPlatform\Platform'

# No Python setting here any more: the interpreter is resolved by launch.ps1 from
# the same layers the UE client uses (parameter > environment > config > default).
# Duplicating it in this script is what made the terminal entry and the in-client
# start drift apart.
$uproject = Find-PlatformUproject -RepoRoot $repoRoot
$defaultProject = if (-not [string]::IsNullOrWhiteSpace($uproject)) {
    $uproject
} else {
    Join-Path $ueRoot 'CarlaUnreal.uproject'
}
$projectSetting = Resolve-Setting -EnvName 'TESTPLATFORM_PROJECT' `
    -Default $defaultProject -Label 'UE 工程文件'

# -EnginePath > TESTPLATFORM_UE_ENGINE > platform.config.json enginePath > the
# .uproject EngineAssociation registry entry > common install dirs. A value from
# one of the first three that is missing on disk stops here; it never silently
# becomes a different engine.
$engineResolved = Resolve-PlatformEngine -CliPath $EnginePath -RepoRoot $repoRoot `
    -Uproject $defaultProject -Config $platformConfig
if (-not $engineResolved.Exists) {
    Stop-Here ("缺少编辑器二进制：{0}（来自 {1}）；修正该值或运行 tools\setup.ps1" -f `
        $engineResolved.Executable, $engineResolved.Source)
}
$engineSetting = [pscustomobject]@{
    Label   = '编辑器二进制'
    Value   = $engineResolved.Executable
    Source  = $engineResolved.Source
    EnvName = 'TESTPLATFORM_UE_ENGINE'
}
$packageSetting = Resolve-Setting -EnvName 'TESTPLATFORM_PACKAGE_EXE' `
    -Default (Join-Path $repoRoot 'Build\Package\Carla-1.0-Win64-Shipping\CarlaUnreal.exe') -Label '发行版客户端'
$backendDirSetting = Resolve-Setting -EnvName 'TESTPLATFORM_BACKEND_DIR' `
    -Default (Join-Path $platformRoot 'backend') -Label '后端目录'

# The backend launch configuration: the file the UE client writes when it starts
# the backend, or the one -Config names. Its absence is not an error -- launch.ps1
# then falls back to its own defaults -- but which file is in play is printed,
# because "the client is configured one way and this script another" is exactly
# the split this shares the launch path to avoid.
$configFile = $Config
if ([string]::IsNullOrWhiteSpace($configFile)) {
    $clientConfig = Join-Path $ueRoot 'Saved\TestPlatform\backend.json'
    if (Test-Path -LiteralPath $clientConfig) { $configFile = $clientConfig }
}

$logDirSetting = Resolve-Setting -EnvName 'TESTPLATFORM_LOG_DIR' `
    -Default (Join-Path $platformRoot 'runs\launcher') -Label '启动器日志目录'

try {
    $backendDir = Assert-ExistingDir $backendDirSetting
    if (-not (Test-Path -LiteralPath (Join-Path $backendDir 'run.py'))) {
        throw "缺少后端入口：$(Join-Path $backendDir 'run.py')（目录来自 $($backendDirSetting.Source)）"
    }
    # launch.ps1 is the single launch path (the UE client runs the same script);
    # a backend directory without it cannot be started, so say so here rather
    # than failing later with a missing-script error in a pane.
    $launchScript = Join-Path $backendDir 'launch.ps1'
    if (-not (Test-Path -LiteralPath $launchScript)) {
        throw "缺少启动脚本：$launchScript（后端目录来自 $($backendDirSetting.Source)）"
    }
    if ([string]::IsNullOrWhiteSpace((Get-Command pwsh.exe -ErrorAction SilentlyContinue).Source)) {
        throw '找不到 PowerShell 7（pwsh.exe）：launch.ps1 需要它。装 PowerShell 7 后重试。'
    }
    $clientExe = $null
    $project = $null
    if (-not $NoClient) {
        if ($Client -eq 'editor') {
            $project = Assert-ExistingFile $projectSetting
            $clientExe = Assert-ExistingFile $engineSetting
        } else {
            $clientExe = Assert-ExistingFile $packageSetting
        }
    }
} catch {
    Stop-Here $_.Exception.Message
}
$logDir = $logDirSetting.Value

# Entry-map resolution, shared with run-editor-lowquality.ps1 through
# lib/resolve-config.ps1. A whitelisted short name is forwarded to the engine as
# the whitelist's full package path, because the engine cannot resolve the short
# name itself: it logs "Can't Find URL" and reverts to the Default URL, which is
# the project default map. Both client branches forward the resolved value, never
# the raw -Map token.
$projectRoot = Split-Path -Parent $projectSetting.Value
$entryMaps = @(Get-EntryMaps -ProjectRoot $projectRoot)
$resolvedMap = if ($Map -eq '') { '' } else { Resolve-EntryMapPackage -Name $Map -EntryMaps $entryMaps }
$mapIsPackagePath = $resolvedMap -ne '' -and $resolvedMap.StartsWith('/')

# Where the engine lands when it cannot use -Map: the project default map. It is
# read rather than assumed, because the panel gate (FTestPlatformModule::
# IsEntryMap) is decided from the world that loaded, not from the -Map string.
$defaultMapPackage = ''
$engineIni = Join-Path $projectRoot 'Config\DefaultEngine.ini'
if (Test-Path -LiteralPath $engineIni) {
    $defaultMapHit = Select-String -Path $engineIni -Pattern '^\s*GameDefaultMap\s*=\s*(\S.*?)\s*$' |
        Select-Object -First 1
    if ($defaultMapHit) {
        $defaultMapPackage = ConvertTo-MapPackageName $defaultMapHit.Matches[0].Groups[1].Value
    }
}
$panelOnDefaultMap = $defaultMapPackage -ne '' -and
    (Test-EntryMapName -Name $defaultMapPackage -EntryMaps $entryMaps)

# No -Map means the project default map; so does a -Map the engine will discard,
# because the world that loads is then the same fallback map. A short name
# (-Map L_TestPlatformEntry) matches the full +EntryMaps package path. The panel
# gate lives in the editor build, so the package client reports no verdict.
$panelExpected = $null
if ($Client -eq 'editor' -and -not [string]::IsNullOrWhiteSpace($projectSetting.Value)) {
    $panelExpected = if ($ForceUI) {
        $true
    } elseif ($Map -eq '' -or -not $mapIsPackagePath) {
        $panelOnDefaultMap
    } else {
        Test-EntryMapName -Name $resolvedMap -EntryMaps $entryMaps
    }
}

# The engine cannot resolve a -Map that is not a package path; say so before
# anything is launched, because the run silently becomes the default map.
if ($Map -ne '' -and -not $mapIsPackagePath) {
    $fallbackText = if ($defaultMapPackage -eq '') {
        'the engine default map (GameDefaultMap is not set in Config\DefaultEngine.ini)'
    } else {
        $defaultMapPackage
    }
    Write-Host ("WARNING: -Map '{0}' is not a package path (/Game/...) and matches no +EntryMaps entry." -f $Map) `
        -ForegroundColor Yellow
    Write-Host ("WARNING: the engine cannot resolve that name - it logs ""Can't Find URL"" and reverts to the project default map ({0}), so this run will NOT be on '{1}'." -f `
        $fallbackText, $Map) -ForegroundColor Yellow
    Write-Host ("WARNING: usable names: {0} (or any full /Game/... package path)." -f `
        ((@($entryMaps) | ForEach-Object { "'$(ConvertTo-MapPackageName $_)'" }) -join ', ')) -ForegroundColor Yellow
}

# How the map and the panel verdict are spelled in the report lines: never the
# bare "off (not an entry map)" when the engine is going to fall back to an entry
# map, because that is exactly the mismatch this reporting used to hide.
$mapText = if ($resolvedMap -eq '') {
    if ($defaultMapPackage -ne '') { "project default ($defaultMapPackage)" } else { 'project default' }
} elseif (-not $mapIsPackagePath) {
    "$Map (unresolvable -> engine reverts to $fallbackText)"
} elseif ($resolvedMap -ne $Map) {
    "$Map -> $resolvedMap"
} else {
    $Map
}
$panelText = if ($null -eq $panelExpected) {
    ''
} elseif ($panelExpected) {
    if ($Map -ne '' -and -not $mapIsPackagePath) { 'expected (via fallback to the default map)' } else { 'expected (entry map)' }
} elseif ($Map -ne '' -and -not $mapIsPackagePath) {
    'off (fallback map is not an entry map)'
} else {
    'off (not an entry map)'
}

if ($Check) {
    # Resolve and report, start nothing. Same provenance shape as launch.ps1 -Check:
    # what was resolved, then where it came from.
    Write-Host ''
    Write-Host ("RESOLVED repoRoot={0} engine={1} project={2} backendDir={3} backend={4} config={5}" -f `
        $repoRoot, $engineResolved.Executable, $projectSetting.Value, $backendDir, $backendUrl,
        $(if ([string]::IsNullOrWhiteSpace($configFile)) { '(none)' } else { $configFile }))
    Write-Host ("   engine  ({0})" -f $engineResolved.Source) -ForegroundColor DarkGray
    Write-Host ("   config  ({0})" -f $platformInfo.Source) -ForegroundColor DarkGray
    Write-Host ("   map     {0}" -f $mapText) -ForegroundColor DarkGray
    Write-Host ("   engineArg {0}" -f $(if ($resolvedMap -eq '') { 'none' } else { $resolvedMap })) -ForegroundColor DarkGray
    if ($null -ne $panelExpected) {
        Write-Host ("   panel   {0}" -f $panelText) -ForegroundColor DarkGray
    }
    if ($KillExisting) {
        # Said out loud rather than silently ignored: -Check must never be read
        # as "check and then kill", and this branch exits before any process
        # operation including the UE singleton check at the top of step 2.
        Write-Note '-KillExisting 在 -Check 下无意义：-Check 只解析并上报，不启动也不杀任何进程。'
    }
    exit 0
}

# ---- 2. one UE client at a time (checked before anything is started)
if (-not $NoClient) {
    $running = Get-UeProcesses
    if ($running.Count -gt 0) {
        Write-Note "检测到已运行的 UE 客户端 $($running.Count) 个："
        foreach ($process in $running) {
            Write-Note ("    " + (Format-UeProcessLine $process))
        }
        if (-not $KillExisting) {
            Stop-Here '已经有一个 UE 客户端在跑（见上）。编辑器是单例，第二个会互相阻塞。先关掉它再运行，或加 -KillExisting 让本脚本强制结束它们（未保存的内容会丢）。'
        }
        Write-Note '-KillExisting：强制结束上面这些进程，然后继续启动'
        foreach ($process in $running) {
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
        Start-Sleep -Seconds 3
        Write-Ok "已结束 $($running.Count) 个 UE 进程"
    }
}

# ---- 3. backend: reuse a healthy one, otherwise start it visibly
Write-Step '检查后端'
if ([string]::IsNullOrWhiteSpace($configFile)) {
    Write-Info '没有后端配置文件（UE 客户端还没写过 Saved/TestPlatform/backend.json）；launch.ps1 用自己的默认值'
} else {
    Write-Info "后端配置：$configFile"
}
if (Test-BackendHealthy $backendUrl 3) {
    Write-Ok "$backendUrl/health 已应答，复用现有后端（不再拉起第二个）"
} else {
    $started = $false
    $paneTitle = "CARLA 后端 $backendHost`:$backendPort"
    $wt = Find-WtExe
    if ($wt) {
        # No python-path-with-spaces branch any more: the pane starts launch.ps1 by
        # bare name and the interpreter never appears on the command line, so a
        # path with spaces is no longer a reason to skip the visible pane.
        $verb = Start-BackendInPane -Wt $wt -Title $paneTitle -Dir $backendDir `
            -LaunchScript $launchScript -ConfigFile $configFile `
            -Host_ $backendHost -Port $backendPort -LogDir $logDir
        Write-Info "已在 Windows Terminal 里开分栏（$verb）：$paneTitle"
        if (Wait-BackendHealthy $backendUrl $BackendTimeoutSeconds -Port $backendPort -PaneGraceSeconds 8) {
            Write-Ok "后端已在分栏里应答 $backendUrl/health"
            $started = $true
        } else {
            # wt.exe exits 0 whether or not it opened anything, so the pane
            # process is the only evidence that the request landed. A pane
            # that exists but never answers is the operator's to read; a
            # pane that never appeared means wt.exe silently did nothing.
            $panes = @(Get-BackendPaneProcess -Port $backendPort)
            if ($panes.Count -gt 0) {
                Stop-Here "分栏已打开（标题「$paneTitle」，cmd pid $($panes[0].ProcessId)），但 $BackendTimeoutSeconds 秒内 $backendUrl/health 没有应答。请看那个分栏里的报错；没有另起第二个后端。"
            }
            Write-Note "wt.exe 报告成功但没有任何后端进程出现（静默失败）；改用后台进程 + 日志文件"
        }
    } else {
        Write-Note '找不到 wt.exe，无法开分栏；改用后台进程 + 日志文件'
    }

    if (-not $started) {
        # A pane that is merely slow must not be duplicated: re-probe first, and
        # a second run.py would die on "address already in use" anyway.
        if (Test-BackendHealthy $backendUrl 3) {
            Write-Ok "$backendUrl/health 已应答，复用刚才那次启动"
        } else {
            $headless = Start-BackendHeadless -Dir $backendDir -LaunchScript $launchScript `
                -ConfigFile $configFile -Host_ $backendHost -Port $backendPort -LogDir $logDir
            Write-Info "后台进程已启动，pid $($headless.Process.Id)"
            Write-Info "日志：$($headless.StdOut)"
            Write-Info "      $($headless.StdErr)"
            if (Wait-BackendHealthy $backendUrl $BackendTimeoutSeconds) {
                Write-Ok "后端已在后台应答 $backendUrl/health（日志见上）"
            } else {
                Stop-Here "后端启动失败：$BackendTimeoutSeconds 秒内 $backendUrl/health 没有应答。日志：$($headless.StdOut) / $($headless.StdErr)"
            }
        }
    }
}

if ($NoClient) {
    Write-Host ''
    Write-Ok '只起后端（-NoClient），没有启动客户端'
    Write-Host "   停止后端：pwsh -NoProfile -File `"$PSCommandPath`" -Stop" -ForegroundColor DarkGray
    exit 0
}

# ---- 4. client
$watchNames = if ($Client -eq 'editor') { @('UnrealEditor') } else { @('CarlaUnreal-Win64-Shipping', 'CarlaUnreal') }

$arguments = @()
$logFile = $null
if ($Client -eq 'editor') {
    # Use engine default quality unless -LowQuality or -Screen is specified.
    $cvars = @()
    if ($LowQuality) {
        $effectiveScreen = if ($Screen -gt 0) { $Screen } else { 70 }
        $cvars = @(Get-PlatformQualityCmds -Screen $effectiveScreen)
    } elseif ($Screen -gt 0) {
        $cvars = @("r.ScreenPercentage $Screen")
    }
    $editorLogDir = Join-Path $ueRoot 'Saved\Logs'
    New-Item -ItemType Directory -Force -Path $editorLogDir | Out-Null
    $logFile = Join-Path $editorLogDir ("platform-launch-" + (Get-Date -Format 'yyyyMMdd-HHmmss') + ".log")
    # Every argument that is a path is quoted: Start-Process joins the array with
    # single spaces, so an unquoted path with a space in it would split. This is
    # also the documented -ABSLOG form in Docs/LOW-QUALITY-LAUNCH.md.
    $arguments = @(
        "`"$project`"", '-game', '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound', '-nologtimes',
        "-TestPlatformBackend=$backendUrl",
        "-ABSLOG=`"$logFile`""
    )
    if ($resolvedMap -ne '') { $arguments += $resolvedMap }
    if ($ForceUI) { $arguments += '-TestPlatformForceUI' }
    if ($cvars.Count -gt 0) { $arguments += "-ExecCmds=$($cvars -join ',')" }
} else {
    # Shipping build: no -ExecCmds (unverified there) and no cvars to set.
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null
    $logFile = Join-Path $logDir ("client-" + (Get-Date -Format 'yyyyMMdd-HHmmss') + ".log")
    $arguments = @(
        "-ResX=$ResX", "-ResY=$ResY", '-windowed', '-nosound', '-nologtimes',
        "-TestPlatformBackend=$backendUrl",
        "-ABSLOG=`"$logFile`""
    )
    if ($resolvedMap -ne '') { $arguments += $resolvedMap }
    if ($ForceUI) { $arguments += '-TestPlatformForceUI' }
}

Write-Step "启动客户端（$Client）"
Write-Info "可执行文件：$clientExe"
Write-Info "日志：$logFile"
if ($null -ne $panelExpected) {
    Write-Info ("map={0} panel={1}" -f $mapText, $panelText)
} else {
    Write-Info ("map={0}" -f $mapText)
}
$clientProcess = Start-Process -FilePath $clientExe -ArgumentList $arguments -PassThru
Write-Ok "已启动 pid $($clientProcess.Id)"

# ---- 5. readiness marker, then sit with the client until it exits
# Both markers are waited for, not just the panel one: a non-entry map or a
# -game run without the panel still becomes "up" when the world comes up.
$markers = @('test platform UI added', 'LogWorld: Bringing World .* up for play')
$deadline = (Get-Date).AddSeconds($ReadyTimeoutSeconds)
$seen = $null
$clientGone = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 2
    if (Test-Path -LiteralPath $logFile) {
        foreach ($marker in $markers) {
            if (Select-String -Path $logFile -Pattern $marker -Quiet -ErrorAction SilentlyContinue) {
                $seen = $marker
                break
            }
        }
    }
    if ($seen) { break }
    if (@(Get-Process -Name $watchNames -ErrorAction SilentlyContinue).Count -eq 0) {
        $clientGone = $true
        break
    }
}
if ($seen) {
    Write-Ok "客户端就绪（日志里出现：$seen）"
} elseif ($clientGone) {
    # Exiting before the marker is a real failure mode (missing cook, bad map,
    # a crash on startup) and it is worth saying so instead of reporting a wait
    # that did not happen.
    Write-Note "客户端在就绪之前就退出了。原因看日志：$logFile"
} else {
    Write-Note "等了 $ReadyTimeoutSeconds 秒仍没在日志里看到就绪标记；客户端仍在运行，只是比这个时限慢。日志：$logFile"
}

if (-not $clientGone) {
    Write-Host ''
    Write-Host '客户端运行中。关闭客户端窗口即可结束；本窗口可以关掉，后端不受影响。' -ForegroundColor DarkGray
    try {
        Wait-ClientExit -Pid_ $clientProcess.Id -Names $watchNames
    } catch {
        Write-Note "等待客户端退出时出错：$($_.Exception.Message)"
    }
}
Write-Host ''
Write-Host '客户端已退出。' -ForegroundColor DarkGray
if (Test-BackendHealthy $backendUrl 3) {
    Write-Host "后端仍在运行：$backendUrl" -ForegroundColor Yellow
    Write-Host "  停止它：pwsh -NoProfile -File `"$PSCommandPath`" -Stop" -ForegroundColor Yellow
} else {
    Write-Host '后端也已停止。' -ForegroundColor DarkGray
}
