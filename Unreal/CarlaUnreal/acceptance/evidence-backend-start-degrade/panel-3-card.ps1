# Statement 2, panel side, stages B-D.
#   B: hold 8765 with a socket that accepts-and-closes, so a spawned run.py cannot
#      bind and /health never answers -> the 45 s timeout card must appear.
#   C: click the overlay's 「启动后端」 (the real RequestBackendStart path).
#   D: release the port, bring a real backend up, and prove the panel CLEARS the
#      card on the first /health answer instead of leaving it stuck.
$ErrorActionPreference = 'Continue'
$root = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out = 'C:\Temp\accept-start-degrade'
$log = Join-Path $root 'Saved\Logs\accept-degrade-panel.log'
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$launch = Join-Path $root 'Source\TestPlatform\Platform\backend\launch.ps1'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function LogLines { (Get-Content $log -ErrorAction SilentlyContinue) }
$before = (LogLines).Count
Write-Output ((T) + "editor still running = " + [bool](Get-Process -Id 17940 -ErrorAction SilentlyContinue))

# ---- stage B: block the port
$blocker = Start-Process -FilePath $py -ArgumentList 'C:\Temp\accept-start-degrade\blocker.py' -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'blocker.out.log') -RedirectStandardError (Join-Path $out 'blocker.err.log')
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 250
    if (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue) { break }
}
Write-Output ((T) + "blocker pid=$($blocker.Id) listening=" + [bool](Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue))
try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 'http://127.0.0.1:8765/health' | Out-Null; Write-Output ((T) + 'UNEXPECTED: /health answered with the blocker up') }
catch { Write-Output ((T) + "health probe with blocker up -> " + $_.Exception.Message.Split([Environment]::NewLine)[0]) }

# ---- stage C: click 启动后端
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X 603 -Y 365
Write-Output ((T) + 'clicked 启动后端 (client 603,365)')

$card = $null
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Seconds 1
    $new = (LogLines) | Select-Object -Skip $before
    $hit = $new | Where-Object { $_ -match 'backend start:' } | Select-Object -First 4
    if ($hit) { $hit | ForEach-Object { Write-Output ((T) + 'LOG ' + $_) } }
    $card = $new | Where-Object { $_ -match 'no /health answer within' }
    if ($card) { Write-Output ((T) + 'CARD RAISED: ' + $card); break }
}
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-05-timeout-card.png') -TitleLike 'CarlaUnreal'
Write-Output ((T) + 'listeners on 8765 with card up = ' + ((Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | ForEach-Object { $_.OwningProcess }) -join ','))

# ---- stage D: real backend, card must clear
Stop-Process -Id $blocker.Id -Force -ErrorAction SilentlyContinue
for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 250
    if (-not (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue)) { break }
}
foreach ($owner in (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)) {
    Write-Output ((T) + "still holding 8765: pid=$owner -> killing"); Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Seconds 1
$beforeClear = (LogLines).Count
$backend = Start-Process -FilePath 'pwsh' -ArgumentList @('-NoProfile', '-File', "`"$launch`"", '-Port', '8765') -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'backend-clear.out.log') -RedirectStandardError (Join-Path $out 'backend-clear.err.log')
$t0 = $sw.Elapsed.TotalSeconds
$healthAt = $null
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 500
    try { $r = Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:8765/health'; if ($r.StatusCode -eq 200) { $healthAt = $sw.Elapsed.TotalSeconds; break } } catch {}
}
Write-Output ((T) + "real backend pid=$($backend.Id) /health 200 at +" + [math]::Round($healthAt - $t0, 2) + 's after launch, total ' + [math]::Round($healthAt, 2) + 's')
$cleared = $null
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    $new = (LogLines) | Select-Object -Skip $beforeClear
    $hit = $new | Where-Object { $_ -match 'backend start:|backend adopted|backend health answered' } | Select-Object -First 4
    if ($hit) { $hit | ForEach-Object { Write-Output ((T) + "LOG (+" + [math]::Round($sw.Elapsed.TotalSeconds - $healthAt, 2) + 's after /health) ' + $_) } }
    $cleared = $new | Where-Object { $_ -match 'cleared the failure card' }
    if ($cleared) { Write-Output ((T) + "CARD CLEARED at +" + [math]::Round($sw.Elapsed.TotalSeconds - $healthAt, 2) + 's after /health became 200: ' + $cleared); break }
}
Start-Sleep -Seconds 2
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-06-card-cleared.png') -TitleLike 'CarlaUnreal'
Write-Output ((T) + 'backend health after clear = ' + (try { (Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 'http://127.0.0.1:8765/health').StatusCode } catch { 'ERR' }))
Write-Output 'DONE-STAGE-BCD'
