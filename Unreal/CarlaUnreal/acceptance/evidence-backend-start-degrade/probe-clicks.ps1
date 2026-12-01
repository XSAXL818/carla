# Diagnose whether the offline card's buttons receive real clicks at all.
# Probe 1: a main-panel control that sits UNDER the card area (weather 多云).
# Probe 2: the card's 重试 button (ReloadCatalog).
# Probe 3: the card's 启动后端 button.
$ErrorActionPreference = 'Continue'
$root = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out = 'C:\Temp\accept-start-degrade'
$log = Join-Path $root 'Saved\Logs\accept-degrade-panel.log'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function Launchers { Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('pwsh.exe', 'powershell.exe') -and $_.CommandLine -like '*launch.ps1*' -and $_.CommandLine -notlike '*probe-clicks*' } | ForEach-Object { "pid=$($_.ProcessId)" } }
function Cap([string]$name) { powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out $name) -TitleLike 'CarlaUnreal' | Out-Null }
function Click([int]$x, [int]$y) { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X $x -Y $y }

$owners = Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique
foreach ($owner in $owners) { Write-Output ((T) + "killing 8765 owner pid=$owner"); Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) { $lid = [int]($l -replace '^pid=(\d+).*$', '$1'); Stop-Process -Id $lid -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 7
Cap 'probe-e1-offline.png'

Write-Output ((T) + '--- probe 1: main-panel weather chip 多云 (client 938,252)')
Click 938 252
Start-Sleep -Milliseconds 1500
Cap 'probe-e2-weather.png'

Write-Output ((T) + '--- probe 2: card 重试 (client 667,365)')
Click 667 365
Start-Sleep -Milliseconds 1500
Cap 'probe-e3-retry.png'

Write-Output ((T) + '--- probe 3: card 启动后端 (client 603,365), launchers before = ' + ((Launchers) -join ','))
Click 603 365
Start-Sleep -Milliseconds 1500
Cap 'probe-e4-start.png'
Start-Sleep -Seconds 3
Write-Output ((T) + 'launchers after = ' + ((Launchers) -join ','))
Select-String -Path $log -Pattern 'backend start:|ReloadCatalog|catalog' | ForEach-Object { $_.Line } | Select-Object -Last 6
Write-Output 'DONE-PROBE'
