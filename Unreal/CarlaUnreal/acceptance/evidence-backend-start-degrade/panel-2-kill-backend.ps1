# Statement 2, panel side, stage A: remove the backend and show the panel's
# 「启动后端」 button (it only paints after a /health answer has been seen once).
$ErrorActionPreference = 'Continue'
$base = 'http://127.0.0.1:8765'
$out = 'C:\Temp\accept-start-degrade'
$log = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\Logs\accept-degrade-panel.log'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }

try { $cur = (Invoke-WebRequest -UseBasicParsing -TimeoutSec 5 "$base/sessions/current").Content | ConvertFrom-Json } catch { $cur = $null }
if ($cur.id) {
    try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 20 -Method Post -Uri "$base/sessions/$($cur.id)/stop" -Body '{}' -ContentType 'application/json' | Out-Null; Write-Output ((T) + "stopped session $($cur.id)") } catch {}
    try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 20 -Method Post -Uri "$base/sessions/$($cur.id)/destroy" -Body '{}' -ContentType 'application/json' | Out-Null; Write-Output ((T) + "destroyed session $($cur.id)") } catch {}
}

$owners = Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique
foreach ($pid8765 in $owners) {
    $p = Get-Process -Id $pid8765 -ErrorAction SilentlyContinue
    Write-Output ((T) + "killing 8765 owner pid=$pid8765 name=$($p.ProcessName)")
    Stop-Process -Id $pid8765 -Force -ErrorAction SilentlyContinue
}
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 500
    if (-not (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue)) { break }
}
Write-Output ((T) + 'listeners on 8765 after kill = ' + ((Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | ForEach-Object { $_.OwningProcess }) -join ','))

# the panel polls /health every 2 s while unreachable; give it time to notice
Start-Sleep -Seconds 8
powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\verify-fps\cap-window.ps1' -Out (Join-Path $out 'panel-04-backend-down.png') -TitleLike 'CarlaUnreal'
Select-String -Path $log -Pattern 'LogTestPlatformUI' | ForEach-Object { $_.Line } | Select-Object -Last 8
Write-Output 'DONE-STAGE-A'
