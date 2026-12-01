# Launch the CARLA editor (-game) on the entry map with a low-quality profile and
# a dedicated -ABSLOG, WITHOUT run-editor-lowquality.ps1's "start the backend if
# /health is down" step: the point is to observe the panel's own start gate while
# nothing is listening on the backend port.
#
# NOTE the -ArgumentList string: Start-Process does NOT quote array elements that
# contain spaces, so "-ExecCmds=a 0,b 1" would be split into extra argv entries and
# the cvar would silently never be set. Everything is passed as one quoted line.
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [string]$BackendUrl = 'http://127.0.0.1:8765',
    # Empty string -> leave TestPlatform.BackendAutoStart at its default (1).
    [string]$ExtraCvars = 'TestPlatform.BackendAutoStart 0',
    [int]$ResX = 1280,
    [int]$ResY = 720
)

$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'

$cvars = @(
    'sg.ViewDistanceQuality 0', 'r.DynamicGlobalIlluminationMethod 0',
    'r.ReflectionMethod 0', 'r.Shadow.Virtual.Enable 0', 'r.AntiAliasingMethod 0',
    'r.ScreenPercentage 70', 't.MaxFPS 30', 'stat fps', 'stat unit'
)
if ($ExtraCvars -ne '') { $cvars = @($ExtraCvars) + $cvars }

$argLine = (@(
        "`"$project`"", '-game', '-windowed', "-ResX=$ResX", "-ResY=$ResY", '-nosound',
        "`"-TestPlatformBackend=$BackendUrl`"",
        "`"-ExecCmds=$($cvars -join ',')`"",
        "`"-ABSLOG=$AbsLog`""
    ) -join ' ')

Remove-Item -LiteralPath $AbsLog -ErrorAction SilentlyContinue
$p = Start-Process -FilePath $engine -ArgumentList $argLine -PassThru
"pid=$($p.Id)"
"abslog=$AbsLog"
"argLine=$argLine"
