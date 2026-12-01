# Start the backend and the editor for the stop/outage/degrade acceptance run.
# Mirrors Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1 but adds an
# independent -ABSLOG so the log under test cannot be confused with any other run.
[CmdletBinding()]
param(
    [string]$AbsLog = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\editor.log',
    [string]$Tag = 's1'
)
$ErrorActionPreference = 'Stop'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$backendDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend'
$python = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

$busy = @(Get-Process UnrealEditor, UnrealEditor-Cmd, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw ("a UE process is already running: " + (($busy | ForEach-Object { "$($_.ProcessName)#$($_.Id)" }) -join ', ')) }
foreach ($p in 2000, 2001, 2002, 8765) {
    $c = Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue
    if ($c) { throw "port $p is already listening (pid $($c.OwningProcess -join ','))" }
}

$healthy = $false
try { $null = Invoke-WebRequest 'http://127.0.0.1:8765/health' -TimeoutSec 2; $healthy = $true } catch { }
if (-not $healthy) {
    $env:TESTPLATFORM_HOST = '127.0.0.1'
    $env:TESTPLATFORM_PORT = '8765'
    Start-Process -FilePath $python -ArgumentList 'run.py' -WorkingDirectory $backendDir -WindowStyle Hidden `
        -RedirectStandardOutput "$here\$Tag-backend.out.log" -RedirectStandardError "$here\$Tag-backend.err.log"
    Remove-Item Env:TESTPLATFORM_HOST, Env:TESTPLATFORM_PORT
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 500
        try { $null = Invoke-WebRequest 'http://127.0.0.1:8765/health' -TimeoutSec 2; $healthy = $true; break } catch { }
    }
}
if (-not $healthy) { throw 'the backend never answered /health' }
Write-Host ("backend healthy; listeners: " + ((Get-NetTCPConnection -LocalPort 8765 -State Listen | Select-Object -ExpandProperty OwningProcess | Sort-Object -Unique) -join ','))

# a session left in error from an earlier run greets the panel with a dead card
try {
    $cur = (Invoke-WebRequest 'http://127.0.0.1:8765/sessions/current' -TimeoutSec 5).Content | ConvertFrom-Json
    if ($cur.state -eq 'error') { $null = Invoke-WebRequest "http://127.0.0.1:8765/sessions/$($cur.id)/destroy" -Method Post -TimeoutSec 20 -SkipHttpErrorCheck }
} catch { }

$cvars = @(
    'sg.ViewDistanceQuality 0', 'sg.ShadowQuality 0', 'sg.PostProcessQuality 0',
    'sg.TextureQuality 0', 'sg.EffectsQuality 0', 'sg.FoliageQuality 0',
    'sg.ShadingQuality 0', 'sg.AntiAliasingQuality 0',
    'r.DynamicGlobalIlluminationMethod 0', 'r.ReflectionMethod 0',
    'r.Shadow.Virtual.Enable 0', 'r.AntiAliasingMethod 0',
    'r.SSR.Quality 0', 'r.AmbientOcclusionLevels 0',
    'r.BloomQuality 0', 'r.MotionBlurQuality 0', 'r.DepthOfFieldQuality 0',
    't.MaxFPS 30', 'r.ScreenPercentage 70'
) -join ','

$args = @(
    $project, '-game', '-windowed', '-ResX=1600', '-ResY=900', '-nosound', '-nologtimes',
    '-TestPlatformBackend=http://127.0.0.1:8765',
    "-ABSLOG=$AbsLog",
    ("-ExecCmds=" + $cvars)
)
if (Test-Path $AbsLog) { Remove-Item $AbsLog -Force }
$editor = Start-Process -FilePath $engine -ArgumentList $args -PassThru
Write-Host "editor pid $($editor.Id); waiting for 'test platform UI added' in $AbsLog"
$deadline = (Get-Date).AddMinutes(6)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 3
    if (Test-Path $AbsLog) {
        if (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue) { break }
    }
    if ($editor.HasExited) { throw "the editor exited with code $($editor.ExitCode)" }
}
if (-not (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue)) { throw 'the panel never appeared' }
Write-Host "panel is up (editor pid $($editor.Id))"
$cur = (Invoke-WebRequest 'http://127.0.0.1:8765/sessions/current' -TimeoutSec 10).Content | ConvertFrom-Json
Write-Host ("session state: {0} map: {1}" -f $cur.state, $cur.map)
