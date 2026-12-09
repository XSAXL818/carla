# Launch the holographic cockpit (the new front end) in its own window.
#
# The cockpit is not a plugin window and not the native Slate panel: it is a
# UMG shell (WBP_CarlaHoloCockpit) added to the game viewport of a run that
# starts on L_HoloConfigUi. The module decides that from the start map
# (TestPlatform.HoloUi = -1), so this script's only job is to start the engine
# on the right map and put the window somewhere sane.
#
# Why this script exists at all: the window size. The cockpit's artwork is
# designed on a fixed 1920x1080 canvas and is scaled to fit whatever the
# viewport is, so the run looks right at any size -- but a 1920-wide window
# does not fit a 1920-wide desktop (it needs the border and title bar on top
# of that, so it straddles two monitors). The default here is 1600x900:
# 16:9 like the design, and small enough to sit inside the primary display's
# work area. -ResX/-ResY can override it; the aspect ratio is enforced
# against -ResX unless -FreeAspect is given.
#
# The engine restores the window position and size it saved last time, so the
# script moves the window onto the chosen monitor after it appears and then
# verifies the result with GetWindowRect. It never claims success it did not
# measure: the placement line is printed from the rect the engine actually
# ended up with.
#
# The cockpit is a CARLA RPC server itself -- the Carla game mode starts one on
# every -game run of this project. Two consequences, both handled here:
#
#   1. The cockpit takes its own RPC port (-carla-rpc-port, default 2020) so
#      it never fights a simulator for port 2000. A simulator on 2000 and the
#      backend pointed at 2000 is the arrangement that works.
#   2. Only cockpit instances are refused (exit 3) or killed (-KillExisting).
#      Another UnrealEditor on this machine may hold unsaved work; the
#      cockpit can share the machine with it, so this script leaves it alone.
#
# For live data, run a simulator on port 2000 in a separate process and point
# the backend at it:
#
#   UnrealEditor.exe <project> /Game/Carla/Maps/Town10HD_Opt -game -windowed `
#       -ResX=480 -ResY=270 -nosound -carla-rpc-port=2000
#
# then start the backend with CARLA_PORT=2000 and ask it for a preview:
#
#   POST http://127.0.0.1:8765/sessions/preview_map  {"map":"Town10HD"}
#
#   pwsh -File run-holo-cockpit.ps1                     # 1600x900 on the primary display (engine default quality)
#   pwsh -File run-holo-cockpit.ps1 -LowQuality         # project lowest quality list (Docs/LOW-QUALITY-LAUNCH.md)
#   pwsh -File run-holo-cockpit.ps1 -Screen 100         # override r.ScreenPercentage
#   pwsh -File run-holo-cockpit.ps1 -ShowFps             # with the frame-rate overlay
#   pwsh -File run-holo-cockpit.ps1 -ResX 1280          # 1280x720 (aspect follows)
#   pwsh -File run-holo-cockpit.ps1 -Monitor secondary   # the other display
#   pwsh -File run-holo-cockpit.ps1 -Backend 127.0.0.1:8791
#   pwsh -File run-holo-cockpit.ps1 -KillExisting        # end a cockpit that is already running
#   pwsh -File run-holo-cockpit.ps1 -ResolveOnly         # print the plan and exit
#
# One cockpit at a time: two cockpit instances fight over the RPC port and
# the backend endpoint. Only cockpit instances are refused (exit 3) or ended
# (-KillExisting). Another UnrealEditor on this machine may hold unsaved work,
# and the cockpit runs on its own RPC port, so it can share the machine with
# it; this script leaves other UE processes alone.
[CmdletBinding()]
param(
    # The client size of the cockpit window. -ResY follows -ResX at 16:9
    # unless -ResY is given explicitly.
    [int]$ResX = 1600,

    [int]$ResY = 0,

    # Keep the requested height instead of deriving it from -ResX.
    [switch]$FreeAspect,

    # Optional render resolution percentage override (0 = keep engine default,
    # or 70 when -LowQuality is set without -Screen).
    [int]$Screen = 0,

    # Opt in to the project's lowest quality settings (Docs/LOW-QUALITY-LAUNCH.md).
    # Off by default so the cockpit uses the engine's default quality.
    [switch]$LowQuality,

    # Draw the frame-rate overlay. It is drawn over the image, so it
    # contaminates screenshots -- opt-in, never the default.
    [switch]$ShowFps,

    # The display the window must stay inside: primary (default), secondary,
    # or a 1-based index into [System.Windows.Forms.Screen]::AllScreens.
    [string]$Monitor = 'primary',

    [string]$Backend = 'http://127.0.0.1:8765',

    # the cockpit's own entry level; the module keys the front end off it
    [string]$Map = '/Game/TestPlatform/Maps/L_HoloConfigUi',

    # The cockpit is a CARLA RPC server itself (the Carla game mode starts
    # one), so it must not take the port the simulator uses. 2000 is the
    # simulator's port; the cockpit gets a private one, and the backend is
    # pointed at the simulator, never at the cockpit.
    [int]$CarlaPort = 2020,

    # end a cockpit that is already running before starting a new one
    [switch]$KillExisting,

    # print the plan and exit without touching any process
    [switch]$ResolveOnly,

    # explicit engine override; otherwise platform.config.json, the
    # environment, the .uproject association registry entry, or a common
    # install directory decide
    [string]$EnginePath = ''
)

