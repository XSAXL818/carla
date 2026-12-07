# 座舱窗口尺寸探针：读回 Windows 自己的尺寸约束（WM_GETMINMAXINFO），
# 用来证明「钉死」是 OS 级别的限制，而不是我们口头说说。
param([Parameter(Mandatory=$true)][int]$TargetPid)

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class HoloWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] public struct MINMAXINFO {
    public POINT Reserved; public POINT MaxSize; public POINT MaxPosition;
    public POINT MinTrackSize; public POINT MaxTrackSize; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int i);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lp);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
  public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
}
'@

$found = [IntPtr]::Zero
$cb = [HoloWin+EnumWindowsProc]{
  param($h, $l)
  $pid2 = 0
  [void][HoloWin]::GetWindowThreadProcessId($h, [ref]$pid2)
  if ($pid2 -eq $TargetPid -and [HoloWin]::GetWindowLong($h, -16) -ne 0) {
    $script:found = $h
    return $false
  }
  return $true
}
[void][HoloWin]::EnumWindows($cb, [IntPtr]::Zero)
if ($found -eq [IntPtr]::Zero) { Write-Output "NOWINDOW pid=$TargetPid"; exit 1 }

$h = $found
$cr = New-Object HoloWin+RECT
[void][HoloWin]::GetClientRect($h, [ref]$cr)
$wr = New-Object HoloWin+RECT
[void][HoloWin]::GetWindowRect($h, [ref]$wr)
$style = [HoloWin]::GetWindowLong($h, -16)

$size = [Runtime.InteropServices.Marshal]::SizeOf([type][HoloWin+MINMAXINFO])
$mem = [Runtime.InteropServices.Marshal]::AllocHGlobal($size)
try {
  [Runtime.InteropServices.Marshal]::StructureToPtr((New-Object HoloWin+MINMAXINFO), $mem, $false)
  [void][HoloWin]::SendMessage($h, 0x0024, [IntPtr]::Zero, $mem)   # WM_GETMINMAXINFO
  $mmi = [Runtime.InteropServices.Marshal]::PtrToStructure($mem, [type][HoloWin+MINMAXINFO])
  $minX = $mmi.MinTrackSize.X; $minY = $mmi.MinTrackSize.Y
  $maxX = $mmi.MaxTrackSize.X; $maxY = $mmi.MaxTrackSize.Y
} finally {
  [Runtime.InteropServices.Marshal]::FreeHGlobal($mem)
}

$thick  = ($style -band 0x00040000) -ne 0
$maxbox = ($style -band 0x00010000) -ne 0
$zoomed = [HoloWin]::IsZoomed($h)

Write-Output ("HWND=0x{0:X}" -f $h.ToInt64())
Write-Output ("CLIENT={0}x{1}  WINDOW={2}x{3}" -f ($cr.Right-$cr.Left), ($cr.Bottom-$cr.Top), ($wr.Right-$wr.Left), ($wr.Bottom-$wr.Top))
Write-Output ("TRACK_MIN={0}x{1}  TRACK_MAX={2}x{3}" -f $minX, $minY, $maxX, $maxY)
Write-Output ("TRACK_PINNED={0}" -f (($minX -eq $maxX) -and ($minY -eq $maxY)))
Write-Output ("TRACK_MATCHES_CLIENT={0}" -f (($minX -eq ($cr.Right-$cr.Left)) -and ($minY -eq ($cr.Bottom-$cr.Top))))
Write-Output ("STYLE=0x{0:X8} WS_THICKFRAME={1} WS_MAXIMIZEBOX={2} IS_ZOOMED={3}" -f $style, $thick, $maxbox, $zoomed)
