# Kill the test platform backend and measure — from the kill itself — how long
# the panel takes to conclude "the backend process is gone".
#
# The editor is launched with -nologtimes, so the log carries no wall clock. The
# answer is measured here instead: a Stopwatch starts immediately before
# taskkill, and the log file is tailed every 150 ms; each marker line records the
# elapsed seconds at which it appeared. That is kill -> verdict, not
# verdict -> verdict.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [string]$BackendUrl = 'http://127.0.0.1:8765',
    [int]$TimeoutSeconds = 180
)

$ErrorActionPreference = 'Stop'

function Get-BackendPids {
    $pids = @()
    foreach ($connection in (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
        $pids += $connection.OwningProcess
    }
    $pids | Sort-Object -Unique
}

$backendPids = @(Get-BackendPids)
if ($backendPids.Count -eq 0) { throw "nothing is listening on 8765; nothing to kill" }
Write-Host ("backend listeners before kill: " + ($backendPids -join ', '))

# Only what is written from here on matters.
$offset = (Get-Item -LiteralPath $AbsLog).Length
$markers = [ordered]@{
    'carla: no client connected' = 'no client is connected to RPC port'
    'carla: sync mode lost'      = 'Synchronous mode lost'
    'panel: port closed'         = 'backend liveness: nothing is listening'
    'panel: gap verdict'         = 'tick liveness:'
    'panel: gate opened'         = 'backend gate: opened'
    'panel: backend gone text'   = 'backend process is gone'
}

$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
foreach ($pidValue in $backendPids) {
    $null = & taskkill /PID $pidValue /T /F 2>&1
}
Write-Host ("killed at t=0.000 s; watching {0}" -f $AbsLog)

$seen = @{}
$portBackAt = $null
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 150
    $elapsed = $stopwatch.Elapsed.TotalSeconds

    if (-not $portBackAt) {
        $listening = @(Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)
        if ($listening.Count -eq 0 -and -not $seen.ContainsKey('port free')) {
            $seen['port free'] = $elapsed
            Write-Host ("t={0,7:N2} s  port 8765 free" -f $elapsed)
        }
        elseif ($listening.Count -gt 0 -and $seen.ContainsKey('port free')) {
            $portBackAt = $elapsed
            Write-Host ("t={0,7:N2} s  port 8765 listening again (pid {1})" -f $elapsed, $listening[0].OwningProcess)
        }
    }

    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($offset, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $offset = $stream.Position
    } finally {
        $stream.Dispose()
    }
    if (-not $text) { continue }

    foreach ($line in ($text -split "`r?`n")) {
        if ($line -eq '') { continue }
        foreach ($name in $markers.Keys) {
            if (-not $seen.ContainsKey($name) -and $line.Contains($markers[$name])) {
                $seen[$name] = $elapsed
                Write-Host ("t={0,7:N2} s  [{1}] {2}" -f $elapsed, $name, $line.Trim())
            }
        }
    }

    if ($seen.ContainsKey('panel: gate opened')) { break }
}

$stopwatch.Stop()
Write-Host ''
Write-Host '--- summary (seconds after the kill) ---'
foreach ($name in $markers.Keys) {
    $value = if ($seen.ContainsKey($name)) { '{0:N2} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-28} {1}" -f $name, $value)
}
