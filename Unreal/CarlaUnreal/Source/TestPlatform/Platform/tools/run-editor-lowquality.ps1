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
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1              # 1280x720, 70%, entry level (-game mode, no MCP server)
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -EditorMode  # real editor with Unreal MCP server on port 6256
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -Cleanup     # stop UE + auto-started backend processes
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -ResX 1600 -ResY 900 -Screen 50
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -Map /Game/Carla/Maps/Town05_Opt   # browse a town, no panel
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -Map /Game/Carla/Maps/Town05_Opt -ForceUI   # panel forced on
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -Backend 127.0.0.1:8791   # non-default backend endpoint
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -KillExisting  # kill an editor that is already open
#   pwsh -NoProfile -ExecutionPolicy Bypass -File run-editor-lowquality.ps1 -Monitor secondary -ResX 1920 -ResY 1080   # clamp to the 2nd screen
#
# Team convention: always invoke this script with PowerShell 7 (`pwsh -NoProfile -ExecutionPolicy Bypass -File ...`).
# Saved as UTF-8 with BOM so Windows PowerShell 5.1 can also parse it cleanly without mangling Chinese comments.
#
# -Monitor picks the display the window is confined to (primary = default,
# secondary, or a 1-based screen index). The requested -ResX/-ResY are clamped to
# that screen's work area (taskbar excluded). Both -WinX= and -WinY= are passed
# to the engine using client-area coordinates compensated for the OS non-client
# border (GameEngine.cpp:567 + WindowsWindow.cpp:168), so the window spawns
# inside the target work area on Frame 0 instead of flashing on the prior
# session's monitor; SetWindowPos + GetWindowRect remain as defense-in-depth.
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
    # the display the window must stay inside: primary (default), secondary, or a
    # 1-based index into [System.Windows.Forms.Screen]::AllScreens. -ResX/-ResY are
    # clamped to its work area (taskbar excluded) and the window is moved onto it.
    [string]$Monitor = 'primary',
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
    # launch the full Unreal Editor (without -game) so the Unreal MCP server starts
    [Alias('RealEditor', 'NoGame')]
    [switch]$EditorMode,
    # expected Unreal MCP server port in -EditorMode (6256 per project config)
    [int]$McpPort = 6256,
    # stop running UE processes and any backend auto-started by this launcher, then exit
    [switch]$Cleanup,
    # explicit overrides; normally enginePath/pythonExe in platform.config.json,
    # their environment variables, or discovery decide (see lib\resolve-config.ps1).
    [string]$EnginePath = '',
    [string]$PythonExe = '',
    # extra engine arguments, forwarded verbatim and in order, e.g.
    # -EngineArg '-TestPlatformUiImpl=1'. Everything this script needs to know
    # about a run has its own switch; this exists so a feature flag the script
    # does not model can still be exercised without copying the launch line.
    [string[]]$EngineArg = @()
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
. (Join-Path $PSScriptRoot 'lib\quality.ps1')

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

$backendPidFile = Join-Path (Split-Path $project) 'Saved\TestPlatform\launcher-backend.pid'

