# Statement 1, live half (v2, single-session, cold backend).
# Flow mirrors the panel: POST /sessions (create) -> POST /sessions/<id>/preview
# (load map) -> POST /sessions/<id>/start (run) -> illegal map names on every
# entry point -> the SAME session must still be running and moving.
param(
    [string]$Base = 'http://127.0.0.1:8765',
    [string]$Ev   = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\evidence-27',
    [string]$Py   = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe',
    [string]$BackendDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend'
)
$ErrorActionPreference = 'Stop'
$script:n = 0

function Req($method, $path, $body, $tag) {
    $a = @('-s', '--noproxy', '*', '-X', $method, "$Base$path", '-w', "`n__HTTP__%{http_code}`n", '--max-time', '400')
    if ($body) { $a += @('-H', 'Content-Type: application/json', '-d', $body) }
    $raw = (& curl.exe @a 2>&1) -join "`n"
    $code = if ($raw -match '__HTTP__(\d{3})') { $Matches[1] } else { '???' }
    $payload = ($raw -split "`n__HTTP__")[0].Trim()
    if ($tag) { Set-Content -Path (Join-Path $Ev $tag) -Value ("$method $path`nbody=$body`nHTTP $code`n$payload") }
    "--- [$tag] $method $path" + $(if ($body) { "  body=$body" }) + "`n    HTTP $code`n    " + ($payload.Substring(0, [Math]::Min(600, $payload.Length)))
    return [pscustomobject]@{ Code = $code; Body = $payload }
}

