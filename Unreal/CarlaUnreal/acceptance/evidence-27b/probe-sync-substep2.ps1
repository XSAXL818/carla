# Regression: the panel's synchronous clock (0.05 s / 20 Hz is the only value the
# panel exposes) plus the wider range /config/schema advertises (0.01 .. 0.5).
# Per delta: preview_map -> poll until state=preview -> /start -> read the settings
# the SIMULATOR holds, then read two status samples and check the stream's clock:
#   sim_time / tick  must equal the requested delta
# and the substep invariants:
#   1 <= max_substeps <= 16 ; delta <= max_substep_delta_time * max_substeps
param([string]$Base = 'http://127.0.0.1:8765', [string]$Python = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe')
$ErrorActionPreference = 'Continue'
function PostJson($url, $body) { return ((curl.exe -sS -w "`n[HTTP %{http_code}]" -X POST $url -H 'Content-Type: application/json' -d $body) -join "`n") }
function Cur() { return ((curl.exe -sS "$Base/sessions/current") | ConvertFrom-Json) }
function Settings() {
    $out = & $Python -c @"
import carla, json
c = carla.Client('127.0.0.1', 2000); c.set_timeout(30.0)
s = c.get_world().get_settings()
print(json.dumps({'sync': s.synchronous_mode, 'delta': s.fixed_delta_seconds,
                  'substepping': s.substepping, 'max_substeps': s.max_substeps,
                  'max_substep_delta_time': s.max_substep_delta_time}))
"@ 2>$null
    return ($out -join '')
}
foreach ($d in @(0.05, 0.01, 0.02, 0.0333, 0.1, 0.5)) {
    Write-Host ("=== delta {0} s ({1:N1} Hz) ===" -f $d, (1.0 / $d))
    $cfg = '{"map":"Town05","run":{"sync_mode":true,"fixed_delta_seconds":' + $d + ',"record":false,"max_duration_s":30}}'
    Write-Host "preview_map -> $(PostJson "$Base/sessions/preview_map" $cfg | Select-String -Pattern 'preview_loading|error|detail' | Out-String -Width 400)"
    $deadline = (Get-Date).AddSeconds(180)
    do { Start-Sleep -Milliseconds 1500; $cur = Cur } while ($cur.state -eq 'preview_loading' -and (Get-Date) -lt $deadline)
    Write-Host "preview settled: id=$($cur.id) state=$($cur.state) error=$($cur.error)"
    if ($cur.state -ne 'preview') { Write-Host "cannot start from state $($cur.state)"; continue }
    Write-Host "start -> $(PostJson "$Base/sessions/$($cur.id)/start" '{}' | Select-String -Pattern '"state"|detail' | Out-String -Width 400)"
    Start-Sleep -Seconds 5
    $live = Settings
    Write-Host "simulator settings: $live"
    $o = $live | ConvertFrom-Json
    $a = Cur; Start-Sleep -Seconds 4; $b = Cur
    $dt = [double]$b.tick - [double]$a.tick
    $ds = [double]$b.sim_time - [double]$a.sim_time
    $per = if ($dt -gt 0) { $ds / $dt } else { 0 }
    Write-Host ("stream clock: tick {0}->{1} (d={2}) sim_time {3}->{4} (d={5}) => {6:N5} s/tick" -f $a.tick, $b.tick, $dt, $a.sim_time, $b.sim_time, $ds, $per)
    $okSet = ($o.sync -eq $true) -and ([math]::Abs([double]$o.delta - $d) -lt 0.001) -and ($o.substepping -eq $true) -and `
             ($o.max_substeps -ge 1) -and ($o.max_substeps -le 16) -and `
             ([double]$o.delta -le ([double]$o.max_substep_delta_time * [double]$o.max_substeps + 1e-9))
    $okClock = ($dt -gt 0) -and ([math]::Abs($per - $d) -lt 0.002)
    Write-Host ("VERDICT delta={0}: settings={1} clock={2}" -f $d, $(if ($okSet) { 'OK' } else { 'VIOLATED' }), $(if ($okClock) { 'OK' } else { 'VIOLATED' }))
    $null = PostJson "$Base/sessions/$($cur.id)/destroy" '{}'
    Start-Sleep -Seconds 2
}
