# Statement 1, live half. A session is really running (ego + background traffic,
# ticks advancing) on a live simulator; then illegal map requests are fired at
# every entry point that can switch the map; then the SAME session must still be
# alive. Uses curl --noproxy because this machine has a stale WinINET proxy that
# answers 405 for localhost (see the report).
param([string]$Base = 'http://127.0.0.1:8765', [string]$SessionId = '')
$ErrorActionPreference = 'Stop'
function Req($method, $path, $body) {
    $a = @('-s', '--noproxy', '*', '-X', $method, "$Base$path", '-w', "`n__HTTP__%{http_code}`n", '--max-time', '120')
    if ($body) { $a += @('-H', 'Content-Type: application/json', '-d', $body) }
    $raw = & curl.exe @a 2>&1
    $text = ($raw -join "`n")
    $code = ''
    if ($text -match '__HTTP__(\d{3})') { $code = $Matches[1] }
    $payload = ($text -split "`n__HTTP__")[0]
    "--- $method $path" + $(if ($body) { "  body=$body" }) + "`n    HTTP $code`n    $payload"
    return [pscustomobject]@{ Code = $code; Body = $payload }
}

function Snapshot($label) {
    $r = Req 'GET' "/sessions/$SessionId" $null
    $o = ConvertFrom-Json $r.Body
    $t = [pscustomobject]@{
        label = $label; at = (Get-Date).ToString('HH:mm:ss.fff'); state = $o.state
        tick = $o.tick; sim_time = $o.sim_time; traffic = $o.traffic; walkers = $o.walkers
        ego = $(if ($o.ego) { "$($o.ego.id)@$($o.ego.location)" } else { $null })
        preview_degraded = $o.preview_degraded; sync_lost = $o.sync_lost
        stop_reason = $o.stop_reason; error = $o.error; map = $o.map
    }
    $t | Format-List | Out-String | Write-Host
    return $t
}

if (-not $SessionId) {
    $created = Req 'POST' '/sessions' '{"map":"Town10HD"}'
    $SessionId = (ConvertFrom-Json $created.Body).id
    "### session id = $SessionId"
}
"### current = " + (ConvertFrom-Json (Req 'GET' '/current' $null).Body).id

"`n=== 1. ask the simulator to load Town10HD through the product's own preview path ==="
$null = Req 'POST' '/sessions/preview_map' '{"map":"Town10HD"}'
$st = $null
for ($i = 0; $i -lt 40; $i++) {
    Start-Sleep -Seconds 5
    $o = ConvertFrom-Json (Req 'GET' "/sessions/$SessionId" $null).Body
    "    poll t+$((($i+1)*5))s state=$($o.state) tick=$($o.tick) traffic=$($o.traffic) ego=$(if($o.ego){"yes"}else{"no"}) err=$($o.error)"
    $st = $o
    if ($o.state -in @('preview','running','error','stopped')) { break }
}

"`n=== 2. start the run and let it tick ==="
$null = Req 'POST' "/sessions/$SessionId/start" $null
Start-Sleep -Seconds 6
$before = Snapshot 'A: running, before illegal requests'
Start-Sleep -Seconds 6
$before2 = Snapshot 'B: running, 6 s later (ticks must advance)'

"`n=== 3. illegal map requests through every entry point that can create/switch ==="
$bad = Req 'POST' '/sessions/preview_map' '{"map":"NoSuchTown_XYZ"}'
$bad2 = Req 'POST' '/sessions' '{"map":"NoSuchTown_XYZ"}'
$bad3 = Req 'POST' '/sessions/preview_map' '{"map":"Town11"}'
$bad4 = Req 'POST' '/sessions' '{"map":"Town11"}'
$bad5 = Req 'POST' '/sessions/preview_map' '{"map":"/Game/Carla/Maps/NoSuchTown/Town99_Opt.Town99_Opt"}'

"`n=== 4. the same session must still be alive ==="
Start-Sleep -Seconds 3
$after = Snapshot 'C: immediately after the illegal requests'
Start-Sleep -Seconds 8
$after2 = Snapshot 'D: 8 s later (ticks must still advance)'

"`n=== verdict inputs ==="
[pscustomobject]@{
    session_id = $SessionId
    bad_preview_map_http = $bad.Code
    bad_preview_map_detail = ($bad.Body | ConvertFrom-Json).detail
    bad_create_http = $bad2.Code
    bad_create_detail = ($bad2.Body | ConvertFrom-Json).detail
    excluded_preview_http = $bad3.Code
    excluded_create_http = $bad4.Code
    bogus_path_http = $bad5.Code
    tick_A = $before.tick; tick_B = $before2.tick; tick_C = $after.tick; tick_D = $after2.tick
    state_A = $before.state; state_C = $after.state; state_D = $after2.state
    ego_A = $before.ego; ego_C = $after.ego; ego_D = $after2.ego
    traffic_A = $before.traffic; traffic_C = $after.traffic; traffic_D = $after2.traffic
    current_still = (ConvertFrom-Json (Req 'GET' '/current' $null).Body).id
} | Format-List
