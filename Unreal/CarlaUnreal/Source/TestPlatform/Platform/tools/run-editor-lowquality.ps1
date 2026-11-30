# Launch the CARLA test platform in the editor "uncooked" path, tuned for a
# machine that cannot afford UE5's default renderer.
#
# The editor binary is the only way to run uncooked content, so it stays heavy;
# this script claws back what can be clawed back: Lumen and virtual shadow maps
# off, screen percentage down, 30 fps cap, backend and stale processes handled.
#
# With no -Map the run uses the project's GameDefaultMap, which is the
# test-platform entry level (Content/TestPlatform/Maps/L_TestPlatformEntry), so
# the config panel appears. A whitelisted -Map (a short name such as
# L_TestPlatformEntry, or its package path) is forwarded to the engine as the
# whitelist's full package path, so the engine loads that level itself instead
# of relying on the Default URL fallback. Any other map runs without the panel:
# the panel is gated to the entry maps listed in DefaultGame.ini (that file is
# read here too).
#
# A -Map the engine cannot resolve - not a /Game/... package path, and matching
# no whitelist entry, e.g. "town03" - is called out before launch: the engine
# discards it, logs "Can't Find URL" and reverts to GameDefaultMap, so the run
# is on that fallback map whatever the operator typed. The panel verdict follows
# the world that actually loads, not the -Map string.
#
# Readiness: on a run that may show the panel (no -Map, a whitelisted -Map, an
# unresolvable -Map whose fallback is an entry map, or -ForceUI) the script
# waits for "test platform UI added". On any other -Map it waits for the
# engine's own "LogWorld: Bringing World ... up for play" line instead - by
# design the panel never appears there, so waiting for its marker could only
# time out.
#
#   pwsh -File run-editor-lowquality.ps1              # 1280x720, 70%, entry level
#   pwsh -File run-editor-lowquality.ps1 -ResX 1600 -ResY 900 -Screen 50
#   pwsh -File run-editor-lowquality.ps1 -Map /Game/Carla/Maps/Town05_Opt   # browse a town, no panel
#   pwsh -File run-editor-lowquality.ps1 -Map /Game/Carla/Maps/Town05_Opt -ForceUI   # panel forced on
#   pwsh -File run-editor-lowquality.ps1 -Backend 127.0.0.1:8791   # non-default backend endpoint
#   pwsh -File run-editor-lowquality.ps1 -KillExisting  # kill an editor that is already open
#
# An editor / CarlaUnreal / LiveCodingConsole that is already running is only
# *reported* by default: the launch is refused with exit code 3, because an open
# editor can hold unsaved work. -KillExisting is the explicit opt-in that prints
# each process (pid / start time / path) and then ends it.
[CmdletBinding()]
param(
    [int]$ResX = 1280,
    [int]$ResY = 720,
    [int]$Screen = 70,
    [switch]$HighQuality,
    [switch]$ShowFps,
    [string]$Backend = 'http://127.0.0.1:8765',
    # empty = the project default (the entry level); a package path or map name
    # here overrides it, and the config panel stays away unless the map is
    # whitelisted.
    [string]$Map = '',
    # force the panel on any -Map; same switch the module reads as
    # -TestPlatformForceUI, so the readiness wait below still applies.
    [switch]$ForceUI,
    # resolve and print the entry-map verdict, then exit before touching any
    # process. Lets "-Map <short name>" be checked without launching the editor.
    [switch]$ResolveOnly,
    # kill an already running UnrealEditor / LiveCodingConsole / CarlaUnreal
    # before launching. Without it such a process is reported and the run is
    # refused (exit 3): an open editor may hold unsaved work.
    [switch]$KillExisting,
    # explicit overrides; normally enginePath/pythonExe in platform.config.json,
    # their environment variables, or discovery decide (see lib\resolve-config.ps1).
    [string]$EnginePath = '',
    [string]$PythonExe = ''
)

# Normalisation follows FTestPlatformApi::RootUrl(): trim, add http:// when the
# scheme is missing, drop the trailing slash. It is deliberately stricter on two
# points: RootUrl() keeps the default base when nothing usable is left (e.g.
# "http://"), and it hands a value that is not a URL at all (e.g. "not a url")
# to the HTTP layer verbatim; here both fail loudly instead - the URI check below
# rejects anything that is not an absolute URL with a host. The endpoint was
# typed by an operator, so a typo must stop the launch rather than silently run
# against a backend that was not asked for; and whatever is probed, exported to
# the child process and passed as -TestPlatformBackend= is this one string.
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

