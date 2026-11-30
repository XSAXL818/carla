param(
  [Parameter(Mandatory=$true)][string]$Map,
  [Parameter(Mandatory=$true)][string]$LogPath,
  [int]$WaitSeconds = 180
)
$ErrorActionPreference = 'Stop'
$UE     = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$UPROJ  = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$BACKEND= 'http://127.0.0.1:8765'

$running = Get-Process UnrealEditor -ErrorAction SilentlyContinue
if ($running) { throw "UnrealEditor already running (pid $($running.Id -join ',')) - singleton rule violated" }

Remove-Item $LogPath -ErrorAction SilentlyContinue
$uargs = @(
  $UPROJ, '-game', '-windowed', '-ResX=1280', '-ResY=720', '-nosound', '-nologtimes',
  "-TestPlatformBackend=$BACKEND", '-Map', $Map,
  '-ExecCmds=r.ScreenPercentage 70,r.Shadow.Virtual.Enable 0,sg.ViewDistanceQuality 0,sg.TextureQuality 1,sg.ShadowQuality 0',
  "-ABSLOG=$LogPath"
)
$p = Start-Process -FilePath $UE -ArgumentList $uargs -WorkingDirectory (Split-Path $UPROJ) -PassThru
"launched pid=$($p.Id) map=$Map log=$LogPath" | Out-File -FilePath "$LogPath.cmd" -Encoding utf8
($uargs -join ' ') | Out-File -FilePath "$LogPath.cmd" -Encoding utf8 -Append

$deadline = (Get-Date).AddSeconds($WaitSeconds)
$markers = @(
  'panel gate: run started',
  'not an entry map, the panel stays off',
  'left the entry flow',
  'test platform UI added',
  'Bringing World',
  'failed to resolve',
  'config panel'
)
$seen = @{}
while ((Get-Date) -lt $deadline) {
  Start-Sleep -Milliseconds 500
  if (-not (Test-Path $LogPath)) { continue }
  foreach ($line in (Get-Content $LogPath -Tail 400 -ErrorAction SilentlyContinue)) {
    foreach ($m in $markers) {
      if ($line -like "*$m*" -and -not $seen.ContainsKey($m)) {
        $seen[$m] = (Get-Date -Format 'HH:mm:ss')
        "[$($seen[$m])] $($line.Trim())" | Out-File -FilePath "$LogPath.markers" -Append -Encoding utf8
      }
    }
  }
  # stop once the panel question is answered and the world is up
  if ($seen.ContainsKey('test platform UI added') -or $seen.ContainsKey('not an entry map, the panel stays off') -or $seen.ContainsKey('config panel disabled')) {
    if ($seen.ContainsKey('test platform UI added') -or $seen.ContainsKey('not an entry map, the panel stays off')) { break }
  }
  if ($p.HasExited) { "process exited early code=$($p.ExitCode)"; break }
}
Start-Sleep -Seconds 2
"--- markers ($Map):"
Get-Content "$LogPath.markers" -ErrorAction SilentlyContinue
$alive = -not (Get-Process -Id $p.Id -ErrorAction SilentlyContinue).HasExited
"alive_before_kill=$alive pid=$($p.Id)"
Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 3
$left = Get-Process UnrealEditor -ErrorAction SilentlyContinue
"unrealeditor_left=$([bool]$left)"


