# Kill the backend process tree and sample the panel as fast as PrintWindow allows,
# so the chip flip can be bounded in wall-clock seconds rather than in frames.
# Usage: powershell -NoProfile -File kill_burst.ps1 -AbsLog <log> -BackendPid <pid> -Tag a2
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [Parameter(Mandatory = $true)][int]$BackendPid,
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$Port = 8765,
    [int]$Shots = 14
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$len0 = (Get-Item $AbsLog).Length

Write-Host ("t=0.000 taskkill /T /F /PID {0}" -f $BackendPid)
$out = & taskkill /T /F /PID $BackendPid 2>&1
Write-Host ($out -join ' | ')
$sw = [Diagnostics.Stopwatch]::StartNew()

$hit = -1.0
while ($sw.Elapsed.TotalSeconds -lt 20) {
    $fs = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try { $null = $fs.Seek($len0, 'Begin'); $sr = New-Object System.IO.StreamReader($fs); $txt = $sr.ReadToEnd() } finally { $fs.Dispose() }
    if ($txt -match 'nothing is listening') { $hit = $sw.Elapsed.TotalSeconds; break }
    Start-Sleep -Milliseconds 40
}
Write-Host ("panel logged the liveness change at t={0:N2} s  (port {1} still listening: {2})" -f $hit, $Port, [bool](Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue))

for ($i = 1; $i -le $Shots; $i++) {
    $t = $sw.Elapsed.TotalSeconds
    $f = Join-Path $here ("{0}-burst-{1}-t{2:N2}s.png" -f $Tag, $i, $t)
    $null = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out $f
    Write-Host ("shot {0} requested at t={1:N2} s -> {2}" -f $i, $t, (Split-Path -Leaf $f))
    Start-Sleep -Milliseconds 0
}
Write-Host '--- panel log lines after the change ---'
$fs = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
try { $null = $fs.Seek($len0, 'Begin'); $sr = New-Object System.IO.StreamReader($fs); $txt = $sr.ReadToEnd() } finally { $fs.Dispose() }
($txt -split "`r?`n") | Where-Object { $_ -match 'liveness|is gone|Synchronous mode lost|tick liveness|backend gate|session poll' } | ForEach-Object { Write-Host $_.Trim() }

