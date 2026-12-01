# Real injected mouse click for a UE -game window (Slate needs a real focus change
# and a real WM_MOUSEMOVE; PostMessage does nothing -- see project UE-PLAYBOOK).
# Coordinates are CLIENT pixels; measured from the capture, not estimated.
param(
    [Parameter(Mandatory = $true)][int]$X,
    [Parameter(Mandatory = $true)][int]$Y,
    [int]$Retries = 10,
    [string]$ProcessName = "UnrealEditor"
)
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win32In19 {
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hWnd, ref POINT lpPoint);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint dwFlags, int dx, int dy, uint dwData, IntPtr dwExtraInfo);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern IntPtr SetActiveWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
  [DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr hWnd, bool fAltTab);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint idAttach, uint idAttachTo, bool fAttach);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow2();
  public struct RECT { public int Left, Top, Right, Bottom; }
  public struct POINT { public int X, Y; }
}
"@

$procs = @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
if ($procs.Count -eq 0) { Write-Output "no process named '$ProcessName'"; exit 1 }
$h = [IntPtr]::Zero
foreach ($p in $procs) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $h = $p.MainWindowHandle; break } }
if ($h -eq [IntPtr]::Zero) { Write-Output 'no main window'; exit 1 }

$target = New-Object Win32In19+POINT
$target.X = $X
$target.Y = $Y
[Win32In19]::ClientToScreen($h, [ref]$target) | Out-Null

$myThread = [Win32In19]::GetCurrentThreadId()
$focused = $false
for ($i = 0; $i -lt $Retries; $i++) {
    $fore = [Win32In19]::GetForegroundWindow()
    $foreThread = [Win32In19]::GetWindowThreadProcessId($fore, [IntPtr]::Zero)
    if ($foreThread -ne 0 -and $foreThread -ne $myThread) {
        [Win32In19]::AttachThreadInput($myThread, $foreThread, $true) | Out-Null
    }
    [Win32In19]::ShowWindow($h, 9) | Out-Null
    [Win32In19]::BringWindowToTop($h) | Out-Null
    [Win32In19]::SetForegroundWindow($h) | Out-Null
    [Win32In19]::SwitchToThisWindow($h, $true) | Out-Null
    [Win32In19]::SetActiveWindow($h) | Out-Null
    if ($foreThread -ne 0 -and $foreThread -ne $myThread) {
        [Win32In19]::AttachThreadInput($myThread, $foreThread, $false) | Out-Null
    }
    Start-Sleep -Milliseconds 400
    if ([Win32In19]::GetForegroundWindow() -eq $h) { $focused = $true; break }
    Start-Sleep -Milliseconds 300
}
if (-not $focused) {
    Write-Output 'FOCUS FAILED - no clicks sent'
    exit 2
}

$DOWN = 0x0002; $UP = 0x0004; $MOVE = 0x0001
[Win32In19]::SetCursorPos($target.X - 40, $target.Y - 40) | Out-Null
Start-Sleep -Milliseconds 120
[Win32In19]::SetCursorPos($target.X, $target.Y) | Out-Null
[Win32In19]::mouse_event($MOVE, 1, 1, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 120
[Win32In19]::mouse_event($MOVE, -1, -1, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 400
[Win32In19]::mouse_event($DOWN, 0, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 90
[Win32In19]::mouse_event($UP, 0, 0, 0, [IntPtr]::Zero)
Write-Output "clicked client ($X,$Y) -> screen ($($target.X),$($target.Y)) focused=$focused"
