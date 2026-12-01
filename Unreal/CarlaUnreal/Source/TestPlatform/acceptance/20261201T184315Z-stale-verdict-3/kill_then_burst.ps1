# Kill the backend process tree at t=0, then burst-capture the panel and watch the
# editor log for the panel's own liveness line.
# Usage: powershell -NoProfile -File kill_then_burst.ps1 -BackendPid <pid> -OutDir <dir> -Tag b1 -AbsLog <log> [-Duration 18] [-Port 8765]
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][int]$BackendPid,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [Parameter(Mandatory = $true)][string]$Tag,
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [double]$Duration = 18,
    [int]$Port = 8765
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$csv = Join-Path $OutDir ("{0}-timeline.csv" -f $Tag)
"idx,tStart,tEnd,file" | Set-Content -Path $csv

$logStart = (Get-Item $AbsLog).Length
$sw = [Diagnostics.Stopwatch]::StartNew()
Write-Host ("t=0.000 kill tree of pid {0}  ({1})" -f $BackendPid, (Get-Date -Format 'HH:mm:ss.fff'))
$taskkill = & taskkill /T /F /PID $BackendPid 2>&1
Write-Host ("taskkill: " + ($taskkill -join ' | '))

# when does the OS stop listening on the backend port?
$portFree = -1
while ($sw.Elapsed.TotalSeconds -lt 10) {
    $c = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
    if (-not $c) { $portFree = $sw.Elapsed.TotalSeconds; break }
    Start-Sleep -Milliseconds 20
}
Write-Host ("port {0} free after {1:N2} s" -f $Port, $portFree)

$i = 0
$liveness = -1
while ($sw.Elapsed.TotalSeconds -lt $Duration) {
    $i++
    $t0 = $sw.Elapsed.TotalSeconds
    $file = Join-Path $OutDir ("{0}-{1:D2}-t{2:N2}s.png" -f $Tag, $i, $t0)
    $null = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out $file 2>&1
    $t1 = $sw.Elapsed.TotalSeconds
    ("{0},{1:N3},{2:N3},{3}" -f $i, $t0, $t1, (Split-Path -Leaf $file)) | Add-Content -Path $csv
    Write-Host ("frame {0}  t={1:N2}..{2:N2} s" -f $i, $t0, $t1)

    # did the panel write its liveness line meanwhile?
    if ($liveness -lt 0) {
        $fs = New-Object IO.FileStream($AbsLog, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        $fs.Seek($logStart, 'Begin') | Out-Null
        $sr = New-Object IO.StreamReader($fs)
        $txt = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
        if ($txt -match 'nothing is listening') {
            $liveness = $t1
            Write-Host ("[{0:N2} s] panel logged: backend liveness -> nothing is listening" -f $t1)
        }
    }
}
Write-Host ("SUMMARY portFree={0:N2}s liveness={1:N2}s frames={2}" -f $portFree, $liveness, $i)
