# Capture the editor (game window) as a PNG. Read-only: it only brings the window
# to the front and copies screen pixels.
param([string]$Evidence = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\evidence-27', [string]$Out = 's4-panel-theme.png')
$src = @'
using System;
using System.Runtime.InteropServices;
public class Win32Cap {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
'@
Add-Type -TypeDefinition $src
Add-Type -AssemblyName System.Drawing

$pid_ = [int](Get-Content (Join-Path $Evidence 'editor-shortname.pid'))
$p = Get-Process -Id $pid_ -ErrorAction Stop
$h = $p.MainWindowHandle
"pid=$pid_ mainWindowHandle=$h title='$($p.MainWindowTitle)'"
if ($h -eq 0) { throw 'no main window handle for the editor process' }

# place the window at 0,0 with a known size so the capture is deterministic
[void][Win32Cap]::ShowWindow($h, 9)              # SW_RESTORE
[void][Win32Cap]::SetWindowPos($h, [IntPtr]::Zero, 0, 0, 1280, 720, 0x0040)  # SWP_SHOWWINDOW
[void][Win32Cap]::SetForegroundWindow($h)
Start-Sleep -Seconds 2

$r = New-Object Win32Cap+RECT
[void][Win32Cap]::GetWindowRect($h, [ref]$r)
"window rect: $($r.Left),$($r.Top) -> $($r.Right),$($r.Bottom)  ($(($r.Right-$r.Left))x$(($r.Bottom-$r.Top)))"

$w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
$bmp = New-Object System.Drawing.Bitmap $w, $ht
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.Left, $r.Top, 0, 0, (New-Object System.Drawing.Size $w, $ht))
$path = Join-Path $Evidence $Out
$bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()
"saved $path ($((Get-Item $path).Length) bytes) at $((Get-Date).ToString('o'))"
