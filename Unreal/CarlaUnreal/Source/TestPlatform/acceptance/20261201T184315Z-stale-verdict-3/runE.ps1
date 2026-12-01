# E1 + E2: create a 30 Hz session through the backend API, start it, let the run
# degrade (this machine cannot hold 30 Hz), and read the panel's sync chip against
# an independent carla client.
[CmdletBinding()]
param([double]$Hz = 30.0, [string]$Map = "Town01")
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = "C:\SoftWare\MiniConda\envs\chat_carla\python.exe"
function Note($m) { Write-Host ("[{0:HH:mm:ss.fff}] {1}" -f (Get-Date), $m) }

$delta = [math]::Round(1.0 / $Hz, 6)
$body = @{ map = $Map; run = @{ sync_mode = $true; fixed_delta_seconds = $delta
                               record = $false; max_duration_s = 120 } } |
        ConvertTo-Json -Depth 6
Note "POST /sessions map=$Map fixed_delta=$delta"
$session = Invoke-RestMethod -Uri "http://127.0.0.1:8765/sessions" -Method Post `
    -ContentType 'application/json' -Body $body -TimeoutSec 60
$id = $session.id
Note "session id=$id state=$($session.state)"

$deadline = (Get-Date).AddSeconds(300)
$ready = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 3
    $cur = Invoke-RestMethod -Uri "http://127.0.0.1:8765/sessions/current" -TimeoutSec 30
    if ($cur.state -ne 'preview' -and $cur.state -ne 'loading' -and $cur.state -ne 'created') {
        Note "state=$($cur.state)"
        break
    }
    if ($cur.state -eq 'preview') { $ready = $true; break }
}
Note "current state=$($cur.state) (ready=$ready)"
$cur | ConvertTo-Json -Depth 6 | Set-Content (Join-Path $here 'e-current-preview.json')

& "$here\burst.ps1" -OutDir $here -Tag e-preview -Count 2 -IntervalMs 500

Note "POST /sessions/$id/start"
Invoke-RestMethod -Uri "http://127.0.0.1:8765/sessions/$id/start" -Method Post -TimeoutSec 60 |
    ConvertTo-Json -Depth 6 | Set-Content (Join-Path $here 'e-start.json')
Note "started; polling for the run_fallback event"

$t0 = Get-Date
$seen = $false
for ($i = 0; $i -lt 24; $i++) {
    Start-Sleep -Seconds 3
    $s = Invoke-RestMethod -Uri "http://127.0.0.1:8765/sessions/$id" -TimeoutSec 30
    $kinds = @()
    if ($s.events) { $kinds = $s.events | ForEach-Object { $_.kind } }
    $el = [math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
    Note ("t+{0}s state={1} hz={2} delta={3} events=[{4}]" -f $el, $s.state,
          $s.run_hz, $s.run_fixed_delta_seconds, ($kinds -join ','))
    if ($kinds -contains 'run_fallback') {
        $s.events | Where-Object { $_.kind -eq 'run_fallback' } |
            ConvertTo-Json -Depth 6 | Set-Content (Join-Path $here 'e-run-fallback-event.json')
        & "$here\burst.ps1" -OutDir $here -Tag e-degraded -Count 3 -IntervalMs 700
        $seen = $true
        break
    }
    if ($i -eq 2) { & "$here\burst.ps1" -OutDir $here -Tag e-30hz -Count 2 -IntervalMs 500 }
}
Note "run_fallback seen=$seen"

$s | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $here 'e-session-after.json')
Note "independent carla client:"
& $py "$here\ask_server.py" 2>&1 | Tee-Object -FilePath (Join-Path $here 'e-ask-server.txt') | ForEach-Object { "  $_" }
& "$here\burst.ps1" -OutDir $here -Tag e-final -Count 2 -IntervalMs 500
