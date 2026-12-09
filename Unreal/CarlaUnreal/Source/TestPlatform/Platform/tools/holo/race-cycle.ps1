param([int]$Attempts = 1, [switch]$SkipClick)
$ErrorActionPreference = "Stop"
# The project root is derived from this script's own location (holo/ -> tools/
# -> Platform/ -> TestPlatform/ -> Source/ -> CarlaUnreal/) instead of being
# written as a machine-literal path, so the script survives a move to another
# drive. The trailing separator is kept because the calls below join onto it.
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\..')).Path + '\'
$log = Join-Path $root "Saved\holo\holo_run.log"
$python = "C:\SoftWare\MiniConda\envs\chat_carla\python.exe"

for ($i = 1; $i -le $Attempts; $i++) {
    Write-Host "===== attempt $i ====="
    Get-Process UnrealEditor -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 4
    if (Test-Path $log) { Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue }
    Get-Process python -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "*chat_carla*" } | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 3
    $env:CARLA_PORT = "2020"
    Start-Process -FilePath $python -ArgumentList "run.py" -WorkingDirectory (Join-Path $root "Source\TestPlatform\Platform\backend") -RedirectStandardOutput (Join-Path $root "Saved\holo\backend_run.log") -RedirectStandardError (Join-Path $root "Saved\holo\backend_err.log") -WindowStyle Hidden
    Start-Sleep -Seconds 10
    try {
        $null = Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:8765/sessions/preview_map" -Method POST -ContentType "application/json" -Body '{"map":"Town01"}' -TimeoutSec 60
    } catch { Write-Host ("post err: " + $_.Exception.Message) }
    Start-Sleep -Seconds 8
    $s = (Invoke-WebRequest -UseBasicParsing -Uri "http://127.0.0.1:8765/sessions/current" -TimeoutSec 25).Content | ConvertFrom-Json
    Write-Host ("leftover session: id=" + $s.id + " state=" + $s.state + " map=" + $s.map)

    $cockpitScript = Join-Path $root "Source\TestPlatform\Platform\tools\run-holo-cockpit.ps1"
    Start-Process -FilePath "pwsh" -ArgumentList @("-NoProfile","-File",$cockpitScript,"-Backend","http://127.0.0.1:8766") -NoNewWindow
    $pid_cockpit = 0
    $deadline = (Get-Date).AddSeconds(180)
    while ((Get-Date) -lt $deadline) {
        $p = Get-CimInstance Win32_Process | Where-Object { $_.Name -eq "UnrealEditor.exe" -and $_.CommandLine -like "*L_HoloConfigUi*" } | Select-Object -First 1
        if ($p) { $pid_cockpit = $p.ProcessId; break }
        Start-Sleep -Milliseconds 500
    }
    Write-Host "cockpit pid $pid_cockpit"
    if (-not $SkipClick) {
        $deadline = (Get-Date).AddSeconds(180)
        while ((Get-Date) -lt $deadline) {
            if (Test-Path $log) {
                $hit = Select-String -Path $log -Pattern "backend gate: released" -Quiet -ErrorAction SilentlyContinue
                if ($hit) {
                    Write-Host "clicking the Town10HD card"
                    & pwsh -NoProfile -File (Join-Path $root "Saved\holo\holo-click.ps1") -TargetPid $pid_cockpit -Actions "click:80,288" | Out-Null
                    break
                }
            }
            Start-Sleep -Milliseconds 150
        }
    }
    Start-Sleep -Seconds 80
    Write-Host "--- gate lines ---"
    Select-String -Path $log -Pattern "panel gate:|load ack|load done|left the entry flow|UI removed|window size lock" | ForEach-Object { ($_.Line -replace "\[[0-9.]{8}\]:\[[ 0-9]*\]", "") }
    $race = Select-String -Path $log -Pattern "keeping the expected preview" -Quiet -ErrorAction SilentlyContinue
    if ($race) { Write-Host "RACE_OBSERVED attempt $i" } else { Write-Host "no race on attempt $i" }
}