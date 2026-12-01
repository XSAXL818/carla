# Run B: on a *healthy* backend (config page, no slow gate), kill the process
# tree and measure how fast the health chip flips (blocking issue 2).  Then the
# two reverse cases: a port that is listening but never answers (/health
# timeout) and a local freeze of the game thread.
# Usage: powershell -NoProfile -File runB.ps1
[CmdletBinding()]
param()
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$log = Join-Path $here 'a-editor.log'
$launch = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1'
$cfg = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\TestPlatform\backend.json'
function Note($m) { Write-Host ("[{0:HH:mm:ss.fff}] {1}" -f (Get-Date), $m) }
function WaitLog([string]$pattern, [int]$logStart, [int]$timeoutSec) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $timeoutSec) {
        $fs = New-Object IO.FileStream($log, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        $fs.Seek($logStart, 'Begin') | Out-Null
        $sr = New-Object IO.StreamReader($fs); $txt = $sr.ReadToEnd(); $sr.Close(); $fs.Close()
        $hit = [regex]::Match($txt, $pattern)
        if ($hit.Success) { return $hit.Value }
        Start-Sleep -Milliseconds 250
    }
    return $null
}

# ---- 0. drop the half-working fake backend (A2) ----
$halfPid = [int](Get-Content (Join-Path $here 'a-half.pid'))
Note "killing half backend $halfPid"
taskkill /T /F /PID $halfPid | Out-Null
Start-Sleep -Seconds 2

# ---- 1. the real backend, so the gate can go green ----
Note "starting the real backend (launch.ps1)"
$blog = Join-Path $here 'b-backend.log'
$be = Start-Process pwsh -ArgumentList @('-NoProfile', '-File', $launch, '-Config', $cfg) `
    -RedirectStandardOutput $blog -RedirectStandardError (Join-Path $here 'b-backend.err.log') -PassThru -WindowStyle Hidden
Set-Content -Path (Join-Path $here 'b-backend.pid') -Value $be.Id
$sw = [Diagnostics.Stopwatch]::StartNew()
while (-not (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
    if ($sw.Elapsed.TotalSeconds -gt 60) { throw 'real backend never listened' }
    Start-Sleep -Milliseconds 200
}
Note "8765 listening (launcher pid $($be.Id)); waiting for the gate to release"
$rel = WaitLog 'backend gate: released[^\r\n]*' 0 150
Note "gate log: $rel"
Start-Sleep -Seconds 4
& "$here\burst.ps1" -OutDir $here -Tag b-baseline -Count 2 -IntervalMs 500

# ---- 2. B: kill the healthy backend, measure the chip ----
$backendProc = Get-Process -Id (Get-NetTCPConnection -LocalPort 8765 -State Listen).OwningProcess
Note "listening process is pid $($backendProc.Id) ($($backendProc.ProcessName))"
& "$here\kill_then_burst.ps1" -BackendPid $backendProc.Id -OutDir $here -Tag b-kill -AbsLog $log -Duration 22
Note "B burst done"
taskkill /T /F /PID $be.Id 2>&1 | Out-Null

# ---- 3. C2: a port that is listening but never answers ----
Note "starting silent backend (accepts, never answers) on 8765"
$sil = Start-Process -FilePath $py -ArgumentList @((Join-Path $here 'fake_backend.py'), 'silent', '0', '8765') `
    -RedirectStandardOutput (Join-Path $here 'c2-silent.log') -RedirectStandardError (Join-Path $here 'c2-silent.err.log') -PassThru -WindowStyle Hidden
Set-Content -Path (Join-Path $here 'c2-silent.pid') -Value $sil.Id
$sw.Restart()
while (-not (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
    if ($sw.Elapsed.TotalSeconds -gt 15) { throw 'silent backend never listened' }
    Start-Sleep -Milliseconds 100
}
Note "8765 listening but silent; waiting 16 s for the /health requests to time out"
Start-Sleep -Seconds 16
& "$here\burst.ps1" -OutDir $here -Tag c2-silent -Count 2 -IntervalMs 500
Note "C2 frames done (chip should read 后端在，未应答)"
taskkill /T /F /PID $sil.Id 2>&1 | Out-Null

# ---- 4. C3: local freeze with a healthy backend ----
Note "restarting the real backend for the freeze test"
$be2 = Start-Process pwsh -ArgumentList @('-NoProfile', '-File', $launch, '-Config', $cfg) `
    -RedirectStandardOutput (Join-Path $here 'c-backend.log') -RedirectStandardError (Join-Path $here 'c-backend.err.log') -PassThru -WindowStyle Hidden
$sw.Restart()
while (-not (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
    if ($sw.Elapsed.TotalSeconds -gt 60) { throw 'real backend never listened (2)' }
    Start-Sleep -Milliseconds 200
}
Set-Content -Path (Join-Path $here 'c-backend.pid') -Value $be2.Id
$startLen = 0
$rel2 = WaitLog 'backend gate: released[^\r\n]*|backend liveness: something is listening[^\r\n]*' $startLen 120
Note "gate/liveness: $rel2"
Start-Sleep -Seconds 6
& "$here\burst.ps1" -OutDir $here -Tag c3-pre -Count 2 -IntervalMs 500

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Nt {
  [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
  [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
}
'@
$editor = Get-Process -Id ([int](Get-Content (Join-Path $here 'a-editor.pid'))) -ErrorAction SilentlyContinue
if (-not $editor) { $editor = Get-Process UnrealEditor | Sort-Object StartTime | Select-Object -Last 1 }
$logStart = (Get-Item $log).Length
Note "freezing pid $($editor.Id) for 12 s"
[Nt]::NtSuspendProcess($editor.Handle) | Out-Null
Start-Sleep -Seconds 12
[Nt]::NtResumeProcess($editor.Handle) | Out-Null
Note "resumed"
Start-Sleep -Seconds 3
& "$here\burst.ps1" -OutDir $here -Tag c3-post -Count 4 -IntervalMs 600
Note "C3 frames done (chip should keep 健康 and show tick 中断, never 已退出)"
$tail = WaitLog 'tick (resumed|liveness)[^\r\n]*' $logStart 20
Note "log: $tail"
Select-String -Path $log -Pattern 'tick|freeze|中断|liveness|gate' | Select-Object -Last 25 | ForEach-Object { Write-Host "  $($_.Line)" }
Note "RUN B COMPLETE"