$ErrorActionPreference = 'Continue'

function Stop-Clean([string]$Message) {
    Write-Host $Message -ForegroundColor Red
    exit 2
}

. (Join-Path $PSScriptRoot 'lib/resolve-config.ps1')
. (Join-Path $PSScriptRoot 'lib/quality.ps1')

# Use engine default quality unless -LowQuality, -Screen, or -ShowFps is explicitly
# requested.
$cvars = @()
if ($LowQuality) {
    $effectiveScreen = if ($Screen -gt 0) { $Screen } else { 70 }
    $cvars = @(Get-PlatformQualityCmds -Screen $effectiveScreen -ShowFps:$ShowFps)
} else {
    if ($Screen -gt 0) { $cvars += "r.ScreenPercentage $Screen" }
    if ($ShowFps) { $cvars += 'stat fps'; $cvars += 'stat unit' }
}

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
    Stop-Clean ("cannot find a .uproject under {0}" -f (Join-Path $repoRoot 'Unreal'))
}

$engineResolved = Resolve-PlatformEngine -CliPath $EnginePath -RepoRoot $repoRoot -Uproject $project -Config $platformConfig
if (-not $engineResolved.Exists) {
    Stop-Clean ("missing UnrealEditor.exe: {0} (from {1}); fix that value or run toolssetup.ps1" -f $engineResolved.Executable, $engineResolved.Source)
}
$engine = $engineResolved.Executable

# --- backend endpoint ------------------------------------------------------
# The cockpit polls the backend for its catalog and its session status, so the
# endpoint it is given must be the one the backend listens on. The scheme is
# added when it is missing and the trailing slash is dropped, exactly like
# FTestPlatformApi::RootUrl() does, so the two agree on the string.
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

try {
    $backendUrl = ConvertTo-BackendUrl -Url $Backend
    $backendUri = $null
    if (-not [System.Uri]::TryCreate($backendUrl, [System.UriKind]::Absolute, [ref]$backendUri) -or
        -not $backendUri.IsAbsoluteUri -or $backendUri.Host -eq '') {
        Stop-Clean "invalid -Backend value: '$Backend'"
    }
} catch {
    Stop-Clean $_.Exception.Message
}

# --- window size -----------------------------------------------------------
# The design canvas is 1920x1080 (16:9). Keeping the window at that ratio
# means the artwork is scaled by one factor instead of being stretched, so the
# cockpit looks the same at any size.
$DesignAspect = 1920.0 / 1080.0
if (-not $FreeAspect -and $ResY -le 0) {
    $ResY = [int][Math]::Round($ResX / $DesignAspect)
}
if ($ResY -le 0) {
    Stop-Clean ("-{0}x{1} is not a usable size" -f $ResX, $ResY)
}
if ($ResX -lt 640 -or $ResY -lt 360) {
    Stop-Clean ("-{0}x{1} is too small to show the cockpit (the smallest readable size is 640x360)" -f $ResX, $ResY)
}

# --- target display --------------------------------------------------------
$borderLeft = -8
$borderTop = -31
$borderRight = 8
$borderBottom = 8