if ($Cleanup) {
    $stoppedUe = @()
    foreach ($proc in @(Get-Process UnrealEditor, UnrealEditor-Cmd, LiveCodingConsole, CarlaUnreal -ErrorAction SilentlyContinue)) {
        $stoppedUe += "$($proc.ProcessName):$($proc.Id)"
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    }
    $stoppedBackend = @()
    if (Test-Path -LiteralPath $backendPidFile) {
        $rawPid = (Get-Content -LiteralPath $backendPidFile -Raw -ErrorAction SilentlyContinue).Trim()
        $parsedPid = 0
        if ([int]::TryParse($rawPid, [ref]$parsedPid) -and $parsedPid -gt 0) {
            $bp = Get-Process -Id $parsedPid -ErrorAction SilentlyContinue
            if ($bp) {
                $stoppedBackend += "pid=$parsedPid (from pidfile)"
                Stop-Process -Id $parsedPid -Force -ErrorAction SilentlyContinue
            }
        }
        Remove-Item -LiteralPath $backendPidFile -Force -ErrorAction SilentlyContinue
    }
    foreach ($pyProc in @(Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue)) {
        if ($pyProc.CommandLine -and $pyProc.CommandLine -match '\brun\.py\b') {
            $stoppedBackend += "pid=$($pyProc.ProcessId) (run.py)"
            Stop-Process -Id $pyProc.ProcessId -Force -ErrorAction SilentlyContinue
        }
    }
    Start-Sleep -Seconds 1
    $remainingUe = @(Get-Process UnrealEditor, UnrealEditor-Cmd, LiveCodingConsole, CarlaUnreal -ErrorAction SilentlyContinue).Count
    $remainingRunPy = @(Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -and $_.CommandLine -match '\brun\.py\b' }).Count
    Write-Host ("CLEANUP ue_stopped=[{0}] backend_stopped=[{1}] remaining_ue={2} remaining_run_py={3}" -f `
        ($stoppedUe -join ','), ($stoppedBackend -join ','), $remainingUe, $remainingRunPy) -ForegroundColor Cyan
    foreach ($checkPort in @($McpPort, $backendPort, 2000)) {
        $listeners = @(Get-NetTCPConnection -LocalPort $checkPort -State Listen -ErrorAction SilentlyContinue)
        if ($listeners.Count -gt 0) {
            $pids = ($listeners | ForEach-Object { $_.OwningProcess } | Sort-Object -Unique) -join ','
            Write-Host ("PORTCHECK port={0} state=LISTENING pid={1}" -f $checkPort, $pids) -ForegroundColor Yellow
        } else {
            Write-Host ("PORTCHECK port={0} state=FREE" -f $checkPort) -ForegroundColor Green
        }
    }
    exit 0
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

# ---------------------------------------------------------------------------
# 目标显示器：窗口必须从首帧起完整落在所选屏的 work area 内，而不是先在旧屏闪现。
#
# UE 5.8 源码机制（已核实 GameEngine.cpp:567 与 WindowsWindow.cpp:165-173）：
#   1. 只有当 -WinX= 与 -WinY= **同时传入** 时，UGameEngine::CreateGameWindow()
#      才会将 AutoCenterType 设为 EAutoCenter::None，从而跳过 637 行的 MonitorIndex
#      分支（否则它会读取 Saved/Config/WindowsEditor/GameUserSettings.ini 里保存的
#      DisplayIndex 并在旧屏居中）。
#   2. FWindowsWindow::Initialize() 把 (WinX, WinY) 当作**客户区**左上角，通过
#      ::AdjustWindowRectEx(&BorderRect, WS_OVERLAPPEDWINDOW, false, WS_EX_APPWINDOW)
#      加上负边框偏移（96 DPI 下 BorderRect={-8,-31,8,8}）。因此传入补偿后的客户区坐标：
#        WinX = WorkArea.Left - BorderRect.Left (= WorkArea.Left + 8)
#        WinY = WorkArea.Top  - BorderRect.Top  (= WorkArea.Top  + 31)
#      即可让 CreateWindowEx 在首帧就把窗口外框对齐到目标屏 work area 原点。
#   3. 启动后仍保留 SetWindowPos + GetWindowRect 自检作为兜底，越界重试三次。
$borderLeft = -8
$borderTop = -31
$borderRight = 8
$borderBottom = 8

# Win32 边框测量与窗口定位封装（需在计算 WinX/WinY 与 -ResolveOnly 前加载）。
$win32HelperLoaded = ('DshWindowPlacement' -as [type]) -ne $null
if (-not $win32HelperLoaded) {
    try {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class DshWindowPlacement
{
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")]
    public static extern int GetWindowTextLength(IntPtr hWnd);
    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr insertAfter, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")]
    public static extern bool IsZoomed(IntPtr hWnd);
    [DllImport("user32.dll")]
    public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")]
    public static extern bool AdjustWindowRectEx(ref RECT lpRect, uint dwStyle, bool bMenu, uint dwExStyle);

    public const uint WS_OVERLAPPEDWINDOW = 0x00CF0000;
    public const uint WS_EX_APPWINDOW = 0x00040000;
    public const uint SWP_NOZORDER = 0x0004;
    public const uint SWP_NOACTIVATE = 0x0010;
    public const int SW_RESTORE = 9;

    public static bool TryGetStandardBorder(out int left, out int top, out int right, out int bottom)
    {
        RECT r = new RECT { Left = 0, Top = 0, Right = 0, Bottom = 0 };
        if (!AdjustWindowRectEx(ref r, WS_OVERLAPPEDWINDOW, false, WS_EX_APPWINDOW))
        {
            left = -8; top = -31; right = 8; bottom = 8;
            return false;
        }
        left = r.Left; top = r.Top; right = r.Right; bottom = r.Bottom;
        return true;
    }

    // The largest visible, titled top-level window of that process: the engine's
    // splash screen belongs to the same process and is far smaller, so picking the
    // biggest window skips it.
    public static IntPtr FindLargestWindow(int processId, int minWidth, int minHeight)
    {
        IntPtr best = IntPtr.Zero;
        long bestArea = 0;
        EnumWindows(delegate(IntPtr hWnd, IntPtr lParam)
        {
            uint pid;
            GetWindowThreadProcessId(hWnd, out pid);
            if ((int)pid != processId) return true;
            if (!IsWindowVisible(hWnd)) return true;
            if (GetWindowTextLength(hWnd) == 0) return true;
            RECT r;
            if (!GetWindowRect(hWnd, out r)) return true;
            int w = r.Right - r.Left;
            int h = r.Bottom - r.Top;
            if (w < minWidth || h < minHeight) return true;
            long area = (long)w * h;
            if (area > bestArea) { bestArea = area; best = hWnd; }
            return true;
        }, IntPtr.Zero);
        return best;
    }

    public static bool TryGetRect(IntPtr hWnd, out int left, out int top, out int right, out int bottom)
    {
        RECT r;
        if (!GetWindowRect(hWnd, out r)) { left = 0; top = 0; right = 0; bottom = 0; return false; }
        left = r.Left; top = r.Top; right = r.Right; bottom = r.Bottom;
        return true;
    }
}
'@
        $win32HelperLoaded = $true
    } catch {
        Write-Warning ("window placement disabled: cannot compile the Win32 helper ({0})" -f $_.Exception.Message)
    }
}
if ($win32HelperLoaded) {
    $null = [DshWindowPlacement]::TryGetStandardBorder([ref]$borderLeft, [ref]$borderTop, [ref]$borderRight, [ref]$borderBottom)
}
$NonClientWidth = $borderRight - $borderLeft   # 实测：1920 客户区 -> 1936 外框（16 px）
$NonClientHeight = $borderBottom - $borderTop  # 实测：标题栏 + 上下边框（39 px）
$MinWindowWidth = 640
$MinWindowHeight = 480

function Get-TargetScreen {
    param([string]$Name)
    if (-not ('System.Windows.Forms.Screen' -as [type])) {
        Add-Type -AssemblyName System.Windows.Forms
    }
    $screens = @([System.Windows.Forms.Screen]::AllScreens)
    if ($screens.Count -eq 0) { return $null }
    $text = "$Name".Trim()
    if ($text -eq '') { $text = 'primary' }
    $index = 0
    if ([int]::TryParse($text, [ref]$index)) {
        if ($index -lt 1 -or $index -gt $screens.Count) {
            Stop-Clean ("invalid -Monitor value: '{0}' (this machine reports {1} screen(s); use primary, secondary or 1..{1})" -f `
                $Name, $screens.Count)
        }
        return $screens[$index - 1]
    }
    switch ($text.ToLowerInvariant()) {
        'primary' { return @($screens | Where-Object { $_.Primary })[0] }
        'secondary' {
            $others = @($screens | Where-Object { -not $_.Primary })
            if ($others.Count -eq 0) {
                Write-Warning "-Monitor secondary: only one screen is attached right now; using the primary screen."
                return @($screens | Where-Object { $_.Primary })[0]
            }
            return $others[0]
        }
        default {
            Stop-Clean ("invalid -Monitor value: '{0}' (use primary, secondary or a 1-based screen index)" -f $Name)
        }
    }
}

