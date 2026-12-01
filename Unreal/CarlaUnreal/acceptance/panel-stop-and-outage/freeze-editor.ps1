# Freeze the editor for a while, with the backend left running, then hand the
# floor back: the panel must call the game-thread gap a local freeze and must not
# report the backend as gone.
#
# Suspending the process is the closest thing to the real failure: the game
# thread is not scheduled, so no poll of any kind can run inside it, while the
# backend keeps answering on its own thread.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [int]$Seconds = 12,
    [string]$ProcessName = 'CarlaUnreal'
)

$ErrorActionPreference = 'Stop'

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

$process = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $process) { throw "no $ProcessName process" }
if (-not $process.ProcessName) { throw "no $ProcessName process" }

$offset = (Get-Item -LiteralPath $AbsLog).Length
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
Write-Host ("suspending {0}#{1} for {2} s" -f $process.ProcessName, $process.Id, $Seconds)
$null = [ProcessFreeze]::NtSuspendProcess($process.Handle)
Start-Sleep -Seconds $Seconds
$null = [ProcessFreeze]::NtResumeProcess($process.Handle)
Write-Host ("resumed at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)

Start-Sleep -Seconds 25
$stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
try {
    $null = $stream.Seek($offset, 'Begin')
    $reader = New-Object System.IO.StreamReader($stream)
    $text = $reader.ReadToEnd()
} finally { $stream.Dispose() }
$text -split "`r?`n" | Where-Object { $_ -match 'LogTestPlatformUI:|LogCarla:|LogTestPlatform:' } |
    Select-Object -Last 20
