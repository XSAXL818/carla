# Run A1/A2: a gate that is already red on a slow backend, then the backend is
# killed (A1), then a half-working backend (health 200, /maps 500) takes the port
# (A2 reverse).
# Usage: powershell -NoProfile -File runA.ps1
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$log = Join-Path $here 'a-editor.log'
$fakeLog = Join-Path $here 'a-fake-slow.log'

function Note($m) { Write-Host ("[{0:HH:mm:ss.fff}] {1}" -f (Get-Date), $m) }

# ---- preconditions ----
$busy = @(Get-Process UnrealEditor, UnrealEditor-Cmd, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw "UE process already running: $($busy.Id -join ',')" }
foreach ($p in 2000, 2001, 2002, 8765) {
    if (Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue) { throw "port $p busy" }
}

# ---- slow fake backend (20 s per request) ----
Note "starting fake slow backend (20 s/request) on 8765"
$fake = Start-Process -FilePath $py -ArgumentList @((Join-Path $here 'fake_backend.py'), 'slow', '20', '8765') `
    -RedirectStandardOutput $fakeLog -RedirectStandardError (Join-Path $here 'a-fake-slow.err.log') -PassThru -WindowStyle Hidden
Note "fake backend pid $($fake.Id)"
$sw = [Diagnostics.Stopwatch]::StartNew()
while (-not (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
    if ($sw.Elapsed.TotalSeconds -gt 15) { throw 'fake backend never listened' }
    Start-Sleep -Milliseconds 100
}
Note "8765 listening"
Set-Content -Path (Join-Path $here 'a-fake.pid') -Value $fake.Id

# ---- editor ----
Note "launching editor (-game, auto-start OFF) against the slow backend"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'launch_editor.ps1') `
    -AbsLog $log -AllowBackendPort -ExtraCvars 'TestPlatform.BackendAutoStart 0'
Note "editor up"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'burst.ps1') -OutDir $here -Tag a1-pre -Count 1 | Out-Null
Note "frame a1-pre (early: chip should be 检测中/在未应答)"

# chip/gate while waiting
Start-Sleep -Seconds 12
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'burst.ps1') -OutDir $here -Tag a1-wait -Count 1 | Out-Null
Note "frame a1-wait"

# let the 45 s deadline pass, then sample the red gate
Start-Sleep -Seconds 45
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'burst.ps1') -OutDir $here -Tag a1-red -Count 2 -IntervalMs 400 | Out-Null
Note "frames a1-red (gate should be red, verdict 后端在，但…端口仍在监听)"
Select-String -Path $log -Pattern 'backend gate' | ForEach-Object { $_.Line } | ForEach-Object { Write-Host "  $_" }

# ---- A1: kill the tree ----
Note "A1: taskkill /T /F the fake backend"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'kill_then_burst.ps1') `
    -BackendPid $fake.Id -OutDir $here -Tag a1-kill -AbsLog $log -Duration 20
Note "A1 burst done"
Select-String -Path $log -Pattern 'backend liveness|backend gate' | ForEach-Object { $_.Line } | ForEach-Object { Write-Host "  $_" }

# ---- A2: a listening backend whose /health answers but whose catalog does not ----
Note "A2: starting half backend (/health 200, everything else 500)"
$half = Start-Process -FilePath $py -ArgumentList @((Join-Path $here 'fake_backend.py'), 'half', '0', '8765') `
    -RedirectStandardOutput (Join-Path $here 'a-fake-half.log') -RedirectStandardError (Join-Path $here 'a-fake-half.err.log') -PassThru -WindowStyle Hidden
Set-Content -Path (Join-Path $here 'a-half.pid') -Value $half.Id
$sw.Restart()
while (-not (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue)) {
    if ($sw.Elapsed.TotalSeconds -gt 15) { throw 'half backend never listened' }
    Start-Sleep -Milliseconds 100
}
Note "8765 listening again (half backend pid $($half.Id))"
Start-Sleep -Seconds 6
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'burst.ps1') -OutDir $here -Tag a2-half -Count 2 -IntervalMs 400 | Out-Null
Note "frames a2-half (verdict should say 已启动但没拉到清单, never 已退出)"
Select-String -Path $log -Pattern 'backend gate|liveness' | ForEach-Object { $_.Line } | ForEach-Object { Write-Host "  $_" }

Note "RUN A COMPLETE -- editor still up, half backend on 8765"
