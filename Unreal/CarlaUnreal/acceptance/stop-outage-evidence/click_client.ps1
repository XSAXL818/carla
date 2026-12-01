# Click at a client-area coordinate of a window owned by a process name.
# UE's -game window is a plain Win32 window; Slate reads ordinary mouse input, so
# a real SendInput click (not a WM_LBUTTONDOWN post) is what a user does.
[CmdletBinding()]
param(
    [string]$ProcessName = 'CarlaUnreal',
    [Parameter(Mandatory = $true)][int]$X,
    [Parameter(Mandatory = $true)][int]$Y,
    [switch]$MoveOnly,
    [int]$DelayMs = 120
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms | Out-Null
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win32Click {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X; public int Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    public const uint LEFTDOWN = 0x0002, LEFTUP = 0x0004, MOVE = 0x0001;
}
'@
$proc = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue |
    Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $proc) { throw "no window for process $ProcessName" }
$hwnd = $proc.MainWindowHandle
$rect = New-Object Win32Click+RECT
$null = [Win32Click]::GetClientRect($hwnd, [ref]$rect)
Write-Host ("window '{0}' hwnd={1} client={2}x{3} title='{4}'" -f $proc.ProcessName, $hwnd, $rect.R, $rect.B, $proc.MainWindowTitle)
if ($X -ge $rect.R -or $Y -ge $rect.B) { throw "click ($X,$Y) is outside the client area ($($rect.R)x$($rect.B))" }

$null = [Win32Click]::ShowWindow($hwnd, 9)   # SW_RESTORE
$null = [Win32Click]::SetForegroundWindow($hwnd)
Start-Sleep -Milliseconds 250
$fg = [Win32Click]::GetForegroundWindow()
if ($fg -ne $hwnd) { Write-Host "WARNING: foreground is $fg, not $hwnd" }

$origin = New-Object Win32Click+POINT
$origin.X = 0; $origin.Y = 0
$null = [Win32Click]::ClientToScreen($hwnd, [ref]$origin)
$sx = $origin.X + $X; $sy = $origin.Y + $Y
Write-Host ("client ({0},{1}) -> screen ({2},{3})" -f $X, $Y, $sx, $sy)
$null = [Win32Click]::SetCursorPos($sx, $sy)
Start-Sleep -Milliseconds 150
if (-not $MoveOnly) {
    [Win32Click]::mouse_event([Win32Click]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds $DelayMs
    [Win32Click]::mouse_event([Win32Click]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)
    Write-Host 'clicked'
} else {
    Write-Host 'moved (no click)'
}
