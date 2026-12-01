# Kill the slow backend's whole tree and photograph the chip frame by frame.
#
# The point is twofold: the conclusion must still be 「已退出」 within a few
# seconds (no regression from the kill path), and the chip must change on the
# frame the OS socket table reports the closed port -- not 5 s later when the
# next /health poll happens to finish.
[CmdletBinding()]
param(
    [string]$Here = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\fix-slow-verdict-20261202',
    [string]$AbsLog = '',
    [int]$Port = 8765,
    [int]$Seconds = 10
)
$ErrorActionPreference = 'Stop'
if (-not $AbsLog) { $AbsLog = Join-Path $Here 'editor.log' }
$ui = Join-Path $env:TEMP 'panel-polish\tools\ui.ps1'
$frames = Join-Path $Here 'frames'
New-Item -ItemType Directory -Force -Path $frames | Out-Null

# A tooltip for the "there but silent" chip, before the state changes under it.
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action hover -X 950 -Y 25 -SettleMs 250 | Out-Null
Start-Sleep -Milliseconds 1200
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'slow-20-chip-tooltip-full.png') -SettleMs 250 | Out-Null
Write-Host 'captured the chip tooltip of the listening-silent state'

$pids = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue |
    Select-Object -ExpandProperty OwningProcess | Sort-Object -Unique)
if ($pids.Count -eq 0) { throw "nothing is listening on $Port" }
Write-Host ("listeners before kill: " + ($pids -join ', '))

$offset = (Get-Item -LiteralPath $AbsLog).Length
$markers = [ordered]@{
    'panel: port closed'      = 'backend liveness: nothing is listening'
    'panel: port back'        = 'backend liveness: something is listening'
    'panel: gate opened'      = 'backend gate: opened'
}
$seen = @{}
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
foreach ($pidValue in $pids) { $null = & taskkill /PID $pidValue /T /F 2>&1 }
Write-Host 'killed at t=0.000 s'

$index = 0
$nextFrameAt = 0.0
while ($stopwatch.Elapsed.TotalSeconds -lt $Seconds) {
    $elapsed = $stopwatch.Elapsed.TotalSeconds

    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($offset, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $offset = $stream.Position
    } finally { $stream.Dispose() }
    if ($text) {
        foreach ($line in ($text -split "`r?`n")) {
            if ($line -eq '') { continue }
            foreach ($name in $markers.Keys) {
                if (-not $seen.ContainsKey($name) -and $line.Contains($markers[$name])) {
                    $seen[$name] = $elapsed
                    Write-Host ("t={0,6:N3} s  [{1}] {2}" -f $elapsed, $name, $line.Trim())
                }
            }
        }
    }

    if ($elapsed -ge $nextFrameAt) {
        $index++
        $name = Join-Path $frames ("kill-{0:D3}-{1:D4}ms.png" -f $index, [int]($elapsed * 1000))
        & powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out $name `
            -CropX 660 -CropY 4 -CropW 560 -CropH 46 -SettleMs 0 | Out-Null
        Write-Host ("t={0,6:N3} s  frame {1}" -f $elapsed, (Split-Path -Leaf $name))
        $nextFrameAt = $stopwatch.Elapsed.TotalSeconds + 0.20
    }
    Start-Sleep -Milliseconds 40
}
$stopwatch.Stop()
Write-Host ''
Write-Host '--- summary (seconds after the kill) ---'
foreach ($name in $markers.Keys) {
    $value = if ($seen.ContainsKey($name)) { '{0:N3} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-24} {1}" -f $name, $value)
}
Write-Host ("frames captured: {0}" -f $index)
