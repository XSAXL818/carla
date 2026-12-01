# C3: freeze the game thread 13 s while a healthy backend is up.  The panel must
# keep 「健康 · 正常」 (plus a "tick 中断" trace), never 「已退出」/「没有应答」.
[CmdletBinding()]
param()
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here 'a-editor.log'
function Note($m) { Write-Host ("[{0:HH:mm:ss.fff}] {1}" -f (Get-Date), $m) }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Nt2 {
  [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
  [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
'@
$editor = Get-Process UnrealEditor | Sort-Object StartTime | Select-Object -Last 1
Note "editor pid $($editor.Id); backend listening: $([bool](Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue))"
& "$here\burst.ps1" -OutDir $here -Tag c3-pre -Count 2 -IntervalMs 500
$logStart = (Get-Item $log).Length
Note "suspend for 13 s"
[Nt2]::NtSuspendProcess($editor.Handle) | Out-Null
Start-Sleep -Seconds 13
[Nt2]::NtResumeProcess($editor.Handle) | Out-Null
Note "resumed"
Start-Sleep -Seconds 3
& "$here\burst.ps1" -OutDir $here -Tag c3-post -Count 2 -IntervalMs 400
Start-Sleep -Seconds 9
& "$here\burst.ps1" -OutDir $here -Tag c3-trace -Count 3 -IntervalMs 600
Note "c3 done; log lines:"
$fs = New-Object IO.FileStream($log, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
$fs.Seek($logStart, 'Begin') | Out-Null
$sr = New-Object IO.StreamReader($fs); $txt = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
($txt -split "`r?`n") | Where-Object { $_ -match 'tick liveness|local freeze|lies inside|nothing is listening|Synchronous mode lost|gate' } | ForEach-Object { Write-Host "  $($_.Trim())" }
