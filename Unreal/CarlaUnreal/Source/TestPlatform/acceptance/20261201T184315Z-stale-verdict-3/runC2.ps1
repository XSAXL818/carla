# C2: a backend that is LISTENING but never answers /health.
# The chip must stay 「在，未应答」 and the gate verdict must be the listening/timeout
# wording -- never 「已退出」.
param(
    [Parameter(Mandatory = $true)][string]$Dir,
    [int]$HealthWaitSeconds = 55,
    [int]$BurstCount = 8,
    [int]$BurstIntervalMs = 1500
)

$ErrorActionPreference = "Continue"
$py = "C:\SoftWare\MiniConda\envs\chat_carla\python.exe"
$log = Join-Path $Dir "c-editor.log"

Get-Process UnrealEditor, CarlaUnreal -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 6
if (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue) {
    Get-NetTCPConnection -LocalPort 8765 -State Listen | ForEach-Object { Stop-Process -Id $_.OwningProcess -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 3
}

# silent backend: accepts the TCP connection and never writes a byte
$fb = Start-Process -FilePath $py -ArgumentList @("-u", "`"$Dir\fake_backend.py`"", "silent") `
    -RedirectStandardOutput (Join-Path $Dir "c-fake-silent.log") `
    -RedirectStandardError (Join-Path $Dir "c-fake-silent.err.log") -PassThru -WindowStyle Hidden
Write-Host "silent fake backend pid $($fb.Id)"
Start-Sleep -Seconds 3
Write-Host "8765 listening: $([bool](Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue))"
$t0 = Get-Date -Format "HH:mm:ss.fff"
Write-Host "editor launch at $t0"
& (Join-Path $Dir "launch_editor.ps1") -AbsLog $log -AllowBackendPort
Write-Host "editor up at $(Get-Date -Format 'HH:mm:ss.fff'); waiting $HealthWaitSeconds s for the /health timeouts to accumulate"
Start-Sleep -Seconds $HealthWaitSeconds

$burst = Join-Path $Dir "c2-burst.ps1"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Dir "burst.ps1") -OutDir $Dir -Tag "c2-silent" -Count $BurstCount -IntervalMs $BurstIntervalMs -Duration 4
Write-Host "burst done at $(Get-Date -Format 'HH:mm:ss.fff')"

Get-Content $log | Select-String -Pattern "backend gate|health|adopt|listening" | Select-Object -Last 10 |
    ForEach-Object { $_.Line.Substring(0, [Math]::Min(200, $_.Line.Length)) }
