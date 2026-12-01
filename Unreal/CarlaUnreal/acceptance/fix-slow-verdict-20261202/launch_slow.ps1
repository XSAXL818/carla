# Start a deliberately slow backend (20 s per request) and the -game editor
# against it. The slow backend exists so the panel can be asked the one question
# this run is about: with the process alive and the port listening, does the
# panel still claim the process is gone?
[CmdletBinding()]
param(
    [int]$Delay = 20,
    [int]$Port = 8765,
    [string]$AbsLog = '',
    [string]$SlowLog = ''
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $AbsLog) { $AbsLog = Join-Path $here 'editor.log' }
if (-not $SlowLog) { $SlowLog = Join-Path $here 'slow-backend.log' }
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$python = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'

$busy = @(Get-Process UnrealEditor, UnrealEditor-Cmd, CarlaUnreal, LiveCodingConsole -ErrorAction SilentlyContinue)
if ($busy.Count -gt 0) { throw ("a UE process is already running: " + (($busy | ForEach-Object { "$($_.ProcessName)#$($_.Id)" }) -join ', ')) }
foreach ($p in 2000, 2001, 2002, 8765) {
    $c = Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue
    if ($c) { throw "port $p is already listening (pid $($c.OwningProcess -join ','))" }
}

$slow = Start-Process -FilePath $python -ArgumentList @('slow_backend.py', "$Delay", "$Port") -WorkingDirectory $here `
    -WindowStyle Hidden -RedirectStandardOutput $SlowLog -RedirectStandardError "$here\slow-backend.err.log" -PassThru
$slow.Id | Set-Content (Join-Path $here 'slow-backend.pid')
Write-Host "slow backend pid $($slow.Id) (delay ${Delay}s)"
$deadline = (Get-Date).AddSeconds(20)
while (-not (Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)) {
    if ((Get-Date) -gt $deadline) { throw "the slow backend never bound port $Port" }
    Start-Sleep -Milliseconds 250
}
Write-Host ("slow backend listening on {0} (pid {1})" -f $Port, ((Get-NetTCPConnection -LocalPort $Port -State Listen | Select-Object -First 1).OwningProcess))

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

$editorArgs = @(
    $project, '-game', '-windowed', '-ResX=1600', '-ResY=900', '-nosound',
    (('-TestPlatformBackend=http://127.0.0.1:{0}' -f $Port)),
    "-ABSLOG=$AbsLog",
    ("-ExecCmds=" + $cvars)
)
if (Test-Path $AbsLog) { Remove-Item $AbsLog -Force }
$editor = Start-Process -FilePath $engine -ArgumentList $editorArgs -PassThru
$editor.Id | Set-Content (Join-Path $here 'editor.pid')
Write-Host "editor pid $($editor.Id); waiting for 'test platform UI added' in $AbsLog"
$deadline = (Get-Date).AddMinutes(6)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 2
    if (Test-Path $AbsLog) {
        if (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue) { break }
    }
    if ($editor.HasExited) { throw "the editor exited with code $($editor.ExitCode)" }
}
if (-not (Select-String -Path $AbsLog -Pattern 'test platform UI added' -Quiet -ErrorAction SilentlyContinue)) { throw 'the panel never appeared' }
Write-Host ("panel is up at {0} (editor pid {1})" -f (Get-Date).ToString('HH:mm:ss.fff'), $editor.Id)
