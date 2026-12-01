# Launch the CARLA test platform in the editor "-game" path with an isolated
# log file, so a run's evidence cannot be mixed up with another run's.
#
# Mirrors Source/TestPlatform/Platform/tools/run-editor-lowquality.ps1 (same
# cvars, same window size) but takes the log path from the caller and does not
# start or stop anything else: the backend is expected to be up already.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [int]$ResX = 1280,
    [int]$ResY = 720,
    [int]$Screen = 70,
    [string]$Backend = 'http://127.0.0.1:8765',
    [string]$Map = ''
)

$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'

if (-not (Test-Path -LiteralPath $engine)) { throw "missing $engine" }
if (-not (Test-Path -LiteralPath $project)) { throw "missing $project" }

$running = @(Get-Process UnrealEditor, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($running.Count -gt 0) {
    throw ("a UE process is already running: " + (($running | ForEach-Object { "$($_.ProcessName)#$($_.Id)" }) -join ', '))
}

$cvars = @(
    'sg.ViewDistanceQuality 0', 'sg.ShadowQuality 0', 'sg.PostProcessQuality 0',
    'sg.TextureQuality 0', 'sg.EffectsQuality 0', 'sg.FoliageQuality 0',
    'sg.ShadingQuality 0', 'sg.AntiAliasingQuality 0',
    'r.DynamicGlobalIlluminationMethod 0',
    'r.ReflectionMethod 0',
    'r.Shadow.Virtual.Enable 0',
    'r.AntiAliasingMethod 0',
    'r.SSR.Quality 0', 'r.AmbientOcclusionLevels 0',
    'r.BloomQuality 0', 'r.MotionBlurQuality 0', 'r.DepthOfFieldQuality 0',
    't.MaxFPS 30',
    "r.ScreenPercentage $Screen"
)

$argString = '"{0}" -game -windowed -ResX={1} -ResY={2} -nosound -nologtimes ' +
    '"-TestPlatformBackend={3}" "-ABSLOG={4}" "-ExecCmds={5}"'
$argString = $argString -f $project, $ResX, $ResY, $Backend, $AbsLog, ($cvars -join ',')
if ($Map -ne '') { $argString += " `"$Map`"" }

if (Test-Path -LiteralPath $AbsLog) { Remove-Item -LiteralPath $AbsLog -Force }

Write-Host "launching: $engine $argString"
$process = Start-Process -FilePath $engine -ArgumentList $argString -PassThru
Write-Host "editor pid=$($process.Id) abslog=$AbsLog"

$deadline = (Get-Date).AddMinutes(8)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 3
    if (Test-Path -LiteralPath $AbsLog) {
        if (Select-String -LiteralPath $AbsLog -Pattern 'test platform UI added' -Quiet) {
            Write-Host "UI is up (pid $($process.Id))"
            exit 0
        }
    }
    if ($process.HasExited) {
        Write-Host "editor exited with code $($process.ExitCode)"
        exit 1
    }
}
Write-Host "the UI marker never appeared; see $AbsLog"
exit 1