$backendUrl = ConvertTo-BackendUrl $Backend
$backendUri = $null
if (-not [System.Uri]::TryCreate($backendUrl, [System.UriKind]::Absolute, [ref]$backendUri) -or
    -not $backendUri.IsAbsoluteUri -or $backendUri.Host -eq '') {
    throw "invalid -Backend value: '$Backend'"
}
$backendHost = $backendUri.Host
$backendPort = $backendUri.Port

$ErrorActionPreference = 'Continue'

# One message shape for every missing dependency: what was resolved, where the
# value came from, and the fix. No machine-literal paths live in this script.
function Stop-Clean([string]$Message) {
    Write-Host $Message -ForegroundColor Red
    exit 2
}

. (Join-Path $PSScriptRoot 'lib\resolve-config.ps1')

$repoRoot = Get-PlatformRepoRoot -StartDir $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($repoRoot)) {
    Stop-Clean "cannot find the CARLA repository: no ancestor of $PSScriptRoot holds both PythonAPI and Unreal"
}
$configInfo = Get-PlatformConfigInfo -RepoRoot $repoRoot
$platformConfig = $null
try {
    $platformConfig = Read-PlatformConfig -Info $configInfo
} catch {
    Stop-Clean ("platform config error: {0}" -f $_.Exception.Message)
}

$project = Find-PlatformUproject -RepoRoot $repoRoot
if ([string]::IsNullOrWhiteSpace($project)) {
    Stop-Clean "cannot find a .uproject under $(Join-Path $repoRoot 'Unreal')"
}

$engineResolved = Resolve-PlatformEngine -CliPath $EnginePath -RepoRoot $repoRoot -Uproject $project -Config $platformConfig
if (-not $engineResolved.Exists) {
    Stop-Clean ("missing UnrealEditor.exe: {0} (from {1}); fix that value or run tools\setup.ps1" -f `
        $engineResolved.Executable, $engineResolved.Source)
}
$engine = $engineResolved.Executable

$backendDir = Join-Path $repoRoot 'Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend'
if (-not (Test-Path -LiteralPath $backendDir -PathType Container)) {
    Stop-Clean "missing backend directory: $backendDir (run setup.ps1 from a full clone)"
}

$pythonResolved = Resolve-PlatformPython -CliPath $PythonExe -Config $platformConfig -ProbeInstalledCarla
if (-not $pythonResolved.Exists) {
    Stop-Clean ("missing python interpreter: {0} (from {1}); fix that value or run tools\setup.ps1" -f `
        $pythonResolved.Value, $pythonResolved.Source)
}
$python = $pythonResolved.Value

# The panel whitelist the module reads (UTestPlatformSettings::EntryMaps), so the
# readiness wait below can know whether the panel is supposed to appear. Only
# Config/DefaultGame.ini is read; an -ini:Game override on the command line is
# not visible from here. Get-EntryMaps / Test-EntryMapName live in
# lib/resolve-config.ps1 and normalise short names, package paths and object
# paths the same way run-platform.ps1 does.
$entryMaps = @(Get-EntryMaps -ProjectRoot (Split-Path -Parent $project))

# The value actually put on the engine's command line. A whitelisted short name
# is expanded to the whitelist's full package path; anything else comes back
# normalised but still not a package path, and the engine cannot resolve it: it
# logs "Can't Find URL" and reverts to the Default URL (= GameDefaultMap). The
# resolved value is what gets forwarded, never the raw -Map token, so
# "-Map L_TestPlatformEntry" lands on the level it names.
$resolvedMap = if ($Map -eq '') { '' } else { Resolve-EntryMapPackage -Name $Map -EntryMaps $entryMaps }
$mapIsPackagePath = $resolvedMap -ne '' -and $resolvedMap.StartsWith('/')

