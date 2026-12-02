param(
  [Parameter(Mandatory=$true)][int]$ProcessId,
  [Parameter(Mandatory=$true)][string]$Out,
  [int]$RestorePid = 0,
  [int]$SettleMs = 2500
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public class W2 {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern int GetWindowTextLength(IntPtr h);
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
}
'@
$targets = New-Object System.Collections.ArrayList
$cb = [W2+EnumProc]{
  param($h, $l)
  $pid2 = 0
  [void][W2]::GetWindowThreadProcessId($h, [ref]$pid2)
  if ($pid2 -eq $ProcessId -and [W2]::IsWindowVisible($h)) {
    $r = New-Object W2+RECT
    [void][W2]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $hh = $r.Bottom - $r.Top
    if ($w -gt 200 -and $hh -gt 200) {
      $sb = New-Object System.Text.StringBuilder 256
      [void][W2]::GetWindowText($h, $sb, 256)
      $cb2 = New-Object System.Text.StringBuilder 256
      [void][W2]::GetClassName($h, $cb2, 256)
      [void]$targets.Add([pscustomobject]@{ H = $h; W = $w; Hh = $hh; X = $r.Left; Y = $r.Top; Title = $sb.ToString(); Cls = $cb2.ToString() })
    }
  }
  return $true
}
[void][W2]::EnumWindows($cb, [IntPtr]::Zero)
if ($targets.Count -eq 0) { throw "no visible window >200x200 for pid $ProcessId" }
$t = $targets | Sort-Object { $_.W * $_.Hh } -Descending | Select-Object -First 1
$prevFg = [W2]::GetForegroundWindow()
Write-Output ("hwnd=0x{0:X} title='{1}' class='{2}' {3}x{4} at {5},{6}" -f [int64]$t.H, $t.Title, $t.Cls, $t.W, $t.Hh, $t.X, $t.Y)

# raise the window (SW_RESTORE + topmost bounce + SetForegroundWindow)
[void][W2]::ShowWindow($t.H, 9)
[void][W2]::SetWindowPos($t.H, [IntPtr](-1), 0, 0, 0, 0, 0x0003)   # TOPMOST, NOMOVE|NOSIZE
[void][W2]::SetWindowPos($t.H, [IntPtr](-2), 0, 0, 0, 0, 0x0003)   # NOTOPMOST
[void][W2]::SetForegroundWindow($t.H)
Start-Sleep -Milliseconds $SettleMs

$bmp = New-Object System.Drawing.Bitmap($t.W, $t.Hh)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$hdc = $g.GetHdc()
$ok = [W2]::PrintWindow($t.H, $hdc, 3)
$g.ReleaseHdc($hdc)
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Output "CAPTURED hwnd=0x$('{0:X}' -f [int64]$t.H) printwindow=$ok -> $Out"

if ($RestorePid -gt 0) {
  $game = Get-Process -Id $RestorePid -ErrorAction SilentlyContinue
  if ($game -and $game.MainWindowHandle -ne 0) {
    [void][W2]::SetForegroundWindow($game.MainWindowHandle)
    Write-Output ("restored foreground to pid {0} ({1})" -f $RestorePid, $game.ProcessName)
  } else {
    [void][W2]::SetForegroundWindow($prevFg)
    Write-Output "restored previous foreground"
  }
}
