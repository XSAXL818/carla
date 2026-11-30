# Regression: the panel's synchronous clock (0.05 s / 20 Hz is the only value the
# panel exposes) plus the wider range /config/schema advertises (0.01 .. 0.5).
# For each delta: create a session, preview, start, then read the settings the
# SIMULATOR actually holds and check the substep invariants:
#   1 <= max_substeps <= 16
#   fixed_delta_seconds <= max_substep_delta_time * max_substeps
param([string]$Base = 'http://127.0.0.1:8765', [string]$Python = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe')
$ErrorActionPreference = 'Continue'

function PostJson($url, $body) {
    $r = curl.exe -sS -w "`n[HTTP %{http_code}]" -X POST $url -H 'Content-Type: application/json' -d $body
    return ($r -join "`n")
}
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
    $cfg = '{"map":"Town05","run":{"sync_mode":true,"fixed_delta_seconds":' + $d + ',"record":false,"max_duration_s":20}}'
    $r = PostJson "$Base/sessions/preview_map" $cfg
    Write-Host "preview_map -> $r"
    $cur = (curl.exe -sS "$Base/sessions/current") | ConvertFrom-Json
    if ($cur.state -eq 'error') { Write-Host "preview failed: $($cur.error)"; continue }
    $st = PostJson "$Base/sessions/$($cur.id)/start" '{}'
    Write-Host "start -> $($st.Substring([Math]::Max(0, $st.Length - 260)))"
    Start-Sleep -Seconds 3
    $live = Settings
    Write-Host "simulator settings: $live"
    $o = $live | ConvertFrom-Json
    $ok = ($o.sync -eq $true) -and
          ([math]::Abs([double]$o.delta - $d) -lt 0.001) -and
          ($o.substepping -eq $true) -and
          ($o.max_substeps -ge 1) -and ($o.max_substeps -le 16) -and
          ([double]$o.delta -le ([double]$o.max_substep_delta_time * [double]$o.max_substeps + 1e-9))
    Write-Host ("INVARIANTS delta={0} sync={1} substepping={2} max_substeps={3} max_substep_dt={4} -> {5}" -f `
        $o.delta, $o.sync, $o.substepping, $o.max_substeps, $o.max_substep_delta_time, $(if ($ok) { 'OK' } else { 'VIOLATED' }))
    $null = PostJson "$Base/sessions/$($cur.id)/destroy" '{}'
    Start-Sleep -Seconds 2
}
