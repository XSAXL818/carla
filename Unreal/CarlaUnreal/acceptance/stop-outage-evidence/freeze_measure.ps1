# Freeze the editor's game thread for N seconds while the backend stays alive.
# This is the "local freeze" case: the panel must call it a tick 中断, never a
# backend outage. Suspending the process suspends every thread, which is what a
# hung game thread looks like from the outside (and the panel cannot paint while
# it happens, which is why the verdict is a retained trace afterwards).
[CmdletBinding()]
param(
    [int]$Seconds = 12,
    [string]$ProcessName = 'CarlaUnreal',
    [string]$AbsLog = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\editor.log',
    [string]$ShotDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\b2r1-freeze'
)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Win32Suspend {
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
'@
$p = Get-Process -Name $ProcessName -ErrorAction Stop | Select-Object -First 1
$offset = (Get-Item -LiteralPath $AbsLog).Length
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$rc = [Win32Suspend]::NtSuspendProcess($p.Handle)
Write-Host ("t=0.000 s NtSuspendProcess(pid {0}) -> {1}" -f $p.Id, $rc)
Start-Sleep -Seconds $Seconds
$tResume = $sw.Elapsed.TotalSeconds
$rc2 = [Win32Suspend]::NtResumeProcess($p.Handle)
Write-Host ("t={0:N3} s NtResumeProcess -> {1} (frozen {2:N1} s)" -f $tResume, $rc2, $tResume)

# watch the log for the panel's verdict
$markers = [ordered]@{
    'panel: freeze trace'  = 'this was a local freeze'
    'panel: gap inside'    = 'lies inside'
    'panel: tick liveness' = 'tick liveness:'
    'panel: backend gone'  = 'nothing is listening'
    'carla: sync lost'     = 'Synchronous mode lost'
    'carla: waiting live'  = 'but a client is still connected'
}
$seen = [ordered]@{}
$deadline = (Get-Date).AddSeconds(40)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 100
    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($offset, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $offset = $stream.Position
    } finally { $stream.Dispose() }
    if ($text) {
        $t = $sw.Elapsed.TotalSeconds
        foreach ($line in ($text -split "`r?`n")) {
            if ($line -eq '') { continue }
            foreach ($name in @($markers.Keys)) {
                if (-not $seen.Contains($name) -and $line.Contains($markers[$name])) {
                    $seen[$name] = $t
                    Write-Host ("t={0,7:N2} s  [{1}] {2}" -f $t, $name, $line.Trim())
                }
            }
        }
    }
    if ($seen.Contains('panel: freeze trace') -and $sw.Elapsed.TotalSeconds -gt ($tResume + 8)) { break }
}
Write-Host ''
Write-Host '--- summary (seconds from the suspend) ---'
foreach ($name in @($markers.Keys)) {
    $value = if ($seen.Contains($name)) { '{0:N2} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-22} {1}" -f $name, $value)
}
New-Item -ItemType Directory -Force $ShotDir | Out-Null
$capture = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) 'capture_panel.ps1'
& powershell -NoProfile -ExecutionPolicy Bypass -File $capture -Out (Join-Path $ShotDir 'after-resume.png') 2>&1 | Out-String | Write-Host