function Get-ScreenShortName($ScreenInfo) {
    if (-not $ScreenInfo) { return 'unknown' }
    return ($ScreenInfo.DeviceName -split '\\')[-1]
}

# A runtime desktop is not guaranteed (hidden session, CI), so a failure here
# disables placement with a warning instead of aborting the launch: the run
# itself does not depend on it.
$targetScreen = $null
if ($win32HelperLoaded) {
    try {
        $targetScreen = Get-TargetScreen -Name $Monitor
    } catch {
        Write-Warning ("window placement disabled: cannot read the screen list ({0})" -f $_.Exception.Message)
    }
}

$requestedResX = $ResX
$requestedResY = $ResY
$windowArea = $null
$screenName = 'unknown'
$winX = $null
$winY = $null
if ($targetScreen) {
    $screenName = Get-ScreenShortName $targetScreen
    $windowArea = $targetScreen.WorkingArea
    # Clamp the client size, not the window size: the engine treats -ResX/-ResY as
    # the render/viewport size, so the outer frame is that plus the non-client
    # margins measured above.
    $maxResX = [Math]::Max($MinWindowWidth, $windowArea.Width - $NonClientWidth)
    $maxResY = [Math]::Max($MinWindowHeight, $windowArea.Height - $NonClientHeight)
    $didClamp = $false
    if ($ResX -gt $maxResX) { $ResX = $maxResX; $didClamp = $true }
    if ($ResY -gt $maxResY) { $ResY = $maxResY; $didClamp = $true }
    $winX = $windowArea.Left - $borderLeft
    $winY = $windowArea.Top - $borderTop
    Write-Host ("target monitor: {0} ({1}) work area x={2}..{3} y={4}..{5} ({6}x{7}) winX={8} winY={9}" -f `
        $screenName, $(if ($targetScreen.Primary) { 'primary' } else { 'secondary' }),
        $windowArea.Left, ($windowArea.Left + $windowArea.Width),
        $windowArea.Top, ($windowArea.Top + $windowArea.Height),
        $windowArea.Width, $windowArea.Height, $winX, $winY) -ForegroundColor DarkGray
    if ($didClamp) {
        Write-Host ("requested {0}x{1} -> clamped to {2}x{3} ({4} work {5}x{6})" -f `
            $requestedResX, $requestedResY, $ResX, $ResY, $screenName, $windowArea.Width, $windowArea.Height) `
            -ForegroundColor Yellow
    } else {
        Write-Host ("requested {0}x{1} fits {2} work area, not clamped" -f `
            $ResX, $ResY, $screenName) -ForegroundColor DarkGray
    }
}