function RestartBackend($tag) {
    $oldPidFile = Join-Path $Ev 'backend-8765.pid'
    if (Test-Path $oldPidFile) { Stop-Process -Id ([int](Get-Content $oldPidFile)) -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    $p = Start-Process -FilePath $Py -ArgumentList 'run.py' -WorkingDirectory $BackendDir -PassThru -NoNewWindow `
        -RedirectStandardOutput (Join-Path $Ev "$tag.out.txt") -RedirectStandardError (Join-Path $Ev "$tag.err.txt")
    Set-Content $oldPidFile $p.Id
    "### backend restarted: pid=$($p.Id)  logs=$tag.err.txt"
    for ($i = 0; $i -lt 30; $i++) {
        Start-Sleep -Seconds 2
        $h = & curl.exe -s --noproxy '*' -o NUL -w '%{http_code}' "$Base/health"
        if ($h -eq '200') { "### health 200 after $((($i + 1) * 2))s"; break }
    }
    Start-Sleep -Seconds 1
    "### health: " + (& curl.exe -s --noproxy '*' "$Base/health")
}

function Sess($id) { (Req 'GET' "/sessions/$id" $null $null).Body | ConvertFrom-Json }
function Line($o) { "state=$($o.state) tick=$($o.tick) sim_time=$($o.sim_time) traffic=$($o.traffic) speed_kmh=$($o.ego.speed_kmh) ego=($($o.ego.x),$($o.ego.y)) preview_degraded=$($o.preview_degraded) error=$($o.error)" }

"`n########## 0. flush the world to a different map so the next load is a real load ##########"
$flush = Req 'POST' '/sessions' '{"map":"Town05_Opt"}' 's1-00-flush-create.json'
$fid = (ConvertFrom-Json $flush.Body).id
"### flush session = $fid ; previewing Town05 ..."
$t0 = Get-Date
$fp = Req 'POST' "/sessions/$fid/preview" $null 's1-00-flush-preview.json'
"### flush preview took $([int]((Get-Date) - $t0).TotalSeconds)s -> $($fp.Code)"
$fo = ($fp.Body | ConvertFrom-Json)
"### flush world now: " + (& curl.exe -s --noproxy '*' "$Base/sessions/$fid" | ConvertFrom-Json).map

"`n########## 1. cold backend (restart) ##########"
RestartBackend 's1-cold'
"### sessions right after cold start: " + (& curl.exe -s --noproxy '*' "$Base/sessions")

"`n########## 2. cold-start FIRST entry on Town10HD ##########"
$c = Req 'POST' '/sessions' '{"map":"Town10HD"}' 's1-02-cold-create.json'
$sid = (ConvertFrom-Json $c.Body).id
"### session = $sid"
$t0 = Get-Date
$pv = Req 'POST' "/sessions/$sid/preview" $null 's1-02-cold-preview.json'
"### preview returned HTTP $($pv.Code) after $([int]((Get-Date) - $t0).TotalSeconds)s"
$o = ($pv.Body | ConvertFrom-Json)
"### after preview: " + (Line $o)

"`n########## 3. start the run ##########"
$st = Req 'POST' "/sessions/$sid/start" $null 's1-03-start.json'
Start-Sleep -Seconds 5
$A = Sess $sid; "### A (started)        " + (Line $A)
& $Py (Join-Path $Ev 'probe-world.py') 6 2>&1 | Tee-Object -FilePath (Join-Path $Ev 's1-04-world-before.txt')
Start-Sleep -Seconds 5
$B = Sess $sid; "### B (5 s later)      " + (Line $B)

"`n########## 4. illegal map names on every entry point ##########"
$bad1 = Req 'POST' '/sessions/preview_map' '{"map":"NoSuchTown_XYZ"}' 's1-05-illegal-preview_map-unknown.json'
$bad2 = Req 'POST' '/sessions' '{"map":"NoSuchTown_XYZ"}' 's1-05-illegal-create-unknown.json'
$bad3 = Req 'POST' '/sessions/preview_map' '{"map":"Town11"}' 's1-05-illegal-preview_map-excluded.json'
$bad4 = Req 'POST' '/sessions' '{"map":"Town11"}' 's1-05-illegal-create-excluded.json'
$bad5 = Req 'POST' '/sessions/preview_map' '{"map":"/Game/Carla/Maps/Nope/Town99_Opt.Town99_Opt"}' 's1-05-illegal-preview_map-path.json'
$bad6 = Req 'POST' '/sessions/preview_map' '{"map":""}' 's1-05-illegal-preview_map-empty.json'
$bad7 = Req 'POST' "/sessions/$sid/weather" '{"preset":"NotAWeather"}' 's1-05-illegal-weather.json'

"`n########## 5. the same session must still be alive and moving ##########"
$C = Sess $sid; "### C (right after)    " + (Line $C)
& $Py (Join-Path $Ev 'probe-world.py') 6 2>&1 | Tee-Object -FilePath (Join-Path $Ev 's1-06-world-after.txt')
Start-Sleep -Seconds 4
$D = Sess $sid; "### D (4 s later)      " + (Line $D)
$cur = (& curl.exe -s --noproxy '*' "$Base/sessions/current" | ConvertFrom-Json)
"### /sessions/current -> id=$($cur.id) state=$($cur.state) tick=$($cur.tick)"

"`n########## verdict inputs ##########"
[pscustomobject]@{
    session_id = $sid
    preview_http_after_illegal = $pv.Code
    illegal_preview_map = "$($bad1.Code) $((ConvertFrom-Json $bad1.Body).detail)"
    illegal_create = "$($bad2.Code) $((ConvertFrom-Json $bad2.Body).detail)"
    illegal_excluded_preview = "$($bad3.Code) $((ConvertFrom-Json $bad3.Body).detail)"
    illegal_excluded_create = "$($bad4.Code) $((ConvertFrom-Json $bad4.Body).detail)"
    illegal_path = "$($bad5.Code) $((ConvertFrom-Json $bad5.Body).detail)"
    illegal_empty = "$($bad6.Code) $((ConvertFrom-Json $bad6.Body).detail)"
    illegal_weather = "$($bad7.Code) $((ConvertFrom-Json $bad7.Body).detail)"
    tick_A = $A.tick; tick_B = $B.tick; tick_C = $C.tick; tick_D = $D.tick
    state_A = $A.state; state_C = $C.state; state_D = $D.state
    speed_A = $A.ego.speed_kmh; speed_C = $C.ego.speed_kmh; speed_D = $D.ego.speed_kmh
    ego_A = "($($A.ego.x),$($A.ego.y))"; ego_C = "($($C.ego.x),$($C.ego.y))"; ego_D = "($($D.ego.x),$($D.ego.y))"
    traffic_A = $A.traffic; traffic_C = $C.traffic; traffic_D = $D.traffic
    current_id = $cur.id; current_state = $cur.state
} | Format-List
