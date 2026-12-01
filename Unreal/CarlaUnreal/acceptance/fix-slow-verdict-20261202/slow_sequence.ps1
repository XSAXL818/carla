# Timed captures of the slow-backend run, from the moment the panel appears.
# The slow backend answers every request only after 20 s, so nothing it reports
# is an outage: the chip and the gate have to keep saying "the backend is there,
# it just has not answered" -- never that the process is gone.
[CmdletBinding()]
param(
    [string]$Here = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\fix-slow-verdict-20261202',
    [string]$AbsLog = '',
    [int]$TimeoutSeconds = 900
)
$ErrorActionPreference = 'Stop'
if (-not $AbsLog) { $AbsLog = Join-Path $Here 'editor.log' }
$ui = Join-Path $env:TEMP 'panel-polish\tools\ui.ps1'

# Wait for the panel, then start the clock.
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
while ((Get-Date) -lt $deadline) {
    if (Test-Path $AbsLog) {
        if (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue) { break }
    }
    Start-Sleep -Milliseconds 500
}
if (-not (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue)) { throw 'the panel never appeared' }
$t0 = Get-Date
Write-Host ("panel-up marker seen at {0}; capturing on a schedule" -f $t0.ToString('HH:mm:ss.fff'))

function Shot([string]$name, [switch]$Full) {
    $elapsed = ((Get-Date) - $t0).TotalSeconds
    if ($Full) {
        & powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here "$name.png") -SettleMs 300 | Out-Null
    } else {
        & powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out (Join-Path $Here "$name.png") `
            -CropX 660 -CropY 4 -CropW 560 -CropH 46 -SettleMs 150 | Out-Null
    }
    Write-Host ("t={0,6:N2} s  {1}.png" -f $elapsed, $name)
}

$plan = @(
    @{ at = 4.0;  name = 'slow-10-t04s-chips' },
    @{ at = 13.0; name = 'slow-11-t13s-chips' },
    @{ at = 16.0; name = 'slow-12-t16s-full'; full = $true },
    @{ at = 30.0; name = 'slow-13-t30s-chips' },
    @{ at = 48.0; name = 'slow-14-t48s-full'; full = $true },
    @{ at = 52.0; name = 'slow-15-t52s-gate-full'; full = $true },
    @{ at = 60.0; name = 'slow-16-t60s-chips' }
)
foreach ($step in $plan) {
    $target = $t0.AddSeconds($step.at)
    while ((Get-Date) -lt $target) { Start-Sleep -Milliseconds 80 }
    Shot $step.name -Full:([bool]$step.full)
}

Write-Host ''
Write-Host '--- panel log markers ---'
Select-String -Path $AbsLog -Pattern 'test platform UI added|backend gate:|backend liveness|tick liveness|health' |
    Select-Object -Last 20 | ForEach-Object { $_.Line.Trim() }
