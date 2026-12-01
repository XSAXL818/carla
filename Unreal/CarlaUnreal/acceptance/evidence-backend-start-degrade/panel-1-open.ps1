# Step 1 of the panel run: backend + editor (-game) with the test platform panel,
# leave both running for the following steps.
$ErrorActionPreference = 'Continue'
$eng  = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$upj  = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$ue   = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal'
$out  = 'C:\Temp\accept-start-degrade'
$log  = Join-Path $ue 'Saved\Logs\accept-degrade-panel.log'
$launch = Join-Path $ue 'Source\TestPlatform\Platform\backend\launch.ps1'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }

Write-Output ((T) + 'pre-check procs=' + ((Get-Process UnrealEditor,CarlaUnreal -ErrorAction SilentlyContinue | ForEach-Object { $_.Id }) -join ','))
Write-Output ((T) + 'pre-check listeners=' + ((Get-NetTCPConnection -State Listen -LocalPort 2000,2001,2002,8765 -ErrorAction SilentlyContinue | ForEach-Object { "$($_.LocalPort):$($_.OwningProcess)" }) -join ','))

# --- backend first, so the panel has a prior /health answer (the button only
#     paints after one) -----------------------------------------------------
$bp = Start-Process -FilePath 'pwsh' -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',$launch,'-Port','8765') `
    -WorkingDirectory $out -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $out 'panel-backend.out.log') -RedirectStandardError (Join-Path $out 'panel-backend.err.log')
Write-Output ((T) + "backend launcher pid=$($bp.Id)")
$ok = $false
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    try { $r = Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:8765/health'; if ($r.StatusCode -eq 200) { $ok = $true; break } } catch { }
}
Write-Output ((T) + "backend /health 200 = $ok")

$cvars = 'sg.ViewDistanceQuality 0,sg.ShadowQuality 0,sg.PostProcessQuality 0,sg.TextureQuality 0,sg.EffectsQuality 0,sg.FoliageQuality 0,sg.ShadingQuality 0,sg.AntiAliasingQuality 0,r.DynamicGlobalIlluminationMethod 0,r.ReflectionMethod 0,r.Shadow.Virtual.Enable 0,r.AntiAliasingMethod 0,r.SSR.Quality 0,r.AmbientOcclusionLevels 0,r.BloomQuality 0,r.MotionBlurQuality 0,r.DepthOfFieldQuality 0,r.ScreenPercentage 70'
$args = @($upj,'-game','-windowed','-ResX=1280','-ResY=720','-nosound','-nologtimes',
          '-TestPlatformBackend=http://127.0.0.1:8765','-TestPlatformForceUI',
          "-ABSLOG=$log", "-ExecCmds=$cvars")
if (Test-Path $log) { Remove-Item $log -Force }
$ep = Start-Process -FilePath $eng -ArgumentList $args -WindowStyle Normal -PassThru
Write-Output ((T) + "editor pid=$($ep.Id) log=$log")

$saw = $false
for ($i = 0; $i -lt 300; $i++) {
    Start-Sleep -Seconds 1
    if (Test-Path $log) {
        $c = Get-Content $log -Raw -ErrorAction SilentlyContinue
        if ($c -match 'test platform UI added') { $saw = $true; break }
        if ($c -match 'LogExit|Fatal error') { Write-Output ((T) + 'editor died during boot'); break }
    }
    if ($ep.HasExited) { Write-Output ((T) + 'editor exited early'); break }
}
Write-Output ((T) + "panel added = $saw")
for ($i = 0; $i -lt 90; $i++) {
    Start-Sleep -Seconds 1
    $c = Get-Content $log -Raw -ErrorAction SilentlyContinue
    if ($c -match 'backend adopted') { Write-Output ((T) + 'backend adopted'); break }
}
Start-Sleep -Seconds 3
$logLines = Select-String -Path $log -Pattern 'TestPlatform|panel gate|backend' | ForEach-Object { $_.Line } | Select-Object -Last 25
Write-Output '---- last relevant log lines ----'
$logLines
& 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Saved\verify-fps\cap-window.ps1' -Out (Join-Path $out 'panel-01-connected.png') -TitleLike 'CarlaUnreal'
Write-Output ((T) + 'captured panel-01-connected.png')
Write-Output 'DONE-STEP1'
