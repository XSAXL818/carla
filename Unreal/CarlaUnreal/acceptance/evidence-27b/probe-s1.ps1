# Statement 1 proof: a live session must survive an illegal map request.
# Read-only against the backend: no source or config is touched.
param(
    [string]$Base = 'http://127.0.0.1:8765'
)
$ErrorActionPreference = 'Continue'
$stamp = { param($t) "[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss.fff'), $t }

function Show-Status([string]$id, [string]$tag) {
    $r = Invoke-WebRequest "$Base/sessions/$id" -SkipHttpErrorCheck -TimeoutSec 60
    $j = $r.Content | ConvertFrom-Json
    & $stamp ("{0} HTTP {1} id={2} state={3} map={4} tick={5} sim={6} traffic={7} ego_speed={8} ego_xy=({9},{10}) error={11}" -f `
        $tag, $r.StatusCode, $j.id, $j.state, $j.map, $j.tick, $j.sim_time, $j.traffic, $j.ego.speed_kmh, `
        $j.ego.x, $j.ego.y, $j.error)
    return $j
}

function Post-Json([string]$url, [string]$body, [string]$tag) {
    $r = Invoke-WebRequest $url -Method Post -ContentType 'application/json' -Body $body -SkipHttpErrorCheck -TimeoutSec 120
    & $stamp ("{0} POST {1} body={2} -> HTTP {3} : {4}" -f $tag, $url, $body, $r.StatusCode, $r.Content)
    return $r
}

$cur = Invoke-WebRequest "$Base/sessions/current" -SkipHttpErrorCheck -TimeoutSec 60
$c = $cur.Content | ConvertFrom-Json
& $stamp ("S1-0 GET /sessions/current -> HTTP {0} id={1} state={2} map={3} tick={4} traffic={5}" -f `
    $cur.StatusCode, $c.id, $c.state, $c.map, $c.tick, $c.traffic)
$id = $c.id

$a = Show-Status $id 'S1-1 sample-A'
Start-Sleep -Seconds 4
$b = Show-Status $id 'S1-2 sample-B'
& $stamp ("S1-3 tick advanced in preview: {0} -> {1} (delta {2})" -f $a.tick, $b.tick, ($b.tick - $a.tick))

$s = Post-Json "$Base/sessions/$id/start" '{}' 'S1-4 start'
$st = $s.Content | ConvertFrom-Json
& $stamp ("S1-4b after start: state={0} tick={1}" -f $st.state, $st.tick)

Start-Sleep -Seconds 6
$c1 = Show-Status $id 'S1-5 running-A'
Start-Sleep -Seconds 6
$c2 = Show-Status $id 'S1-6 running-B'
& $stamp ("S1-7 running tick advanced: {0} -> {1} (delta {2}); ego moved {3:N2} m; speed {4} -> {5} km/h" -f `
    $c1.tick, $c2.tick, ($c2.tick - $c1.tick), `
    [math]::Sqrt([math]::Pow($c2.ego.x - $c1.ego.x, 2) + [math]::Pow($c2.ego.y - $c1.ego.y, 2)), `
    $c1.ego.speed_kmh, $c2.ego.speed_kmh)

# --- the illegal map request, exactly what the panel sends when the operator
# --- types a name that does not exist and hits "进场"
$bad = Post-Json "$Base/sessions/preview_map" '{"map":"L_NoSuchMap_XYZ"}' 'S1-8 ILLEGAL preview_map'
$badj = $null
try { $badj = $bad.Content | ConvertFrom-Json } catch { }

$d = Show-Status $id 'S1-9 after-illegal-A'
Start-Sleep -Seconds 6
$e = Show-Status $id 'S1-10 after-illegal-B'
& $stamp ("S1-11 SAME session still running after the illegal request: id {0} -> {1}; state {2}; tick {3} -> {4} (delta {5}); ego moved {6:N2} m" -f `
    $id, $e.id, $e.state, $d.tick, $e.tick, ($e.tick - $d.tick), `
    [math]::Sqrt([math]::Pow($e.ego.x - $d.ego.x, 2) + [math]::Pow($e.ego.y - $d.ego.y, 2)))

# --- the same rejection through the other creation entry point
$bad2 = Post-Json "$Base/sessions" '{"map":"No_Such_Town_9"}' 'S1-12 ILLEGAL POST /sessions'
$f = Show-Status $id 'S1-13 after-illegal-create-A'
Start-Sleep -Seconds 4
$g = Show-Status $id 'S1-14 after-illegal-create-B'
& $stamp ("S1-15 session survived POST /sessions with a bad map: id {0} -> {1} state {2} tick {3} -> {4}" -f `
    $id, $g.id, $g.state, $f.tick, $g.tick)

# --- exclusions / malformed values, one probe each
foreach ($case in @(
    @{ tag = 'S1-16 excluded-map Town11'; body = '{"map":"Town11"}' },
    @{ tag = 'S1-17 excluded-map EmptyMap'; body = '{"map":"EmptyMap"}' },
    @{ tag = 'S1-18 non-string map'; body = '{"map":42}' },
    @{ tag = 'S1-19 empty map'; body = '{"map":"   "}' },
    @{ tag = 'S1-20 path that does not exist'; body = '{"map":"/Game/Carla/Maps/NoSuchDir/Town99_Opt"}' },
    @{ tag = 'S1-21 near-miss name'; body = '{"map":"Town051"}' }
)) {
    $r = Post-Json "$Base/sessions/preview_map" $case.body $case.tag
}
$h = Show-Status $id 'S1-22 final'
& $stamp ("S1-23 END: current id={0} state={1} tick={2}" -f $h.id, $h.state, $h.tick)
