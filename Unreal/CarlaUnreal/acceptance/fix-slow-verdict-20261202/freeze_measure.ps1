# Freeze the editor's game thread for 12 s with the backend left healthy.
# The panel must call the gap a local freeze ("tick 中断") and must not claim
# the backend exited or stopped answering: nothing was ever asked of it during
# the gap, because the thread that would ask was suspended.
[CmdletBinding()]
param(
    [string]$Here = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\fix-slow-verdict-20261202',
    [int]$Seconds = 12,
    [string]$ProcessName = 'UnrealEditor'
)
$ErrorActionPreference = 'Stop'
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

$process = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue |
    Where-Object { $_.MainWindowTitle -like '*CarlaUnreal*' } | Select-Object -First 1
if (-not $process) { throw "no $ProcessName process with a CarlaUnreal window" }

& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'freeze-00-before.png') -SettleMs 200 | Out-Null

$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
Write-Host ("suspending {0}#{1} for {2} s" -f $process.ProcessName, $process.Id, $Seconds)
$null = [ProcessFreeze]::NtSuspendProcess($process.Handle)
Start-Sleep -Seconds $Seconds
$null = [ProcessFreeze]::NtResumeProcess($process.Handle)
Write-Host ("resumed at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)

Start-Sleep -Seconds 3
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'freeze-01-after-chips.png') `
    -CropX 660 -CropY 4 -CropW 560 -CropH 46 -SettleMs 250 | Out-Null
Write-Host ("chip captured at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action hover -X 950 -Y 25 -SettleMs 250 | Out-Null
Start-Sleep -Milliseconds 1200
& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here 'freeze-02-tooltip-full.png') -SettleMs 250 | Out-Null
Write-Host ("tooltip captured at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)
