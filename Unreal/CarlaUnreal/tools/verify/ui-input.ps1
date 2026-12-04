#requires -Version 5.1
<#
  Real mouse/keyboard injection into the -game window (acceptance tool).

  Run this with **Windows PowerShell 5.1** (powershell.exe), not pwsh 7:
  Docs/UE-PLAYBOOK.md records that Add-Type P/Invoke silently no-ops under
  pwsh 7 on this machine, and that Slate buttons need a **hover then press**
  sequence (a bare click is swallowed).

  Actions:
    -Action info                      window handle / rect / foreground state
    -Action hover  -X .. -Y ..        move the pointer and dwell
    -Action click  -X .. -Y ..        hover, dwell, then press+release
    -Action type   -Text ..           send literal keys to the focused control
    -Action key    -Text "^a"         SendKeys syntax (^ ENTER etc. in braces)

  Coordinates are SCREEN pixels and are the same numbers you measure in a
  PrintWindow(PW_CLIENTONLY) capture of a window at 0,0.
#>
param(
  [Parameter(Mandatory)][int]$TargetPid,
  [Parameter(Mandatory)][ValidateSet('info','hover','click','type','key')][string]$Action,
  [int]$X = 0,
  [int]$Y = 0,
  [string]$Text = '',
  [int]$SettleMs = 900
)

$sig = @'
using System;
using System.Runtime.InteropServices;
public class Inp {
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
}
'@
if (-not ('Inp' -as [type])) { Add-Type -TypeDefinition $sig }

$p = Get-Process -Id $TargetPid -ErrorAction Stop
$hwnd = $p.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) { Write-Error "pid $TargetPid has no main window"; exit 2 }
$r = New-Object Inp+RECT
[Inp]::GetWindowRect($hwnd, [ref]$r) | Out-Null

switch ($Action) {
  'info' {
    Write-Host ("INFO hwnd={0} rect=({1},{2})-({3},{4}) {5}x{6} foreground={7} title={8}" -f `
      $hwnd, $r.Left, $r.Top, $r.Right, $r.Bottom, ($r.Right-$r.Left), ($r.Bottom-$r.Top), `
      ([Inp]::GetForegroundWindow() -eq $hwnd), $p.MainWindowTitle)
    exit 0
  }
  'hover' {
    [Inp]::SetForegroundWindow($hwnd) | Out-Null
    [Inp]::BringWindowToTop($hwnd) | Out-Null
    Start-Sleep -Milliseconds 250
    [Inp]::SetCursorPos($X, $Y) | Out-Null
    Start-Sleep -Milliseconds $SettleMs
    Write-Host ("HOVER x={0} y={1} foreground={2}" -f $X, $Y, ([Inp]::GetForegroundWindow() -eq $hwnd))
    exit 0
  }
  'click' {
    [Inp]::SetForegroundWindow($hwnd) | Out-Null
    [Inp]::BringWindowToTop($hwnd) | Out-Null
    Start-Sleep -Milliseconds 250
    [Inp]::SetCursorPos($X, $Y) | Out-Null
    Start-Sleep -Milliseconds $SettleMs                 # hover first (Slate needs it)
    [Inp]::mouse_event(0x0001, 0, 0, 0, [UIntPtr]::Zero) # MOUSEEVENTF_MOVE
    Start-Sleep -Milliseconds 120
    [Inp]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero) # LEFTDOWN
    Start-Sleep -Milliseconds 140
    [Inp]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero) # LEFTUP
    Start-Sleep -Milliseconds 250
    Write-Host ("CLICK x={0} y={1} foreground={2}" -f $X, $Y, ([Inp]::GetForegroundWindow() -eq $hwnd))
    exit 0
  }
  'type' {
    Add-Type -AssemblyName System.Windows.Forms
    [System.Windows.Forms.SendKeys]::SendWait($Text)
    Start-Sleep -Milliseconds 200
    Write-Host ("TYPE '{0}'" -f $Text)
    exit 0
  }
  'key' {
    Add-Type -AssemblyName System.Windows.Forms
    [System.Windows.Forms.SendKeys]::SendWait($Text)
    Start-Sleep -Milliseconds 200
    Write-Host ("KEY '{0}'" -f $Text)
    exit 0
  }
}