$holoHelperLoaded = ('HoloPlacement' -as [type]) -ne $null
if (-not $holoHelperLoaded) {
    try {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class HoloPlacement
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
    public static extern bool AdjustWindowRectEx(ref RECT lpRect, uint dwStyle, bool bMenu, uint dwExStyle);

    public const uint WS_OVERLAPPEDWINDOW = 0x00CF0000;
    public const uint WS_EX_APPWINDOW = 0x00040000;
    public const uint SWP_NOZORDER = 0x0004;
    public const uint SWP_NOACTIVATE = 0x0010;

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

    // The largest visible, titled top-level window of that process: the
    // engine's splash screen belongs to the same process and is far smaller,
    // so picking the biggest window skips it.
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
}
'@
        $holoHelperLoaded = $true
    } catch {
        Write-Warning ("window placement disabled: cannot compile Win32 helper ({0})" -f $_.Exception.Message)
    }
}
if ($holoHelperLoaded) {
    $null = [HoloPlacement]::TryGetStandardBorder([ref]$borderLeft, [ref]$borderTop, [ref]$borderRight, [ref]$borderBottom)
}
$NonClientWidth = $borderRight - $borderLeft   # measured: a 1920 client is a 1936 outer frame (16 px)
$NonClientHeight = $borderBottom - $borderTop  # measured: title bar + borders (39 px)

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
            Stop-Clean ("invalid -Monitor value: '{0}' (this machine reports {1} screen(s); use primary, secondary or 1..{1})" -f $text, $screens.Count)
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
            Stop-Clean ("invalid -Monitor value: '{0}' (use primary, secondary or a 1-based screen index)" -f $text)
        }
    }
}

$targetScreen = $null
try {
    $targetScreen = Get-TargetScreen -Name $Monitor
} catch {
    Write-Warning ("window placement disabled: cannot read the screen list ({0})" -f $_.Exception.Message)
}

$requestedResX = $ResX
$requestedResY = $ResY
$screenName = 'unknown'
$windowArea = $null
$winX = $null
$winY = $null
if ($targetScreen) {
    $screenName = ($targetScreen.DeviceName -split '\\')[-1]
    $windowArea = $targetScreen.WorkingArea
    # Clamp the client size, not the window size: the engine treats -ResX/-ResY
    # as the render size, so the outer frame is that plus the margins above.
    $maxResX = [Math]::Max(640, $windowArea.Width - $NonClientWidth)
    $maxResY = [Math]::Max(360, $windowArea.Height - $NonClientHeight)
    $didClamp = $false
    if ($ResX -gt $maxResX) { $ResX = $maxResX; $didClamp = $true }
    if ($ResY -gt $maxResY) { $ResY = $maxResY; $didClamp = $true }
    $winX = $windowArea.Left - $borderLeft
    $winY = $windowArea.Top - $borderTop
    Write-Host ("target monitor: {0} work area {1}x{2} at ({3},{4}) winX={5} winY={6}" -f $screenName, $windowArea.Width, $windowArea.Height, $windowArea.Left, $windowArea.Top, $winX, $winY) -ForegroundColor DarkGray
    if ($didClamp) {
        Write-Host ("requested {0}x{1} -> clamped to {2}x{3} (it must fit the work area)" -f $requestedResX, $requestedResY, $ResX, $ResY) -ForegroundColor Yellow
    }
}

if ($ResolveOnly) {
    $winPosText = if ($targetScreen) { "winX=$winX winY=$winY" } else { 'winX=none winY=none' }
    Write-Host ("HOLORESOLVE res={0}x{1} (requested {2}x{3}, aspect={4}, monitor={5}, workArea={6}, {7})" -f $ResX, $ResY, $requestedResX, $requestedResY, $(if ($FreeAspect) { 'free' } else { '16:9' }), $screenName, $(if ($windowArea) { "$($windowArea.Width)x$($windowArea.Height)" } else { 'unknown' }), $winPosText) -ForegroundColor Cyan
    Write-Host ("HOLORESOLVE map={0} backend={1} engine={2} carla-rpc-port={3}" -f $Map, $backendUrl, $engine, $CarlaPort) -ForegroundColor Cyan
    $qualityLabel = if ($LowQuality) { 'lowest' } else { 'default' }
    $screenLabel = if ($Screen -gt 0) { "$Screen" } elseif ($LowQuality) { '70' } else { 'default' }
    $cmdsLabel = if ($cvars.Count -gt 0) { $cvars -join ' ' } else { 'none' }
    Write-Host ("HOLORESOLVE quality={0} screen={1} fps={2} cmds={3}" -f $qualityLabel, $screenLabel, $(if ($ShowFps) { 'on' } else { 'off' }), $cmdsLabel) -ForegroundColor Cyan
    exit 0
}

