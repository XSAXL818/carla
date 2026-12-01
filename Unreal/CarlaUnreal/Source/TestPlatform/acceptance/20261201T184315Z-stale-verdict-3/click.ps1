# Click inside the editor's game window using client-area coordinates (the same
# space capture_panel.ps1 writes).  Prints the mapping it used so a screenshot
# and the click can be correlated.
# Usage: pwsh -NoProfile -File click.ps1 -X 800 -Y 700 [-Double]
param(
    [Parameter(Mandatory = $true)][int]$X,
    [Parameter(Mandatory = $true)][int]$Y,
    [switch]$Double,
    [string]$ProcessName = "UnrealEditor"
)

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Inp2 {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
  public const uint LEFTDOWN = 0x0002, LEFTUP = 0x0004;
}
'@

$p = Get-Process $ProcessName | Sort-Object StartTime | Select-Object -Last 1
$h = $p.MainWindowHandle
[Inp2]::SetForegroundWindow($h) | Out-Null
$r = New-Object Inp2+RECT
[Inp2]::GetClientRect($h, [ref]$r) | Out-Null
$pt = New-Object Inp2+POINT
$pt.X = $X; $pt.Y = $Y
[Inp2]::ClientToScreen($h, [ref]$pt) | Out-Null
Write-Host ("client {0}x{1} -> screen ({2},{3})" -f $r.R, $r.B, $pt.X, $pt.Y)
[Inp2]::SetCursorPos($pt.X, $pt.Y) | Out-Null
Start-Sleep -Milliseconds 400
[Inp2]::mouse_event([Inp2]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 80
[Inp2]::mouse_event([Inp2]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)
if ($Double) {
    Start-Sleep -Milliseconds 120
    [Inp2]::mouse_event([Inp2]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [Inp2]::mouse_event([Inp2]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)
}
Write-Host "clicked $X,$Y"
