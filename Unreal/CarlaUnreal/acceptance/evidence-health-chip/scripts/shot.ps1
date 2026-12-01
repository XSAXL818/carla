param(
  [Parameter(Mandatory=$true)][string]$Out,
  [int]$ProcId = 0
)
Add-Type -AssemblyName System.Drawing
$src = @'
using System;
using System.Runtime.InteropServices;
public class Win32Shot {
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  public struct RECT { public int Left, Top, Right, Bottom; }
  public struct POINT { public int X, Y; }
}
'@
if (-not ("Win32Shot" -as [type])) { Add-Type -TypeDefinition $src }
$proc = if ($ProcId -ne 0) { Get-Process -Id $ProcId } else { Get-Process UnrealEditor | Select-Object -First 1 }
$hwnd = $proc.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) { Write-Output "NO_WINDOW pid=$($proc.Id)"; exit 2 }
$wr = New-Object Win32Shot+RECT
[void][Win32Shot]::GetWindowRect($hwnd, [ref]$wr)
$cr = New-Object Win32Shot+RECT
[void][Win32Shot]::GetClientRect($hwnd, [ref]$cr)
$w = $cr.Right - $cr.Left
$h = $cr.Bottom - $cr.Top
$pt = New-Object Win32Shot+POINT
$pt.X = 0; $pt.Y = 0
[void][Win32Shot]::ClientToScreen($hwnd, [ref]$pt)
$bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$hdc = $g.GetHdc()
$ok = [Win32Shot]::PrintWindow($hwnd, $hdc, 3)
$g.ReleaseHdc($hdc)
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
Write-Output ("pid={0} hwnd=0x{1:X} printwindow={2} client={3}x{4} clientOrigin=({5},{6}) windowRect=({7},{8})-({9},{10}) out={11}" -f $proc.Id, $hwnd.ToInt64(), $ok, $w, $h, $pt.X, $pt.Y, $wr.Left, $wr.Top, $wr.Right, $wr.Bottom, $Out)
