# Click a client-area coordinate of the editor window.
# The first version failed because SetForegroundWindow is refused for a process
# that does not own the foreground; Slate then never saw the mouse. This one
# attaches to the foreground thread first (the documented way around it), and can
# fall back to posting WM_LBUTTONDOWN/UP straight to the window.
[CmdletBinding()]
param(
    [string]$ProcessName = 'UnrealEditor',
    [Parameter(Mandatory = $true)][int]$X,
    [Parameter(Mandatory = $true)][int]$Y,
    [ValidateSet('input', 'post')][string]$Method = 'input',
    [int]$DelayMs = 120
)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class W32 {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X; public int Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public const uint LEFTDOWN = 0x0002, LEFTUP = 0x0004;
    public const uint WM_MOUSEMOVE = 0x0200, WM_LBUTTONDOWN = 0x0201, WM_LBUTTONUP = 0x0202;
}
'@
$proc = Get-Process -Name $ProcessName -ErrorAction Stop |
    Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
$hwnd = $proc.MainWindowHandle
$rect = New-Object W32+RECT
$null = [W32]::GetClientRect($hwnd, [ref]$rect)
$origin = New-Object W32+POINT
$null = [W32]::ClientToScreen($hwnd, [ref]$origin)
Write-Host ("window hwnd={0} client={1}x{2} client-origin-screen=({3},{4})" -f $hwnd, $rect.R, $rect.B, $origin.X, $origin.Y)

if ($Method -eq 'post') {
    $lp = [IntPtr](($Y -shl 16) -bor ($X -band 0xFFFF))
    $null = [W32]::PostMessage($hwnd, [W32]::WM_MOUSEMOVE, [IntPtr]::Zero, $lp)
    Start-Sleep -Milliseconds 80
    $null = [W32]::PostMessage($hwnd, [W32]::WM_LBUTTONDOWN, [IntPtr]1, $lp)
    Start-Sleep -Milliseconds $DelayMs
    $null = [W32]::PostMessage($hwnd, [W32]::WM_LBUTTONUP, [IntPtr]0, $lp)
    Write-Host ("posted WM_LBUTTONDOWN/UP at client ({0},{1})" -f $X, $Y)
    return
}

$fg = [W32]::GetForegroundWindow()
$fgThread = [W32]::GetWindowThreadProcessId($fg, [IntPtr]::Zero)
$myThread = [W32]::GetCurrentThreadId()
$null = [W32]::AttachThreadInput($myThread, $fgThread, $true)
$null = [W32]::ShowWindow($hwnd, 9)
$null = [W32]::BringWindowToTop($hwnd)
$ok = [W32]::SetForegroundWindow($hwnd)
$null = [W32]::AttachThreadInput($myThread, $fgThread, $false)
Start-Sleep -Milliseconds 400
$fg2 = [W32]::GetForegroundWindow()
Write-Host ("SetForegroundWindow -> {0}; foreground now {1} (target {2})" -f $ok, $fg2, $hwnd)
if ($fg2 -ne $hwnd) { Write-Host 'WARNING: the editor is still not foreground; the click may land on another window' }

$sx = $origin.X + $X; $sy = $origin.Y + $Y
$null = [W32]::SetCursorPos($sx, $sy)
Start-Sleep -Milliseconds 200
[W32]::mouse_event([W32]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds $DelayMs
[W32]::mouse_event([W32]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)
Write-Host ("clicked client ({0},{1}) = screen ({2},{3})" -f $X, $Y, $sx, $sy)