# --- one cockpit at a time -------------------------------------------------
# Only *cockpit* instances are refused or killed here. Another UnrealEditor
# on this machine may hold unsaved work, and the cockpit runs on its own RPC
# port, so the two can coexist; ending somebody else's editor is not this
# script's business.
$cockpitProcs = @()
$otherUEProcs = @()
foreach ($process in @(Get-Process UnrealEditor, LiveCodingConsole -ErrorAction SilentlyContinue)) {
    $commandLine = ''
    try {
        $commandLine = (Get-CimInstance Win32_Process -Filter ("ProcessId = {0}" -f $process.Id)).CommandLine
    } catch { }
    if ($commandLine -and $commandLine.Contains($Map)) { $cockpitProcs += $process } else { $otherUEProcs += $process }
}
if ($cockpitProcs.Count -gt 0) {
    Write-Host "检测到已运行的座舱实例 $($cockpitProcs.Count) 个：" -ForegroundColor Yellow
    foreach ($process in $cockpitProcs) {
        $started = '(无法读取)'
        try { $started = $process.StartTime.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
        Write-Host ("    {0} pid {1} 启动时间 {2}" -f $process.ProcessName, $process.Id, $started) -ForegroundColor Yellow
    }
    if (-not $KillExisting) {
        Write-Host "未加 -KillExisting：不杀这些进程，本次不启动座舱。" -ForegroundColor Yellow
        Write-Host "（退出码 3 = 检测到已运行的座舱实例）" -ForegroundColor DarkGray
        exit 3
    }
    foreach ($process in $cockpitProcs) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
    Start-Sleep -Seconds 3
    Write-Host "已结束 $($cockpitProcs.Count) 个座舱进程。" -ForegroundColor Yellow
}
if ($otherUEProcs.Count -gt 0) {
    Write-Host ("另有 $($otherUEProcs.Count) 个非座舱 UE 进程在运行：") -ForegroundColor Yellow
    foreach ($process in $otherUEProcs) {
        $started = '(无法读取)'
        try { $started = $process.StartTime.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
        Write-Host ("    {0} pid {1} 启动时间 {2}" -f $process.ProcessName, $process.Id, $started) -ForegroundColor Yellow
    }
    Write-Host "座舱用自己的 RPC 端口 $CarlaPort，不与它们冲突；本脚本不会结束它们。" -ForegroundColor DarkGray
}

# --- backend ---------------------------------------------------------------
# The cockpit's panel polls the backend as soon as it is up, so the backend
# has to answer before the engine starts. If it already does, the existing
# one is used as it is.
$healthy = $false
try {
    $null = Invoke-WebRequest "$backendUrl/health" -TimeoutSec 4
    $healthy = $true
} catch { }
if ($healthy) {
    Write-Host "backend already answering at $backendUrl" -ForegroundColor DarkGray
}

# --- launch ----------------------------------------------------------------
# Saved/ is git-ignored, so the log never lands in the working tree.
$logDir = Join-Path (Split-Path $project) 'Saved/holo'
if (-not (Test-Path -LiteralPath $logDir)) {
    New-Item -ItemType Directory -Path $logDir -Force | Out-Null
}
$log = Join-Path $logDir 'holo_run.log'

$arguments = @(
    $project, $Map, '-game', '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound',
    "-carla-rpc-port=$CarlaPort",
    "-TestPlatformBackend=$backendUrl", ("-ABSLOG=" + $log)
)
if ($targetScreen -and $null -ne $winX -and $null -ne $winY) {
    $arguments += @("-WinX=$winX", "-WinY=$winY")
}
if ($cvars.Count -gt 0) {
    $arguments += ("-ExecCmds=" + ($cvars -join ','))
}

$winPosLaunchText = if ($targetScreen -and $null -ne $winX -and $null -ne $winY) { "winX=$winX winY=$winY" } else { 'winX=default winY=default' }
Write-Host ("launching the holographic cockpit {0}x{1} on {2} {3} (map {4})" -f $ResX, $ResY, $screenName, $winPosLaunchText, $Map) -ForegroundColor Cyan
$editor = Start-Process -FilePath $engine -ArgumentList $arguments -PassThru

# --- place the window ------------------------------------------------------
# Border-compensated -WinX=/-WinY= are passed at launch so the window opens
# inside the target work area on Frame 0; this loop verifies and serves as
# defense-in-depth if the engine overrides placement later in startup.
if ($targetScreen -and $holoHelperLoaded) {
    $handle = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $deadline) {
        if ($editor.HasExited) { break }
        $handle = [HoloPlacement]::FindLargestWindow($editor.Id, 640, 360)
        if ($handle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 250
    }

    if ($handle -eq [IntPtr]::Zero) {
        Write-Warning "no cockpit window appeared within 30 s; cannot place it" -ForegroundColor Yellow
    } else {
        $rect = New-Object HoloPlacement+RECT
        for ($attempt = 1; $attempt -le 3; $attempt++) {
            if ($editor.HasExited) { break }
            [HoloPlacement]::GetWindowRect($handle, [ref]$rect) | Out-Null
            $inside = ($rect.Left -ge $windowArea.Left) -and ($rect.Top -ge $windowArea.Top) -and ($rect.Right -le ($windowArea.Left + $windowArea.Width)) -and ($rect.Bottom -le ($windowArea.Top + $windowArea.Height))
            if ($inside) {
                Write-Host ("window placement attempt {0} (initial): L={1} T={2} R={3} B={4} ({5}x{6}) inside {7}? {8}" -f $attempt, $rect.Left, $rect.Top, $rect.Right, $rect.Bottom, ($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top), $screenName, $inside) -ForegroundColor DarkGray
            } else {
                $width = $rect.Right - $rect.Left
                $height = $rect.Bottom - $rect.Top
                # Move without resizing: the engine has already sized the window
                # from -ResX/-ResY, and resizing here would fight the aspect the
                # engine settled on.
                $null = [HoloPlacement]::SetWindowPos($handle, [IntPtr]::Zero, $windowArea.Left, $windowArea.Top, $width, $height, ([HoloPlacement]::SWP_NOZORDER -bor [HoloPlacement]::SWP_NOACTIVATE))
            }
            Start-Sleep -Milliseconds 800
            # Re-check after 800 ms in case the engine re-applies its saved position while finishing startup.
            [HoloPlacement]::GetWindowRect($handle, [ref]$rect) | Out-Null
            $inside = ($rect.Left -ge $windowArea.Left) -and ($rect.Top -ge $windowArea.Top) -and ($rect.Right -le ($windowArea.Left + $windowArea.Width)) -and ($rect.Bottom -le ($windowArea.Top + $windowArea.Height))
            Write-Host ("window placement attempt {0}: L={1} T={2} R={3} B={4} ({5}x{6}) inside {7}? {8}" -f $attempt, $rect.Left, $rect.Top, $rect.Right, $rect.Bottom, ($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top), $screenName, $inside) -ForegroundColor DarkGray
            if ($inside) { break }
        }
        [HoloPlacement]::GetWindowRect($handle, [ref]$rect) | Out-Null
        $inside = ($rect.Left -ge $windowArea.Left) -and ($rect.Top -ge $windowArea.Top) -and ($rect.Right -le ($windowArea.Left + $windowArea.Width)) -and ($rect.Bottom -le ($windowArea.Top + $windowArea.Height))
        Write-Host ("WINDOWCHECK monitor={0} work=L{1} T{2} R{3} B{4} rect=L{5} T={6} R={7} B={8} inside={9}" -f $screenName, $windowArea.Left, $windowArea.Top, ($windowArea.Left + $windowArea.Width), ($windowArea.Top + $windowArea.Height), $rect.Left, $rect.Top, $rect.Right, $rect.Bottom, $inside) -ForegroundColor $(if ($inside) { 'Green' } else { 'Red' })
    }
}

# --- readiness -------------------------------------------------------------
# The module logs its own marker when the cockpit is in the viewport; that is
# the line to wait for, not the engine's generic "world up for play".
$deadline = (Get-Date).AddMinutes(8)
$ready = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    if ($editor.HasExited) { break }
    if (Test-Path -LiteralPath $log) {
        $hit = Select-String -Path $log -Pattern 'holographic cockpit added to the game viewport' -Quiet
        if ($hit) {
            $ready = $true
            break
        }
    }
}

if ($ready) {
    Write-Host ("cockpit is up (pid {0}); log: {1}" -f $editor.Id, $log) -ForegroundColor Green
    Write-Host "press Ctrl+C in this window to leave it running, or close the game window to stop." -ForegroundColor DarkGray
} else {
    Write-Host ("the cockpit marker never appeared - check {0}" -f $log) -ForegroundColor Red
}