function Get-UeWindowHandle {
    param([System.Diagnostics.Process]$Process, [int]$TimeoutSeconds)
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        if ($Process.HasExited) { return [IntPtr]::Zero }
        $handle = [DshWindowPlacement]::FindLargestWindow($Process.Id, $MinWindowWidth, $MinWindowHeight)
        if ($handle -ne [IntPtr]::Zero) { return $handle }
        Start-Sleep -Milliseconds 250
    }
    return [IntPtr]::Zero
}

function Test-WindowInsideArea {
    param([int]$Left, [int]$Top, [int]$Right, [int]$Bottom, $Area)
    return ($Left -ge $Area.Left -and $Top -ge $Area.Top -and
        $Right -le ($Area.Left + $Area.Width) -and $Bottom -le ($Area.Top + $Area.Height))
}

function Format-WindowRect {
    param([int]$Left, [int]$Top, [int]$Right, [int]$Bottom)
    return ("L={0} T={1} R={2} B={3} ({4}x{5})" -f $Left, $Top, $Right, $Bottom, ($Right - $Left), ($Bottom - $Top))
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
    # The resolution after clamping, so a report can tell what the run would ask
    # the engine for without launching it.
    $clampedText = if ($ResX -ne $requestedResX -or $ResY -ne $requestedResY) { 'true' } else { 'false' }
    $areaText = if ($windowArea) { "{0}x{1}" -f $windowArea.Width, $windowArea.Height } else { 'unknown' }
    $winPosText = if ($targetScreen) { "winX=$winX winY=$winY" } else { 'winX=none winY=none' }
    Write-Host ("WINDOWRESOLVE requested='{0}x{1}' final='{2}x{3}' monitor='{4}' workArea='{5}' clamped={6} {7} placement='{8}'" -f `
        $requestedResX, $requestedResY, $ResX, $ResY, $screenName, $areaText, $clampedText, $winPosText,
        $(if ($targetScreen) { 'winxy+setwindowpos' } else { 'disabled' }))
    Write-Host ("MODERESOLVE mode={0} mcpPort={1}" -f $(if ($EditorMode) { 'editor' } else { 'game' }), $McpPort) -ForegroundColor Cyan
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

if (-not $EditorMode) {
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
            $backendProc = Start-Process -FilePath $python -ArgumentList 'run.py' -WorkingDirectory $backendDir -WindowStyle Hidden -PassThru
            $pidDir = Split-Path $backendPidFile
            if (-not (Test-Path -LiteralPath $pidDir)) {
                New-Item -ItemType Directory -Path $pidDir -Force | Out-Null
            }
            Set-Content -LiteralPath $backendPidFile -Value "$($backendProc.Id)" -Encoding ASCII -NoNewline
            Write-Host ("auto-started backend pid=$($backendProc.Id) on $backendUrl") -ForegroundColor DarkGray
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
}

# The shared list (tools/lib/quality.ps1), the same one the cockpit and the
# platform launcher use. The frame-rate overlay is opt-in: it is drawn over
# the image and contaminates screenshots (see Docs/LOW-QUALITY-LAUNCH.md).
$cvars = Get-PlatformQualityCmds -Screen $Screen -CapFps -ShowFps:$ShowFps
if ($HighQuality) { $cvars = @("r.ScreenPercentage $Screen") }

$logs = Join-Path (Split-Path $project) 'Saved\Logs'
if (-not (Test-Path -LiteralPath $logs)) {
    New-Item -ItemType Directory -Path $logs -Force | Out-Null
}
$editorLogFile = $null

$mapText = if ($Map -eq '') {
    'project default (entry level)'
} elseif (-not $mapIsPackagePath) {
    "$Map (unresolvable -> engine reverts to $(if ($defaultMapPackage -eq '') { 'the engine default map' } else { $defaultMapPackage }))"
} elseif ($resolvedMap -ne $Map) {
    "$Map -> $resolvedMap"
} else {
    $Map
}

if ($EditorMode) {
    $editorLogFile = Join-Path $logs ("editor-launch-" + (Get-Date -Format 'yyyyMMdd-HHmmss') + ".log")
    $arguments = @(
        "`"$project`"", '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound', '-nologtimes',
        ("-ABSLOG=`"$editorLogFile`"")
    )
    if ($resolvedMap -ne '') { $arguments += $resolvedMap }
    $arguments += $EngineArg
    $arguments += @("`"-ExecCmds=$($cvars -join ',')`"")
    Write-Host "launching CARLA (real editor mode, MCP expected on port $McpPort) ${ResX}x${ResY} screen=$Screen monitor=$screenName map=$mapText" -ForegroundColor Cyan
} else {
    # Note: -game mode does not start the Unreal MCP server (use -EditorMode for MCP on port $McpPort).
    Write-Host "note: -game mode does not start the Unreal MCP server (use -EditorMode for MCP on port $McpPort)" -ForegroundColor DarkYellow
    $arguments = @(
        "`"$project`"", '-game', '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound', '-nologtimes',
        "-TestPlatformBackend=$backendUrl"
    )
    if ($targetScreen -and $null -ne $winX -and $null -ne $winY) {
        $arguments += @("-WinX=$winX", "-WinY=$winY")
    }
    # Forward the resolved package path, not the raw -Map token: the engine resolves
    # /Game/... but not a short name, and used to discard the latter silently.
    if ($resolvedMap -ne '') { $arguments += $resolvedMap }
    if ($ForceUI) { $arguments += '-TestPlatformForceUI' }
    $arguments += $EngineArg
    $arguments += @("`"-ExecCmds=$($cvars -join ',')`"")
    $winPosLaunchText = if ($targetScreen -and $null -ne $winX -and $null -ne $winY) { "winX=$winX winY=$winY" } else { 'winX=default winY=default' }
    Write-Host "launching CARLA (editor/game path) ${ResX}x${ResY} screen=$Screen monitor=$screenName $winPosLaunchText map=$mapText panel=$panelText" -ForegroundColor Cyan
}
$editor = Start-Process -FilePath $engine -ArgumentList $arguments -PassThru

# 已通过成对传入带边框补偿的 -WinX=/-WinY=（GameEngine.cpp:567 + WindowsWindow.cpp:168）
# 让窗口在首帧即落入目标屏 work area。此处仅作兜底校验：先测初始位置是否已在目标区内，
# 只有越界或最大化时才调用 SetWindowPos，并在 900 ms 后复检。
if ($targetScreen) {
    $windowTimeout = if ($EditorMode) { 90 } else { 20 }
    $windowHandle = Get-UeWindowHandle -Process $editor -TimeoutSeconds $windowTimeout
    if ($windowHandle -eq [IntPtr]::Zero) {
        Write-Warning ("no editor window appeared within {0} s; cannot place it on {1}" -f $windowTimeout, $screenName)
    } else {
        $rectLeft = 0; $rectTop = 0; $rectRight = 0; $rectBottom = 0
        $inside = $false
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            if ($editor.HasExited) { break }
            $wasZoomed = [DshWindowPlacement]::IsZoomed($windowHandle)
            if ($wasZoomed) {
                $null = [DshWindowPlacement]::ShowWindow($windowHandle, [DshWindowPlacement]::SW_RESTORE)
                Start-Sleep -Milliseconds 300
            }
            if (-not [DshWindowPlacement]::TryGetRect($windowHandle, [ref]$rectLeft, [ref]$rectTop, [ref]$rectRight, [ref]$rectBottom)) {
                Write-Warning "GetWindowRect failed; cannot verify the window position"
                break
            }
            $inside = (-not $wasZoomed) -and (Test-WindowInsideArea -Left $rectLeft -Top $rectTop -Right $rectRight -Bottom $rectBottom -Area $windowArea)
            if ($inside) {
                Write-Host ("window placement attempt {0} (initial): {1} inside {2}? {3}" -f `
                    $attempt, (Format-WindowRect $rectLeft $rectTop $rectRight $rectBottom), $screenName, $inside) `
                    -ForegroundColor DarkGray
            } else {
                # Never grow the window past the work area: the frame margins above are
                # measured, not guaranteed, so an oversize window is shrunk here too.
                $curW = $rectRight - $rectLeft
                $curH = $rectBottom - $rectTop
                if ($EditorMode -and ($curW -gt $windowArea.Width -or $curH -gt $windowArea.Height)) {
                    $curW = $ResX + $NonClientWidth
                    $curH = $ResY + $NonClientHeight
                }
                $targetWidth = [Math]::Min($curW, $windowArea.Width)
                $targetHeight = [Math]::Min($curH, $windowArea.Height)
                $null = [DshWindowPlacement]::SetWindowPos($windowHandle, [IntPtr]::Zero,
                    $windowArea.Left, $windowArea.Top, $targetWidth, $targetHeight,
                    ([DshWindowPlacement]::SWP_NOZORDER -bor [DshWindowPlacement]::SWP_NOACTIVATE))
                Start-Sleep -Milliseconds 700
                if (-not [DshWindowPlacement]::TryGetRect($windowHandle, [ref]$rectLeft, [ref]$rectTop, [ref]$rectRight, [ref]$rectBottom)) { break }
                $inside = Test-WindowInsideArea -Left $rectLeft -Top $rectTop -Right $rectRight -Bottom $rectBottom -Area $windowArea
                Write-Host ("window placement attempt {0}: {1} inside {2}? {3}" -f `
                    $attempt, (Format-WindowRect $rectLeft $rectTop $rectRight $rectBottom), $screenName, $inside) `
                    -ForegroundColor DarkGray
                if (-not $inside) { continue }
            }
            # 引擎在启动收尾时还会再套用一次保存的位置/尺寸，所以确认一遍再走。
            Start-Sleep -Milliseconds 900
            if ($editor.HasExited) { break }
            if (-not [DshWindowPlacement]::TryGetRect($windowHandle, [ref]$rectLeft, [ref]$rectTop, [ref]$rectRight, [ref]$rectBottom)) { break }
            $inside = Test-WindowInsideArea -Left $rectLeft -Top $rectTop -Right $rectRight -Bottom $rectBottom -Area $windowArea
            if ($inside) { break }
            Write-Host "the engine re-applied its saved window position; fixing it again" -ForegroundColor DarkGray
        }
        $null = [DshWindowPlacement]::TryGetRect($windowHandle, [ref]$rectLeft, [ref]$rectTop, [ref]$rectRight, [ref]$rectBottom)
        $inside = Test-WindowInsideArea -Left $rectLeft -Top $rectTop -Right $rectRight -Bottom $rectBottom -Area $windowArea
        Write-Host ("WINDOWCHECK monitor={0} work=L{1} T{2} R{3} B{4} rect={5} inside={6}" -f `
            $screenName, $windowArea.Left, $windowArea.Top,
            ($windowArea.Left + $windowArea.Width), ($windowArea.Top + $windowArea.Height),
            (Format-WindowRect $rectLeft $rectTop $rectRight $rectBottom), $inside) `
            -ForegroundColor $(if ($inside) { 'Green' } else { 'Red' })
        if (-not $inside) {
            Write-Warning ("the window is still outside {0}'s work area after 3 placement attempts: {1}. The engine keeps restoring a saved position/size; close it and check Saved/Config/WindowsEditor/GameUserSettings.ini (WindowPosX/WindowPosY) if this persists." -f `
                $screenName, (Format-WindowRect $rectLeft $rectTop $rectRight $rectBottom))
        }
    }
}

if ($EditorMode) {
    $mcpDeadline = (Get-Date).AddSeconds(180)
    $mcpOk = $false
    $mcpErrorMsg = ''
    while ((Get-Date) -lt $mcpDeadline) {
        if ($editor.HasExited) {
            $mcpErrorMsg = "editor process pid $($editor.Id) exited before MCP came up; check $editorLogFile"
            break
        }
        $logText = ''
        if ($editorLogFile -and (Test-Path -LiteralPath $editorLogFile)) {
            $logText = Get-Content -LiteralPath $editorLogFile -Raw -Encoding UTF8 -ErrorAction SilentlyContinue
        }
        $bindFailed = ($logText -match "LogHttpListener: Error: HttpListener unable to bind to [^`r`n]*:$McpPort")
        $bindCreated = ($logText -match "LogHttpListener: Created new HttpListener on [^`r`n]*:$McpPort")
        $listeners = @(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue)
        $ownListener = @($listeners | Where-Object { $_.OwningProcess -eq $editor.Id })
        if ($bindFailed) {
            $holderDesc = 'no listener'
            if ($listeners.Count -gt 0) {
                $holderPid = $listeners[0].OwningProcess
                $holderName = (Get-Process -Id $holderPid -ErrorAction SilentlyContinue).ProcessName
                if (-not $holderName) { $holderName = 'unknown' }
                $holderDesc = "pid=$holderPid ($holderName)"
            }
            $mcpErrorMsg = "MCPCHECK failed: port $McpPort bind failed in editor pid $($editor.Id); port $McpPort is occupied by $holderDesc"
            break
        }
        if ($bindCreated -and $ownListener.Count -gt 0) {
            $mcpOk = $true
            break
        }
        if ($bindCreated -and $listeners.Count -gt 0 -and $ownListener.Count -eq 0) {
            $holderPid = $listeners[0].OwningProcess
            $holderName = (Get-Process -Id $holderPid -ErrorAction SilentlyContinue).ProcessName
            if (-not $holderName) { $holderName = 'unknown' }
            $mcpErrorMsg = "MCPCHECK failed: port $McpPort is owned by pid=$holderPid ($holderName), not editor pid $($editor.Id)"
            break
        }
        Start-Sleep -Seconds 2
    }
    if (-not $mcpOk) {
        if ([string]::IsNullOrWhiteSpace($mcpErrorMsg)) {
            $listeners = @(Get-NetTCPConnection -LocalPort $McpPort -State Listen -ErrorAction SilentlyContinue)
            if ($listeners.Count -gt 0) {
                $holderPid = $listeners[0].OwningProcess
                $holderName = (Get-Process -Id $holderPid -ErrorAction SilentlyContinue).ProcessName
                if (-not $holderName) { $holderName = 'unknown' }
                $mcpErrorMsg = "MCPCHECK failed: timed out waiting for editor pid $($editor.Id); port $McpPort is owned by pid=$holderPid ($holderName)"
            } else {
                $mcpErrorMsg = "MCPCHECK failed: timed out waiting for editor pid $($editor.Id); no listener on port $McpPort (check $editorLogFile)"
            }
        }
        Write-Host $mcpErrorMsg -ForegroundColor Red
        if (-not $editor.HasExited) {
            Stop-Process -Id $editor.Id -Force -ErrorAction SilentlyContinue
        }
        exit 4
    }
    Write-Host ("MCPCHECK port={0} owner={1} process=UnrealEditor status=ok" -f $McpPort, $editor.Id) -ForegroundColor Green
    Write-Host ("editor is up (pid {0}); mcp: http://127.0.0.1:{1}/mcp; log: {2}" -f $editor.Id, $McpPort, $editorLogFile) -ForegroundColor Green
    Write-Host "press Ctrl+C in this window to leave it running, or close the editor window to stop." -ForegroundColor DarkGray
} else {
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
}


