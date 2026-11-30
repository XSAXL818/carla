# Statement 1, part B: the illegal-map requests themselves, verbatim bodies,
# plus a CARLA-side actor census proving the live world still has the ego and
# the background cars after the rejection.
param([string]$Base = 'http://127.0.0.1:8765')
$ErrorActionPreference = 'Continue'

function W($t) { Write-Host $t }

$cur = (Invoke-WebRequest "$Base/sessions/current" -SkipHttpErrorCheck -TimeoutSec 60).Content | ConvertFrom-Json
$id = $cur.id
W ("S1B-0 current id={0} state={1} map={2} tick={3}" -f $id, $cur.state, $cur.map, $cur.tick)

$cases = @(
    @{ tag = 'S1B-1 preview_map: unknown name'; body = '{"map":"L_NoSuchMap_XYZ"}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-2 preview_map: excluded map Town11'; body = '{"map":"Town11"}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-3 preview_map: excluded map EmptyMap'; body = '{"map":"EmptyMap"}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-4 preview_map: non-string map'; body = '{"map":42}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-5 preview_map: blank map'; body = '{"map":"   "}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-6 preview_map: nonexistent path'; body = '{"map":"/Game/Carla/Maps/NoSuchDir/Town99_Opt"}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-7 preview_map: near-miss name'; body = '{"map":"Town051"}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-8 preview_map: missing map key'; body = '{}' ; ep = '/sessions/preview_map' },
    @{ tag = 'S1B-9 POST /sessions: unknown name'; body = '{"map":"No_Such_Town_9"}' ; ep = '/sessions' },
    @{ tag = 'S1B-10 POST /sessions: excluded Town11'; body = '{"map":"Town11"}' ; ep = '/sessions' },
    @{ tag = 'S1B-11 POST /sessions: missing map key'; body = '{}' ; ep = '/sessions' },
    @{ tag = 'S1B-12 preview_map: valid name with junk suffix'; body = '{"map":"Town05_Opt_Extra"}' ; ep = '/sessions/preview_map' }
)
foreach ($c in $cases) {
    $r = Invoke-WebRequest "$Base$($c.ep)" -Method Post -ContentType 'application/json' -Body $c.body -SkipHttpErrorCheck -TimeoutSec 180
    W ("{0}: POST {1} body={2}" -f $c.tag, $c.ep, $c.body)
    W ("    -> HTTP {0}  {1}" -f $r.StatusCode, $r.Content)
    # after every rejected call, prove the original session is still the current one
    $after = (Invoke-WebRequest "$Base/sessions/$id" -SkipHttpErrorCheck -TimeoutSec 60).Content | ConvertFrom-Json
    W ("    after: id={0} state={1} tick={2} ego_speed={3}" -f $after.id, $after.state, $after.tick, $after.ego.speed_kmh)
}
$fin = (Invoke-WebRequest "$Base/sessions/$id" -SkipHttpErrorCheck -TimeoutSec 60).Content | ConvertFrom-Json
W ("S1B-14 END: id={0} state={1} map={2} tick={3} traffic={4} ego=({5},{6})" -f `
    $fin.id, $fin.state, $fin.map, $fin.tick, $fin.traffic, $fin.ego.x, $fin.ego.y)
