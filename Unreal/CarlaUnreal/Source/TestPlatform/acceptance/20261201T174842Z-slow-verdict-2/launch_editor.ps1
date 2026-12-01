# Launch only the editor (-game) against whatever backend is already running.
# Independent from run-editor-lowquality.ps1 so the log under test is ours.
# Usage: powershell -NoProfile -File launch_editor.ps1 -AbsLog <path> [-BackendUrl http://127.0.0.1:8765] [-ExtraCvars "a 1,b 2"]
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [string]$BackendUrl = 'http://127.0.0.1:8765',
    [string]$ExtraCvars = '',
    # a fake/slow backend is supposed to be up already; only CARLA's own ports must be free
    [switch]$AllowBackendPort
)
$ErrorActionPreference = 'Stop'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'

$busy = @(Get-Process UnrealEditor, UnrealEditor-Cmd, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw ("a UE process is already running: " + (($busy | ForEach-Object { "$($_.ProcessName)#$($_.Id)" }) -join ', ')) }
$ports = @(2000, 2001, 2002)
if (-not $AllowBackendPort) { $ports += 8765 }
foreach ($p in $ports) {
    $c = Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue
    if ($c) { throw "port $p is already listening (pid $($c.OwningProcess -join ','))" }
}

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
if ($ExtraCvars) { $cvars = $cvars + $ExtraCvars }
$cvarArg = $cvars -join ','

$args = @(
    $project, '-game', '-windowed', '-ResX=1600', '-ResY=900', '-nosound', '-nologtimes',
    "-TestPlatformBackend=$BackendUrl",
    "-ABSLOG=$AbsLog",
    ("-ExecCmds=" + $cvarArg)
)
if (Test-Path $AbsLog) { Remove-Item $AbsLog -Force }
$editor = Start-Process -FilePath $engine -ArgumentList $args -PassThru
Write-Host "editor pid $($editor.Id); waiting for 'test platform UI added' in $AbsLog"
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
