# B1: suspend the whole backend process (= connected but silent) while a sync
# session is live, and watch for carla.SyncCueSilenceGrace (default 120 s) to
# abandon the wait so the editor can paint again.
# Usage: powershell -NoProfile -File b1_silence.ps1 -BackendPid 25928 -AbsLog <log>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][int]$BackendPid,
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [int]$WatchSeconds = 160
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class W32Suspend2 {
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
'@
$p = Get-Process -Id $BackendPid -ErrorAction Stop
$offset = (Get-Item -LiteralPath $AbsLog).Length
$sw = [Diagnostics.Stopwatch]::StartNew()
Write-Host ("t=0.000 NtSuspendProcess(backend pid {0}) -> {1}" -f $p.Id, [W32Suspend2]::NtSuspendProcess($p.Handle))

$keys = 'Synchronous mode lost', 'no tick cue', 'SyncCueSilenceGrace', 'tick liveness', 'is gone', 'nothing is listening', 'now paints', 'game thread'
$seen = [ordered]@{}
$shots = [ordered]@{ 'frozen-30s' = 30; 'after-grace+2' = -1; 'after-grace+8' = -1 }
$frozenShot = $false
$graceAt = 0.0
while ($sw.Elapsed.TotalSeconds -lt $WatchSeconds) {
    Start-Sleep -Milliseconds 100
    $fs = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try { $null = $fs.Seek($offset, 'Begin'); $sr = New-Object System.IO.StreamReader($fs); $text = $sr.ReadToEnd(); $offset = $fs.Position } finally { $fs.Dispose() }
    $t = $sw.Elapsed.TotalSeconds
    foreach ($line in ($text -split "`r?`n")) {
        if (-not $line) { continue }
        foreach ($k in $keys) {
            if ($line.Contains($k)) {
                if (-not $seen.Contains($k)) { $seen[$k] = $t }
                Write-Host ("t={0,7:N2}  [{1}] {2}" -f $t, $k, $line.Trim())
            }
        }
    }
    if (-not $frozenShot -and $t -ge $shots['frozen-30s']) {
        $frozenShot = $true
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out (Join-Path $here 'b1-frozen-30s.png') 2>&1 | Out-String | Write-Host
    }
    if ($seen.Contains('Synchronous mode lost')) {
        if ($graceAt -eq 0) { $graceAt = $t }
        if (-not $shots.Contains('grace-shot') -and $t -ge $graceAt + 2) {
            $shots['grace-shot'] = 1
            & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out (Join-Path $here 'b1-after-grace.png') 2>&1 | Out-String | Write-Host
        }
        if ($t -ge $graceAt + 8) { break }
    }
}
Write-Host ''
Write-Host "resuming backend at t={0:N1} s" -f $sw.Elapsed.TotalSeconds
Write-Host ("NtResumeProcess -> {0}" -f [W32Suspend2]::NtResumeProcess($p.Handle))
foreach ($k in $keys) { Write-Host ("{0,-22} {1}" -f $k, $(if ($seen.Contains($k)) { '{0:N2} s' -f $seen[$k] } else { 'not seen' })) }
