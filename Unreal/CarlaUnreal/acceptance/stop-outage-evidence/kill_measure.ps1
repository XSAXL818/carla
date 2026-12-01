# Kill the backend process tree and measure, from the kill itself, how long the
# panel takes to conclude "the backend process is gone".
#
# Two independent signals are recorded:
#   * the editor's own log lines, tailed every 100 ms (kill -> verdict);
#   * screenshots of the panel's client area (PrintWindow flag 3), one every
#     ~0.4 s, so the phase TEXT on screen is evidence and not an inference.
# Times are all relative to the instant before taskkill.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [Parameter(Mandatory = $true)][string]$ShotDir,
    [int]$Port = 8765,
    [int]$WatchSeconds = 30,
    [int]$StopAfterGateSeconds = 5
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $ShotDir | Out-Null

$capture = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'capture_panel.ps1'

$listeners = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue |
    Select-Object -ExpandProperty OwningProcess | Sort-Object -Unique)
if ($listeners.Count -eq 0) { throw "nothing is listening on $Port" }
Write-Host ("listeners on ${Port}: " + ($listeners -join ', '))
foreach ($procId in $listeners) {
    $p = Get-CimInstance Win32_Process -Filter "ProcessId=$procId"
    Write-Host ("  pid {0} {1} parent={2} cmd={3}" -f $p.ProcessId, $p.Name, $p.ParentProcessId, $p.CommandLine)
}

$offset = (Get-Item -LiteralPath $AbsLog).Length
$markers = [ordered]@{
    'carla: sync cue absent'  = 'no client is connected to RPC port'
    'carla: sync mode lost'   = 'Synchronous mode lost'
    'panel: port closed'      = 'backend liveness: nothing is listening'
    'panel: gap verdict'      = 'tick liveness:'
    'panel: gate opened'      = 'backend gate: opened'
}
$seen = [ordered]@{}

$sw = [System.Diagnostics.Stopwatch]::StartNew()
foreach ($procId in $listeners) { $null = & taskkill /PID $procId /T /F 2>&1 }
Write-Host ("killed at t=0.000 s ({0} listener pid(s)); tailing {1}" -f $listeners.Count, $AbsLog)

$shotIndex = 0
$gateAt = $null
$deadline = (Get-Date).AddSeconds($WatchSeconds)
while ((Get-Date) -lt $deadline) {
    $elapsed = $sw.Elapsed.TotalSeconds
    if ($gateAt -ne $null -and ($elapsed - $gateAt) -gt $StopAfterGateSeconds) { break }

    # screenshots: the phase text has to be photographed, not inferred
    if ($elapsed -lt 12 -or ($gateAt -ne $null -and ($elapsed - $gateAt) -lt 2)) {
        $shotIndex++
        $shot = Join-Path $ShotDir ('{0:d3}-t{1:0.00}s.png' -f $shotIndex, $elapsed)
        try {
            $null = & powershell -NoProfile -ExecutionPolicy Bypass -File $capture -Out $shot 2>&1
            Write-Host ("t={0,6:N2} s  shot {1}" -f $elapsed, (Split-Path -Leaf $shot))
        } catch {
            Write-Host ("t={0,6:N2} s  shot failed: {1}" -f $elapsed, $_.Exception.Message)
        }
    }

    # log tail (100 ms granularity between screenshots)
    for ($i = 0; $i -lt 6; $i++) {
        Start-Sleep -Milliseconds 100
        $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
        try {
            $null = $stream.Seek($offset, 'Begin')
            $reader = New-Object System.IO.StreamReader($stream)
            $text = $reader.ReadToEnd()
            $offset = $stream.Position
        } finally { $stream.Dispose() }
        if (-not $text) { continue }
        $t = $sw.Elapsed.TotalSeconds
        foreach ($line in ($text -split "`r?`n")) {
            if ($line -eq '') { continue }
            foreach ($name in @($markers.Keys)) {
                if (-not $seen.Contains($name) -and $line.Contains($markers[$name])) {
                    $seen[$name] = $t
                    if ($name -eq 'panel: gate opened') { $gateAt = $t }
                    Write-Host ("t={0,6:N2} s  [{1}] {2}" -f $t, $name, $line.Trim())
                }
            }
        }
    }
}
$sw.Stop()
Write-Host ''
Write-Host '--- summary (seconds after the kill) ---'
foreach ($name in @($markers.Keys)) {
    $value = if ($seen.Contains($name)) { '{0:N2} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-24} {1}" -f $name, $value)
}
