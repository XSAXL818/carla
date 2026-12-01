# Hang the backend: keep the process and its TCP connections, stop serving.
#
# This is the case the acceptance report measured as "the panel cannot paint for
# 5 minutes": the backend still has a client connected to CARLA in synchronous
# mode, so the engine's wait for a tick cue has a client -- it just never sends
# one. carla.SyncCueSilenceGrace (120 s) is the criterion that ends it; this
# script measures, from the suspend itself, when the engine gives up and how
# long the panel stays unpaintable.
[CmdletBinding()]
param(
    [string]$Here = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\fix-slow-verdict-20261202',
    [string]$AbsLog = '',
    [int]$Port = 8765,
    [int]$TimeoutSeconds = 220
)
$ErrorActionPreference = 'Stop'
if (-not $AbsLog) { $AbsLog = Join-Path $Here 'editor.log' }
$ui = Join-Path $env:TEMP 'panel-polish\tools\ui.ps1'

if (-not ('ProcessFreeze' -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public class ProcessFreeze
{
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr handle);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr handle);
}
"@
}

$listener = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $listener) { throw "nothing is listening on $Port" }
$proc = Get-Process -Id $listener.OwningProcess
Write-Host ("backend pid {0} ({1}) is the listener on {2}" -f $proc.Id, $proc.ProcessName, $Port)

$established = @(Get-NetTCPConnection -LocalPort 2000 -State Established -ErrorAction SilentlyContinue)
Write-Host ("CARLA port 2000: {0} established connection(s) before the suspend" -f $established.Count)
$settings = try { (Invoke-WebRequest 'http://127.0.0.1:8765/sessions/current' -TimeoutSec 5).Content | ConvertFrom-Json } catch { $null }
if ($settings) { Write-Host ("session {0} state={1} sync_mode={2} tick_hz={3}" -f $settings.id, $settings.state, $settings.sync_mode, $settings.tick_hz) }

$offset = (Get-Item -LiteralPath $AbsLog).Length
$markers = [ordered]@{
    'engine: sync grace warning'  = 'No tick cue for'
    'engine: silence grace fired' = 'carla.SyncCueSilenceGrace'
    'engine: abandoned'           = 'Synchronous mode lost'
}
$seen = @{}
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
$null = [ProcessFreeze]::NtSuspendProcess($proc.Handle)
Write-Host ("backend suspended at t=0.000 s ({0})" -f (Get-Date).ToString('HH:mm:ss.fff'))

$captured = $false
while ($stopwatch.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
    Start-Sleep -Milliseconds 150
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
                    Write-Host ("t={0,7:N2} s  [{1}] {2}" -f $elapsed, $name, $line.Trim())
                }
            }
        }
    }
    if (-not $captured -and $seen.ContainsKey('engine: abandoned')) {
        # The engine is out of the wait; the game thread runs again, so a panel
        # capture should come back instead of blocking on a frozen renderer.
        Start-Sleep -Seconds 2
        $shot = Get-Date
        & powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'hang-01-panel-after-abandon.png') -SettleMs 250 2>&1 | Out-Null
        Write-Host ("panel captured at t={0:N2} s (capture returned {1:N2} s after it started)" -f $stopwatch.Elapsed.TotalSeconds, ((Get-Date) - $shot).TotalSeconds)
        $captured = $true
    }
}
$stopwatch.Stop()
$null = [ProcessFreeze]::NtResumeProcess($proc.Handle)
Write-Host ("backend resumed at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)
Start-Sleep -Seconds 5
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'hang-02-panel-after-resume.png') -SettleMs 250 2>&1 | Out-Null

Write-Host ''
Write-Host '--- summary (seconds after the suspend) ---'
foreach ($name in $markers.Keys) {
    $value = if ($seen.ContainsKey($name)) { '{0:N2} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-28} {1}" -f $name, $value)
}
