# Statement 2, panel side, retake (stage A of the retake: back to offline).
# The first click did not reach the overlay button (no spawn, no pending, no card),
# so this retake clicks twice and verifies the spawn by looking for the
# `launch.ps1` process the panel creates.
$ErrorActionPreference = 'Continue'
$root = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out = 'C:\Temp\accept-start-degrade'
$log = Join-Path $root 'Saved\Logs\accept-degrade-panel.log'
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$launch = Join-Path $root 'Source\TestPlatform\Platform\backend\launch.ps1'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function MarkerCount([string]$pattern) { (Select-String -Path $log -Pattern $pattern -AllMatches | Measure-Object).Count }
function Launchers { Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('pwsh.exe', 'powershell.exe') -and $_.CommandLine -like '*launch.ps1*' -and $_.CommandLine -notlike '*card-retry*' } | ForEach-Object { "pid=$($_.ProcessId) $($_.CommandLine)" } }

# ---- put the panel back offline
$owners = Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique
foreach ($owner in $owners) { Write-Output ((T) + "killing 8765 owner pid=$owner"); Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) {
    $lid = [int]($l -replace '^pid=(\d+).*$', '$1')
    Write-Output ((T) + "killing leftover launcher wrapper $l"); Stop-Process -Id $lid -Force -ErrorAction SilentlyContinue
}
for ($i = 0; $i -lt 20; $i++) { Start-Sleep -Milliseconds 250; if (-not (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue)) { break } }
Write-Output ((T) + 'listeners on 8765 = ' + ((Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | ForEach-Object { $_.OwningProcess }) -join ','))
Start-Sleep -Seconds 5
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-07-offline-again.png') -TitleLike 'CarlaUnreal' | Out-Null

# ---- hold the port so the spawned backend cannot bind
$blocker = Start-Process -FilePath $py -ArgumentList (Join-Path $out 'blocker.py') -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'blocker2.out.log') -RedirectStandardError (Join-Path $out 'blocker2.err.log')
for ($i = 0; $i -lt 40; $i++) { Start-Sleep -Milliseconds 250; if (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue) { break } }
Write-Output ((T) + "blocker pid=$($blocker.Id) listening=" + [bool](Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue))

$startMarkerBefore = MarkerCount 'backend start:'
$launchersBefore = (Launchers).Count
Write-Output ((T) + "log 'backend start:' lines before = $startMarkerBefore ; launch.ps1 processes before = $launchersBefore")

# ---- click 启动后端 twice (client coords of the overlay button)
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X 603 -Y 365
Start-Sleep -Milliseconds 700
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X 603 -Y 365
Write-Output ((T) + 'two clicks sent to client (603,365)')

$spawned = $false
for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 500
    $now = Launchers
    if ($now.Count -gt $launchersBefore) { Write-Output ((T) + 'SPAWN SEEN: ' + ($now -join ' | ')); $spawned = $true; break }
}
if (-not $spawned) { Write-Output ((T) + 'NO SPAWN after the clicks -> the click did not reach the button') }
Start-Sleep -Seconds 2
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-08-pending.png') -TitleLike 'CarlaUnreal' | Out-Null

# ---- wait for the 45 s timeout card
$card = $false
for ($i = 0; $i -lt 140; $i++) {
    Start-Sleep -Seconds 1
    if ((MarkerCount 'no /health answer within') -gt 0) { $card = $true; break }
}
Write-Output ((T) + "timeout-card log line present = $card")
Select-String -Path $log -Pattern 'backend start:' | ForEach-Object { Write-Output ((T) + 'LOG ' + $_.Line) }
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-09-timeout-card.png') -TitleLike 'CarlaUnreal' | Out-Null

# ---- release the port, start a real backend, the card must go away
Stop-Process -Id $blocker.Id -Force -ErrorAction SilentlyContinue
for ($i = 0; $i -lt 20; $i++) { Start-Sleep -Milliseconds 250; if (-not (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue)) { break } }
foreach ($owner in (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)) { Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) { Write-Output ((T) + "leftover launcher before the real backend: $l") }
$backend = Start-Process -FilePath 'pwsh' -ArgumentList @('-NoProfile', '-File', "`"$launch`"", '-Port', '8765') -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'backend-clear2.out.log') -RedirectStandardError (Join-Path $out 'backend-clear2.err.log')
$healthAt = $null
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 500
    try { $r = Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:8765/health'; if ($r.StatusCode -eq 200) { $healthAt = $sw.Elapsed.TotalSeconds; break } } catch {}
}
Write-Output ((T) + "real backend pid=$($backend.Id); /health 200 at $healthAt s")
$cleared = $false
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    if ((MarkerCount 'cleared the failure card') -gt 0) { $cleared = $true; break }
}
Write-Output ((T) + "card-clear log line present = $cleared (+" + [math]::Round($sw.Elapsed.TotalSeconds - $healthAt, 2) + 's after /health)')
Select-String -Path $log -Pattern 'backend start:' | ForEach-Object { Write-Output ((T) + 'LOG ' + $_.Line) }
Start-Sleep -Seconds 2
powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out 'panel-10-cleared.png') -TitleLike 'CarlaUnreal' | Out-Null
$h = try { (Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 'http://127.0.0.1:8765/health').Content } catch { 'ERR' }
Write-Output ((T) + 'health now = ' + $h)
Write-Output 'DONE-RETAKE'
