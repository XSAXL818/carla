<#
  Local-freeze regression, with the capture taken WHILE the top-bar trace is up.
  Suspend the editor's whole process for N seconds (what a hung game thread looks
  like from outside), resume, then grab the top bar a few times in the first
  seconds -- the panel can only paint after the resume, and the trace it keeps is
  what these shots are looking for.
#>
[CmdletBinding()]
param(
    [int]$Seconds = 12,
    [string]$ProcessName = 'UnrealEditor',
    [string]$AbsLog = 'b2-editor.log',
    [string]$OutDir = 'b3b-freeze'
)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class W32Freeze2 {
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
'@
$log = [IO.Path]::GetFullPath((Join-Path $PWD $AbsLog))
$dir = [IO.Path]::GetFullPath((Join-Path $PWD $OutDir))
if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
$p = Get-Process -Name $ProcessName -ErrorAction Stop | Select-Object -First 1
$offset = (Get-Item -LiteralPath $log).Length
$sw = [Diagnostics.Stopwatch]::StartNew()
$rc = [W32Freeze2]::NtSuspendProcess($p.Handle)
Write-Host ("t=0.000 s NtSuspendProcess(pid {0}) -> {1}" -f $p.Id, $rc)
Start-Sleep -Seconds $Seconds
$tResume = $sw.Elapsed.TotalSeconds
Write-Host ("t={0:N3} s NtResumeProcess -> {1} (frozen {2:N1} s)" -f $tResume, [W32Freeze2]::NtResumeProcess($p.Handle), $tResume)

$captures = 4
for ($i = 1; $i -le $captures; $i++) {
    Start-Sleep -Milliseconds 1200
    $stamp = $sw.Elapsed.TotalSeconds
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PWD 'snap_burst.ps1') -Tag ("b3b-post{0:d2}" -f $i) -Shots 1 -Port 8765 -AbsLog $AbsLog 2>&1 |
        Select-String '^shot ' | ForEach-Object { "t={0:N2} (after resume {1:N2} s) {2}" -f $stamp, ($stamp - $tResume), $_.Line }
}
Start-Sleep -Seconds 3
$fs = [System.IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
try { $null = $fs.Seek($offset, 'Begin'); $sr = New-Object System.IO.StreamReader($fs); $text = $sr.ReadToEnd() } finally { $fs.Dispose() }
Write-Host '--- log lines since the suspend (tick liveness / freeze / gone) ---'
$text -split "`r?`n" | Where-Object { $_ -match 'tick liveness|local freeze|lies inside|nothing is listening|Synchronous mode lost' } | ForEach-Object { $_.Trim() }
