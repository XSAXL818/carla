# Statement 1, live numeric check: start a run posted ABOVE 20 Hz (0.03333 s = 30 Hz)
# against the real slow editor and watch the running-phase fallback land on 20 Hz.
$ErrorActionPreference = 'Continue'
$base = 'http://127.0.0.1:8765'
$sw = [Diagnostics.Stopwatch]::StartNew()
function T { '[' + $sw.Elapsed.TotalSeconds.ToString('0.00') + 's] ' }
function J($m, $u, $b) {
    if ($m -eq 'GET') { return (Invoke-WebRequest -UseBasicParsing -TimeoutSec 10 "$base$u").Content | ConvertFrom-Json }
    $body = if ($b) { $b | ConvertTo-Json -Depth 8 } else { '{}' }
    return (Invoke-WebRequest -UseBasicParsing -TimeoutSec 30 -Method Post -Uri "$base$u" -ContentType 'application/json' -Body $body).Content | ConvertFrom-Json
}

$cur = J GET '/sessions/current'
Write-Output ((T) + "current before: id=$($cur.id) state=$($cur.state) delta=$($cur.fixed_delta) preview_degraded=$($cur.preview_degraded) run_degraded=$($cur.run_degraded)")
if ($cur.id) {
    try { J POST "/sessions/$($cur.id)/stop" $null | Out-Null; Write-Output ((T) + 'stopped previous session') } catch { Write-Output ((T) + "stop failed: $($_.Exception.Message)") }
    try { J POST "/sessions/$($cur.id)/destroy" $null | Out-Null; Write-Output ((T) + 'destroyed previous session') } catch { Write-Output ((T) + "destroy failed: $($_.Exception.Message)") }
}

$cfg = @{
    map = 'Town10HD'
    weather = @{ preset = 'ClearNoon' }
    traffic = @{ preset = 'light' }
    algorithm = @{ id = 'carla.behavior'; params = @{ target_speed_kmh = 50 } }
    run = @{ sync_mode = $true; fixed_delta_seconds = 0.03333; record = $false; max_duration_s = 120 }
}
$s = J POST '/sessions' $cfg
$sid = $s.id
Write-Output ((T) + "created session $sid state=$($s.state)")

J POST "/sessions/$sid/preview" $null | Out-Null
Write-Output ((T) + 'preview requested')
for ($i = 0; $i -lt 180; $i++) {
    Start-Sleep -Seconds 2
    $st = J GET "/sessions/$sid"
    if ($i % 5 -eq 0) { Write-Output ((T) + "  preview wait: state=$($st.state) tick=$($st.tick) preview_degraded=$($st.preview_degraded) delta=$($st.fixed_delta)") }
    if ($st.state -eq 'preview') { break }
    if ($st.state -eq 'error') { Write-Output ((T) + "PREVIEW ERROR: $($st.error)"); break }
}
$pre = J GET "/sessions/$sid"
Write-Output ((T) + "preview ready: state=$($pre.state) preview_degraded=$($pre.preview_degraded) run_degraded=$($pre.run_degraded) delta(preview)=$($pre.fixed_delta)")

J POST "/sessions/$sid/start" $null | Out-Null
Write-Output ((T) + 'run requested (run.fixed_delta_seconds=0.03333 -> expect _target_hz 33.33)')
for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 700
    $st = J GET "/sessions/$sid"
    Write-Output ((T) + "  run: state=$($st.state) tick=$($st.tick) delta=$($st.fixed_delta) preview_degraded=$($st.preview_degraded) run_degraded=$($st.run_degraded) sync=$($st.sync_mode)")
    if ($st.run_degraded) { break }
}
$ev = J GET "/sessions/$sid/events.json"
Write-Output '---- events ----'
$ev.events | ForEach-Object { "  t=$([math]::Round($_.t,2)) $($_.kind): $($_.detail)" }
Write-Output 'DONE-30HZ'
