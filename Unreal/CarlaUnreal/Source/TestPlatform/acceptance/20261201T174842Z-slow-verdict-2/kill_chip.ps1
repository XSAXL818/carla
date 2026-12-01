# Kill the backend process tree, then measure when the panel notices.
# Signal A (machine): the "backend liveness: nothing is listening" line in -ABSLOG,
#   written by TickRefresh the moment the OS socket table loses the port.
# Signal B (user-visible): a PrintWindow screenshot of the chip.
# Usage: powershell -NoProfile -File kill_chip.ps1 -AbsLog <log> -BackendPid <pid> -Tag s2 [-Port 8765]
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [Parameter(Mandatory = $true)][int]$BackendPid,
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$Port = 8765
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

$len0 = (Get-Item $AbsLog).Length
Write-Host ("kill " + (Get-Date -Format 'HH:mm:ss.fff'))
$taskkill = & taskkill /T /F /PID $BackendPid 2>&1
Write-Host ($taskkill -join ' | ')
$sw = [Diagnostics.Stopwatch]::StartNew()

# 1. how long until the port really stops listening
$portFree = -1
while ($sw.Elapsed.TotalSeconds -lt 10) {
    $c = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
    if (-not $c) { $portFree = $sw.Elapsed.TotalSeconds; break }
    Start-Sleep -Milliseconds 20
}
Write-Host ("port {0} free after {1:N2} s" -f $Port, $portFree)

# 2. how long until the panel writes the liveness line (0.5 s poll, so <= ~0.6 s more)
$hit = -1
while ($sw.Elapsed.TotalSeconds -lt 20) {
    Start-Sleep -Milliseconds 40
    $fs = New-Object IO.FileStream($AbsLog, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    $fs.Seek($len0, 'Begin') | Out-Null
    $sr = New-Object IO.StreamReader($fs)
    $txt = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
    if ($txt -match 'nothing is listening') { $hit = $sw.Elapsed.TotalSeconds; break }
}
Write-Host ("panel logged the liveness change after {0:N2} s" -f $hit)

# 3. user-visible: the first screenshot taken after that
$e = $sw.Elapsed.TotalSeconds
$f = Join-Path $here ("{0}-chip-{1:N2}s.png" -f $Tag, $e)
$r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out $f
Write-Host ("[{0:N2}s] {1}" -f $e, $r)

# 4. a few more over the next seconds (the gate relaunches, the chip may flip again)
foreach ($wait in 1, 2, 3, 5) {
    Start-Sleep -Seconds $wait
    $e = $sw.Elapsed.TotalSeconds
    $f = Join-Path $here ("{0}-chip-{1:N2}s.png" -f $Tag, $e)
    $null = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out $f
    Write-Host ("[{0:N2}s] captured {1}" -f $e, (Split-Path -Leaf $f))
}
