# Statement 2, panel side, final take. The capture bitmap is the window rect with
# the client area drawn at (0,0) (right 16 px / bottom 39 px are black), so image
# pixels ARE client pixels -- the accent button's centre measured at image
# (614,403) is client (614,403). The earlier clicks at y=365 were 38 px above it.
$ErrorActionPreference = 'Continue'
$root = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out = 'C:\Temp\accept-start-degrade'
$log = Join-Path $root 'Saved\Logs\accept-degrade-panel.log'
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$launch = Join-Path $root 'Source\TestPlatform\Platform\backend\launch.ps1'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function Launchers { Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('pwsh.exe', 'powershell.exe') -and $_.CommandLine -like '*launch.ps1*' -and $_.CommandLine -notlike '*card-final*' } | ForEach-Object { "pid=$($_.ProcessId)" } }
function Cap([string]$name) { powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Saved\verify-fps\cap-window.ps1') -Out (Join-Path $out $name) -TitleLike 'CarlaUnreal' | Out-Null }
function Click([int]$x, [int]$y) { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $out 'click.ps1') -X $x -Y $y }
function Count([string]$pattern) { (Select-String -Path $log -Pattern $pattern -AllMatches | Measure-Object).Count }

# ---- offline
foreach ($owner in (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)) { Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) { Stop-Process -Id ([int]($l -replace '^pid=(\d+).*$', '$1')) -Force -ErrorAction SilentlyContinue }
Start-Sleep -Seconds 7
Cap 'final-1-offline.png'
Write-Output ((T) + 'offline captured; launchers = ' + ((Launchers) -join ','))

# ---- hold the port so a spawned backend cannot bind
$blocker = Start-Process -FilePath $py -ArgumentList (Join-Path $out 'blocker.py') -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'blocker3.out.log') -RedirectStandardError (Join-Path $out 'blocker3.err.log')
for ($i = 0; $i -lt 40; $i++) { Start-Sleep -Milliseconds 250; if (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue) { break } }
Write-Output ((T) + "blocker pid=$($blocker.Id) listening=" + [bool](Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue))

# ---- click 启动后端 (measured centre)
$pendingBefore = Count 'backend start:'
Click 614 403
$spawned = $false
for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 500
    $now = Launchers
    if ($now.Count -gt 0) { Write-Output ((T) + 'PANEL SPAWNED BACKEND: ' + ($now -join ',')); $spawned = $true; break }
}
if (-not $spawned) { Write-Output ((T) + 'no launcher spawned after the click') }
Start-Sleep -Seconds 2
Cap 'final-2-pending.png'

# ---- the 45 s window must produce the card
$cardAt = $null
for ($i = 0; $i -lt 140; $i++) {
    Start-Sleep -Seconds 1
    if ((Count 'no /health answer within') -gt 0) { $cardAt = $sw.Elapsed.TotalSeconds; break }
}
Write-Output ((T) + "CARD RAISED = $([bool]$cardAt)")
Select-String -Path $log -Pattern 'backend start:' | ForEach-Object { Write-Output ((T) + 'LOG ' + $_.Line) }
Cap 'final-3-timeout-card.png'
Write-Output ((T) + 'listeners on 8765 while the card is up = ' + ((Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | ForEach-Object { $_.OwningProcess }) -join ','))

# ---- release the port, start a real backend: the card must clear on the first answer
Stop-Process -Id $blocker.Id -Force -ErrorAction SilentlyContinue
for ($i = 0; $i -lt 20; $i++) { Start-Sleep -Milliseconds 250; if (-not (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue)) { break } }
foreach ($owner in (Get-NetTCPConnection -State Listen -LocalPort 8765 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)) { Stop-Process -Id $owner -Force -ErrorAction SilentlyContinue }
foreach ($l in (Launchers)) { Write-Output ((T) + "leftover panel-spawned launcher $l (its python exited, the port stays free)"); Stop-Process -Id ([int]($l -replace '^pid=(\d+).*$', '$1')) -Force -ErrorAction SilentlyContinue }
$backend = Start-Process -FilePath 'pwsh' -ArgumentList @('-NoProfile', '-File', "`"$launch`"", '-Port', '8765') -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $out 'backend-final.out.log') -RedirectStandardError (Join-Path $out 'backend-final.err.log')
$healthAt = $null
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 500
    try { if ((Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:8765/health').StatusCode -eq 200) { $healthAt = $sw.Elapsed.TotalSeconds; break } } catch {}
}
Write-Output ((T) + "real backend pid=$($backend.Id); /health 200 at $healthAt s")
$clearedAt = $null
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    if ((Count 'cleared the failure card') -gt 0) { $clearedAt = $sw.Elapsed.TotalSeconds; break }
}
Write-Output ((T) + "CARD CLEARED = $([bool]$clearedAt) (+" + [math]::Round($clearedAt - $healthAt, 2) + 's after /health answered)')
Select-String -Path $log -Pattern 'backend start:' | ForEach-Object { Write-Output ((T) + 'LOG ' + $_.Line) }
Start-Sleep -Seconds 2
Cap 'final-4-cleared.png'
Write-Output 'DONE-FINAL'
