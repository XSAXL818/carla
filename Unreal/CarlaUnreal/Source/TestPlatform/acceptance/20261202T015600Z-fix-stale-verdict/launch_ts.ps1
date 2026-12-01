<#
  Same launch as the acceptance launcher, but WITHOUT -nologtimes, so every log
  line carries a wall-clock timestamp. That is what lets me line up
  "when the panel learned the port closed" against "when the chip was painted".
#>
param(
    [string]$BackendUrl = 'http://127.0.0.1:8765',
    [string]$AbsLog = 'b2-editor.log'
)
$ErrorActionPreference = 'Stop'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$busy = @(Get-Process UnrealEditor, UnrealEditor-Cmd, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw ("an Unreal process is already running: " + ($busy.ProcessName -join ', ')) }
$AbsLog = [IO.Path]::GetFullPath((Join-Path $PWD $AbsLog))
$cvars = @(
    'sg.ViewDistanceQuality 0', 'sg.ShadowQuality 0', 'sg.PostProcessQuality 0',
    'sg.TextureQuality 0', 'sg.EffectsQuality 0', 'sg.FoliageQuality 0',
    'sg.ShadingQuality 0', 'sg.AntiAliasingQuality 0',
    'r.DynamicGlobalIlluminationMethod 0', 'r.ReflectionMethod 0',
    'r.Shadow.Virtual.Enable 0', 'r.AntiAliasingMethod 0',
    'r.SSR.Quality 0', 'r.AmbientOcclusionLevels 0',
    'r.BloomQuality 0', 'r.MotionBlurQuality 0', 'r.DepthOfFieldQuality 0',
    't.MaxFPS 30', 'r.ScreenPercentage 70'
)
$cvarArg = $cvars -join ','
$argList = @(
    $project, '-game', '-windowed', '-ResX=1600', '-ResY=900', '-nosound',
    "-TestPlatformBackend=$BackendUrl",
    "-ABSLOG=$AbsLog",
    ("-ExecCmds=" + $cvarArg)
)
if (Test-Path $AbsLog) { Remove-Item $AbsLog -Force }
$editor = Start-Process -FilePath $engine -ArgumentList $argList -PassThru
Write-Host ("editor pid {0}; log {1} (timestamps ON)" -f $editor.Id, $AbsLog)
$sw = [Diagnostics.Stopwatch]::StartNew()
$deadline = (Get-Date).AddMinutes(7)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 1
    if (Test-Path $AbsLog) {
        if (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue) { break }
    }
    if ($editor.HasExited) { throw "the editor exited with code $($editor.ExitCode)" }
}
if (-not (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue)) { throw 'the panel never appeared' }
Write-Host ("panel is up (editor pid {0}) after {1:N1} s" -f $editor.Id, $sw.Elapsed.TotalSeconds)
