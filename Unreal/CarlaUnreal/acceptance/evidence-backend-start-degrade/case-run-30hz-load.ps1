# Statement 1 live numeric check, second attempt: 30 Hz run + a heavy world.
# The steady-state backend loop runs 20.7 ticks/s (48 ms), below the 2.5x budget
# threshold (83 ms), so nothing degrades -- as designed. This case adds real CARLA
# load (80 extra vehicles through the Python API) to make the server's frame time
# actually blow the budget, then watches the running-phase fallback.
$ErrorActionPreference = 'Continue'
$base = 'http://127.0.0.1:8765'
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function J($m, $u, $b) {
    if ($m -eq 'GET') { return (Invoke-WebRequest -UseBasicParsing -TimeoutSec 10 "$base$u").Content | ConvertFrom-Json }
    $body = if ($b) { $b | ConvertTo-Json -Depth 8 } else { '{}' }
    return (Invoke-WebRequest -UseBasicParsing -TimeoutSec 30 -Method Post -Uri "$base$u" -ContentType 'application/json' -Body $body).Content | ConvertFrom-Json
}

$cur = J GET '/sessions/current'
if ($cur.id) { try { J POST "/sessions/$($cur.id)/stop" $null | Out-Null } catch {}; try { J POST "/sessions/$($cur.id)/destroy" $null | Out-Null } catch {} }
Write-Output ((T) + 'previous session cleared')

$cfg = @{
    map = 'Town10HD'
    weather = @{ preset = 'ClearNoon' }
    traffic = @{ preset = 'dense' }
    algorithm = @{ id = 'carla.behavior'; params = @{ target_speed_kmh = 50 } }
    run = @{ sync_mode = $true; fixed_delta_seconds = 0.03333; record = $false; max_duration_s = 120 }
}
$s = J POST '/sessions' $cfg
$sid = $s.id
Write-Output ((T) + "created session $sid (run.fixed_delta_seconds=0.03333 -> 30 Hz, traffic=dense)")
J POST "/sessions/$sid/preview" $null | Out-Null
for ($i = 0; $i -lt 180; $i++) {
    Start-Sleep -Seconds 2
    $st = J GET "/sessions/$sid"
    if ($st.state -eq 'preview') { break }
    if ($st.state -eq 'error') { Write-Output ((T) + "PREVIEW ERROR: $($st.error)"); break }
}
$pre = J GET "/sessions/$sid"
Write-Output ((T) + "preview ready: preview_degraded=$($pre.preview_degraded) run_degraded=$($pre.run_degraded) delta=$($pre.fixed_delta)")
J POST "/sessions/$sid/start" $null | Out-Null
Write-Output ((T) + 'run started at 30 Hz')

$spawner = @'
import carla, sys, json
n = int(sys.argv[1]) if len(sys.argv) > 1 else 80
c = carla.Client("127.0.0.1", 2000); c.set_timeout(20.0)
w = c.get_world()
bps = [b for b in w.get_blueprint_library().filter("vehicle.*") if b.has_attribute("number_of_wheels")]
pts = w.get_map().get_spawn_points()
ids = []
for i in range(min(n, len(pts))):
    bp = bps[i % len(bps)]
    a = w.try_spawn_actor(bp, pts[i])
    if a is not None:
        ids.append(a.id)
print(json.dumps({"spawned": len(ids), "ids": ids}))
'@
$spawnerPath = 'C:\Temp\accept-start-degrade\spawn_load.py'
Set-Content -LiteralPath $spawnerPath -Value $spawner -Encoding UTF8
$out = & $py $spawnerPath 80 2>&1
Write-Output ((T) + "spawn load: $($out | Select-Object -Last 1)")
$ids = ($out | Select-Object -Last 1) | ConvertFrom-Json

for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Seconds 1
    $st = J GET "/sessions/$sid"
    Write-Output ((T) + "  run: tick=$($st.tick) delta=$($st.fixed_delta) preview_degraded=$($st.preview_degraded) run_degraded=$($st.run_degraded)")
    if ($st.run_degraded) { break }
}
$ev = J GET "/sessions/$sid/events.json"
Write-Output '---- fallback events ----'
$ev.events | Where-Object { $_.kind -match 'fallback' } | ForEach-Object { "  t=$([math]::Round($_.t,2)) $($_.kind): $($_.detail)" }

if ($ids.ids.Count -gt 0) {
    $cleanup = @'
import carla, sys, json
ids = json.loads(sys.argv[1])
c = carla.Client("127.0.0.1", 2000); c.set_timeout(20.0)
w = c.get_world()
gone = 0
for i in ids:
    a = w.get_actor(i)
    if a is not None:
        a.destroy(); gone += 1
print("destroyed", gone)
'@
    $cp = 'C:\Temp\accept-start-degrade\cleanup_load.py'
    Set-Content -LiteralPath $cp -Value $cleanup -Encoding UTF8
    $r = & $py $cp (ConvertTo-Json -Compress -InputObject @($ids.ids)) 2>&1
    Write-Output ((T) + "cleanup: $($r | Select-Object -Last 1)")
}
Write-Output 'DONE-30HZ-LOAD'
