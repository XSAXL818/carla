# Statement 1 (world-free half): every entry point that can create a session or
# switch the map, probed with an unknown map name and with an excluded map.
# Read-only against the product: only HTTP requests.
param([string]$Base = 'http://127.0.0.1:8765')
$ErrorActionPreference = 'Stop'

function Show($label, $method, $url, $body) {
    $args = @{ Uri = $url; Method = $method; SkipHttpErrorCheck = $true; TimeoutSec = 30 }
    if ($body) {
        $args.Body = $body
        $args.ContentType = 'application/json'
    }
    $r = Invoke-WebRequest @args
    "=== $label"
    "  $method $url"
    if ($body) { "  body: $body" }
    "  HTTP $([int]$r.StatusCode)"
    "  resp: $($r.Content)"
}

"--- sessions before ---"
(Invoke-WebRequest "$Base/sessions" -TimeoutSec 10).Content

Show 'POST /sessions map=NoSuchTown_XYZ' 'POST' "$Base/sessions" '{"map":"NoSuchTown_XYZ"}'
Show 'POST /sessions map=Town11 (excluded)' 'POST' "$Base/sessions" '{"map":"Town11"}'
Show 'POST /sessions map=""' 'POST' "$Base/sessions" '{"map":""}'
Show 'POST /sessions map=null' 'POST' "$Base/sessions" '{"map":null}'
Show 'POST /sessions/preview_map map=NoSuchTown_XYZ' 'POST' "$Base/sessions/preview_map" '{"map":"NoSuchTown_XYZ"}'
Show 'POST /sessions/preview_map map=Nope/Town99_Opt' 'POST' "$Base/sessions/preview_map" '{"map":"Nope/Town99_Opt"}'
Show 'POST /sessions/preview_map map=EmptyMap (excluded)' 'POST' "$Base/sessions/preview_map" '{"map":"EmptyMap"}'

"--- sessions after (must be unchanged: no session was created) ---"
(Invoke-WebRequest "$Base/sessions" -TimeoutSec 10).Content

"--- valid create, canonicalisation of a full package path ---"
$r = Invoke-WebRequest -Uri "$Base/sessions" -Method POST -ContentType 'application/json' `
    -Body '{"map":"/Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt"}' -SkipHttpErrorCheck -TimeoutSec 30
"  HTTP $([int]$r.StatusCode)  resp: $($r.Content)"
$sid = (ConvertFrom-Json $r.Content).id
if ($sid) {
    "  created session $sid -> destroying it again"
    (Invoke-WebRequest "$Base/sessions/$sid/destroy" -Method POST -SkipHttpErrorCheck -TimeoutSec 30).Content
}
