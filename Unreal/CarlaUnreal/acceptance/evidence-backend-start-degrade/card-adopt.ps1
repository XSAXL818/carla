# Statement 2, closing observation: a real click on 启动后端 with the port free must
# bring the backend up and the panel must adopt it (no card, no retry needed).
$ErrorActionPreference = 'Continue'
$root = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out = 'C:\Temp\accept-start-degrade'
$log = Join-Path $root 'Saved\Logs\accept-degrade-panel.log'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function Launchers { Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('pwsh.exe', 'powershell.exe') -and $_.CommandLine -like '*launch.ps1*' } | ForEach-Object { "pid=$($_.ProcessId)" } }
function Cap([string]$name) { powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out $name) -TitleLike 'CarlaUnreal' | Out-Null }
function Count([string]$pattern) { (Select-String -Path $log -Pattern $pattern -AllMatches | Measure-Object).Count }

foreach ($owner in (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)) { Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) { Stop-Process -Id ([int]($l -replace '^pid=(\d+).*$', '$1')) -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 8
Cap 'final-5-offline.png'
Write-Output ((T) + "offline; launchers = '" + ((Launchers) -join ',') + "'")

$clearBefore = Count 'cleared the failure card'
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X 614 -Y 403
$spawnAt = $null
for ($i = 0; $i -lt 30; $i++) { Start-Sleep -Milliseconds 500; if ((Launchers).Count -gt 0) { $spawnAt = $sw.Elapsed.TotalSeconds; Write-Output ((T) + 'panel spawned ' + ((Launchers) -join ',')); break } }
$healthAt = $null
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 250
    try { if ((Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:8765/health').StatusCode -eq 200) { $healthAt = $sw.Elapsed.TotalSeconds; break } } catch {}
}
Write-Output ((T) + "/health 200 at $healthAt s")
$adopt = $null
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 500
    if ((Count 'backend adopted|backend health answered: reachable') -gt 0) { $adopt = $sw.Elapsed.TotalSeconds; break }
}
Write-Output ((T) + "panel adoption log line at $adopt s")
Select-String -Path $log -Pattern 'backend adopted|backend health answered: reachable|backend start:' | ForEach-Object { Write-Output ((T) + 'LOG ' + $_.Line) } | Select-Object -Last 4
Start-Sleep -Seconds 2
Cap 'final-6-adopted.png'
Write-Output ((T) + ('health: ' + (Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 'http://127.0.0.1:8765/health').Content.Substring(0, 120)))
Write-Output 'DONE-ADOPT'