# Where the engine lands when it cannot use -Map: the project default map. It is
# read rather than assumed, because the panel gate (FTestPlatformModule::
# IsEntryMap) is decided from the world that loaded, not from the -Map string.
$defaultMapPackage = ''
$engineIni = Join-Path (Split-Path -Parent $project) 'Config\DefaultEngine.ini'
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
# (-Map L_TestPlatformEntry) matches the full +EntryMaps package path.
$panelExpected = if ($ForceUI) {
    $true
} elseif ($Map -eq '' -or -not $mapIsPackagePath) {
    $panelOnDefaultMap
} else {
    Test-EntryMapName -Name $resolvedMap -EntryMaps $entryMaps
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

$readyPattern = if ($panelExpected) {
    'test platform UI added'
} else {
    # the panel is gated off here, so the engine's own map-load line is the signal
    'LogWorld: Bringing World .* up for play'
}

# How the panel verdict is spelled in the two report lines below. It is never
# the bare "off (not an entry map)" when the engine is going to fall back to an
# entry map, because that is exactly the mismatch this script used to hide.
$panelText = if ($panelExpected) {
    if ($Map -ne '' -and -not $mapIsPackagePath) { 'expected (via fallback to the default map)' } else { 'expected' }
} elseif ($Map -ne '' -and -not $mapIsPackagePath) {
    'off (fallback map is not an entry map)'
} else {
    'off (not an entry map)'
}

if ($ResolveOnly) {
    # Proof-of-classification line, emitted before any process is touched. The
    # package column is the short name expanded to the whitelist's full path,
    # so a short -Map and the full package path print the same value; engineArg
    # is the same string on the command line (or "none" when it is omitted).
    $shownMap = if ($Map -eq '') { 'project default (entry level)' } else { $Map }
    $engineArg = if ($resolvedMap -eq '') { 'none' } else { $resolvedMap }
    Write-Host ("MAPRESOLVE map='{0}' package='{1}' panel={2} ready='{3}' engineArg='{4}'" -f `
        $shownMap, $resolvedMap, $panelText, $readyPattern, $engineArg)
    exit 0
}

# one server at a time: these hold CARLA's :2000 and the backend endpoint, and lock the pak files.
#
# Detection always runs; killing is opt-in (-KillExisting). An editor that is
# already open can hold unsaved work, and this script used to end it without
# asking, so the default is now to report and refuse instead of destroying it:
#   exit 3 = a UE process is running and -KillExisting was not given.
# (exit 2 stays "missing dependency / bad config", see Stop-Clean.)
function Format-UeProcessLine([System.Diagnostics.Process]$Process) {
    # StartTime and Path throw for a process this user may not open (another
    # user's, or elevated), so each one is guarded instead of aborting the report.
    $started = '(无法读取)'
    try { $started = $Process.StartTime.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
    $path = '(无法读取)'
    try { $path = $Process.Path } catch { }
    return ("{0} pid {1} 启动时间 {2} 路径 {3}" -f $Process.ProcessName, $Process.Id, $started, $path)
}

$existingUe = @(Get-Process UnrealEditor, LiveCodingConsole, CarlaUnreal -ErrorAction SilentlyContinue)
if ($existingUe.Count -gt 0) {
    Write-Host "检测到已运行的 UE 进程 $($existingUe.Count) 个：" -ForegroundColor Yellow
    foreach ($process in $existingUe) {
        Write-Host ("    " + (Format-UeProcessLine $process)) -ForegroundColor Yellow
    }
    if (-not $KillExisting) {
        Write-Host "未加 -KillExisting：不杀这些进程，本次不启动编辑器。" -ForegroundColor Yellow
        Write-Host "编辑器里未保存的内容不会丢。确实要杀掉重开，请加 -KillExisting，或先自己关闭它们。" -ForegroundColor Yellow
        Write-Host "（退出码 3 = 检测到已运行的 UE 进程；-ResolveOnly 不受影响）" -ForegroundColor DarkGray
        exit 3
    }
    Write-Host "-KillExisting：强制结束上面这些进程，然后继续启动。" -ForegroundColor Yellow
    foreach ($process in $existingUe) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
    Start-Sleep -Seconds 3
    Write-Host "已结束 $($existingUe.Count) 个进程。" -ForegroundColor Yellow
}

# the FastAPI backend must be listening before the panel polls it
$healthy = $false
try {
    $null = Invoke-WebRequest "$backendUrl/health" -TimeoutSec 3
    $healthy = $true
} catch { }
if (-not $healthy) {
    # run.py reads TESTPLATFORM_HOST/PORT at import time; the child inherits them
    $previousHost = $env:TESTPLATFORM_HOST
    $previousPort = $env:TESTPLATFORM_PORT
    $env:TESTPLATFORM_HOST = $backendHost
    $env:TESTPLATFORM_PORT = "$backendPort"
    try {
        Start-Process -FilePath $python -ArgumentList 'run.py' -WorkingDirectory $backendDir -WindowStyle Hidden
    } finally {
        $env:TESTPLATFORM_HOST = $previousHost
        $env:TESTPLATFORM_PORT = $previousPort
    }
    Start-Sleep -Seconds 6
}

# a session left over from a killed server stays in "error" and greets the panel
# with a dead card, so clear it before the UI loads
try {
    $current = (Invoke-WebRequest "$backendUrl/sessions/current" -TimeoutSec 5).Content |
        ConvertFrom-Json
    if ($current.state -eq 'error') {
        $null = Invoke-WebRequest "$backendUrl/sessions/$($current.id)/destroy" `
            -Method Post -TimeoutSec 20 -SkipHttpErrorCheck
        Write-Host "cleared the stale error session $($current.id)" -ForegroundColor DarkYellow
    }
} catch { }

$cvars = @(
    'sg.ViewDistanceQuality 0', 'sg.ShadowQuality 0', 'sg.PostProcessQuality 0',
    'sg.TextureQuality 0', 'sg.EffectsQuality 0', 'sg.FoliageQuality 0',
    'sg.ShadingQuality 0', 'sg.AntiAliasingQuality 0',
    'r.DynamicGlobalIlluminationMethod 0',   # no Lumen GI
    'r.ReflectionMethod 0',                  # no Lumen reflections
    'r.Shadow.Virtual.Enable 0',             # no virtual shadow maps
    'r.AntiAliasingMethod 0',
    'r.SSR.Quality 0', 'r.AmbientOcclusionLevels 0',
    'r.BloomQuality 0', 'r.MotionBlurQuality 0', 'r.DepthOfFieldQuality 0',
    't.MaxFPS 30',
    'stat fps',
    'stat unit'
    "r.ScreenPercentage $Screen"
)
if ($HighQuality) { $cvars = @("r.ScreenPercentage $Screen") }

$arguments = @(
    $project, '-game', '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound', '-nologtimes',
    "-TestPlatformBackend=$backendUrl"
)
# Forward the resolved package path, not the raw -Map token: the engine resolves
# /Game/... but not a short name, and used to discard the latter silently.
if ($resolvedMap -ne '') { $arguments += $resolvedMap }
if ($ForceUI) { $arguments += '-TestPlatformForceUI' }
$arguments += @("-ExecCmds=$($cvars -join ',')")

# The map column names what the engine will actually load; on an unresolvable
# -Map that is the fallback map, so it is printed here rather than the token.
$mapText = if ($Map -eq '') {
    'project default (entry level)'
} elseif (-not $mapIsPackagePath) {
    "$Map (unresolvable -> engine reverts to $(if ($defaultMapPackage -eq '') { 'the engine default map' } else { $defaultMapPackage }))"
} elseif ($resolvedMap -ne $Map) {
    "$Map -> $resolvedMap"
} else {
    $Map
}
Write-Host "launching CARLA (editor/game path) ${ResX}x${ResY} screen=$Screen map=$mapText panel=$panelText" -ForegroundColor Cyan
$editor = Start-Process -FilePath $engine -ArgumentList $arguments -PassThru

$logs = Join-Path (Split-Path $project) 'Saved\Logs'
$deadline = (Get-Date).AddMinutes(8)
$ready = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    $log = Get-ChildItem $logs -Filter 'CarlaUnreal*.log' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($log -and (Select-String -Path $log.FullName -Pattern $readyPattern -Quiet)) {
        $ready = $true
        break
    }
    if ($editor.HasExited) { break }
}

if ($ready) {
    if ($panelExpected) {
        $session = $null
        try {
            $session = (Invoke-WebRequest "$backendUrl/sessions/current" -TimeoutSec 10).Content |
                ConvertFrom-Json
        } catch { }
        Write-Host "UI is up (pid $($editor.Id)); session state: $($session.state) map: $($session.map)" -ForegroundColor Green
    } else {
        Write-Host "map is up (pid $($editor.Id)); the config panel is off on this map (not an entry map)" -ForegroundColor Green
    }
    Write-Host "press Ctrl+C in this window to leave it running, or close the game window to stop." -ForegroundColor DarkGray
} elseif ($panelExpected) {
    Write-Host "the UI marker never appeared - check $logs" -ForegroundColor Red
} else {
    Write-Host "the map never finished loading - check $logs" -ForegroundColor Red
}


