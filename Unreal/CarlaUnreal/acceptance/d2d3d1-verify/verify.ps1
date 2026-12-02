#requires -Version 7.0
<#
D1 + D3 live verification, one editor session.

Sequence
  1. launch the editor (which starts the backend on 8765)
  2. wait for /health, capture the D3 world-query block
  3. D1: preview Town10HD, then 0.22 s later preview Town01
     -> expect 409 + a readable "正在加载地图 …" message, and Town10HD keeps loading
  4. wait for that load to reach state=preview (this is also the D2 surface: the
     script polls /health every 500 ms throughout, like the panel does)
  5. D3: two more preview rounds on the same backend process (the reported
     failure was three consecutive timeouts on one process)
  6. D1: two identical previews in a row -> the second is a duplicate, not a load
  7. D3: suspend the editor process (the CARLA server lives inside it), read
     /health while the world is unreadable, resume, then preview again and show
     the client is rebuilt and the map loads
  8. teardown, verify ports are free, grep the editor log for the D2 assertion

Every step writes its raw output under -OutDir.
#>
param(
    [string]$MapA = 'Town10HD',
    [string]$MapB = 'Town01',
    [int]$StartTimeoutS = 160,
    [int]$LoadTimeoutS = 180,
    [string]$OutDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\d2d3d1-verify'
)

$ErrorActionPreference = 'Stop'
$engine   = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$project  = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$backend  = 'http://127.0.0.1:8765'
$runPorts = 2000, 2001, 2002, 8765
$stamp    = (Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssZ')
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$logPath  = Join-Path $OutDir "editor-$stamp.log"
$results  = [System.Collections.Generic.List[string]]::new()
$script:editorPid = 0
$script:failures = 0

function Note([string]$text) {
    $line = '{0} {1}' -f (Get-Date).ToString('HH:mm:ss.fff'), $text
    $script:results.Add($line)
    Write-Host $line
}
function Fail([string]$text) { $script:failures++; Note "FAIL: $text" }
function Ok([string]$text)   { Note "ok: $text" }

function Get-Json([string]$path, [int]$timeoutSec = 20) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $r = Invoke-RestMethod -Uri "$backend$path" -TimeoutSec $timeoutSec
        return @{ ok = $true; ms = $sw.ElapsedMilliseconds; status = 200; body = $r }
    } catch {
        $sw.Stop()
        $status = 0; $body = $null
        if ($_.Exception.Response) {
            $status = [int]$_.Exception.Response.StatusCode
            $body = $_.ErrorDetails.Message
        } else { $body = $_.Exception.Message }
        return @{ ok = $false; ms = $sw.ElapsedMilliseconds; status = $status; body = $body }
    }
}

function Post-Json([string]$path, $payload, [int]$timeoutSec = 60) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $json = $payload | ConvertTo-Json -Depth 8 -Compress
    try {
        $r = Invoke-RestMethod -Uri "$backend$path" -Method Post -Body $json -ContentType 'application/json' -TimeoutSec $timeoutSec
        $sw.Stop()
        return @{ ok = $true; ms = $sw.ElapsedMilliseconds; status = 200; body = $r }
    } catch {
        $sw.Stop()
        $status = 0; $body = $null
        if ($_.Exception.Response) {
            $status = [int]$_.Exception.Response.StatusCode
            $body = $_.ErrorDetails.Message
        } else { $body = $_.Exception.Message }
        return @{ ok = $false; ms = $sw.ElapsedMilliseconds; status = $status; body = $body }
    }
}

function Save-Json([string]$name, $value) {
    $value | ConvertTo-Json -Depth 10 | Set-Content -Path (Join-Path $OutDir $name) -Encoding utf8
}

function Stop-PortOwners {
    foreach ($port in $runPorts) {
        $owners = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue
        foreach ($owner in $owners) {
            try { Stop-Process -Id $owner.OwningProcess -Force -ErrorAction Stop; Note "stopped pid $($owner.OwningProcess) on port $port" } catch { }
        }
    }
}

function Get-SessionState {
    $r = Get-Json '/sessions/current'
    if ($r.ok) { return $r.body }
    return $null
}

# Poll /health every 500 ms while waiting; returns the session state seen last.
function Wait-PreviewState([int]$timeoutS, [string]$tag) {
    $t0 = [System.Diagnostics.Stopwatch]::StartNew()
    $polls = 0; $misses = 0; $maxMs = 0; $last = $null
    while ($t0.Elapsed.TotalSeconds -lt $timeoutS) {
        $h = Get-Json '/health' 6
        $polls++
        if (-not $h.ok) { $misses++ } else { if ($h.ms -gt $maxMs) { $maxMs = $h.ms } }
        $last = Get-SessionState
        if ($last) {
            $state = "$($last.state)"
            if ($state -eq 'preview' -or $state -eq 'error' -or $state -eq 'idle' -or $state -eq 'stopped') {
                Note "$tag reached state=$state after $([Math]::Round($t0.Elapsed.TotalSeconds,1)) s (health polls=$polls misses=$misses max=${maxMs}ms)"
                $last | Add-Member -NotePropertyName _elapsed_s -NotePropertyValue ([Math]::Round($t0.Elapsed.TotalSeconds, 1)) -Force
                $last | Add-Member -NotePropertyName _health_polls -NotePropertyValue $polls -Force
                $last | Add-Member -NotePropertyName _health_misses -NotePropertyValue $misses -Force
                $last | Add-Member -NotePropertyName _health_max_ms -NotePropertyValue $maxMs -Force
                return $last
            }
        }
        Start-Sleep -Milliseconds 500
    }
    Note "$tag TIMED OUT after $timeoutS s (health polls=$polls misses=$misses max=${maxMs}ms)"
    return $last
}

try {
    Stop-PortOwners
    Start-Sleep -Milliseconds 400

    $argLine = @(
        "`"$project`"", '-game', '-windowed', '-ResX=1280', '-ResY=720', '-nosound',
        '"-TestPlatformBackend=http://127.0.0.1:8765"', "`"-ABSLOG=$logPath`""
    ) -join ' '
    Note "launch: $engine $argLine"
    $proc = Start-Process -FilePath $engine -ArgumentList $argLine -PassThru
    $script:editorPid = $proc.Id
    Note "editor pid $($proc.Id)"

    # ---- 2. backend up ------------------------------------------------------
    $t0 = [System.Diagnostics.Stopwatch]::StartNew()
    $up = $false
    while ($t0.Elapsed.TotalSeconds -lt $StartTimeoutS) {
        $h = Get-Json '/health' 5
        if ($h.ok) { $up = $true; break }
        Start-Sleep -Milliseconds 500
    }
    if (-not $up) { Fail "backend never answered /health within $StartTimeoutS s"; throw 'no backend' }
    Note "backend answered /health after $([Math]::Round($t0.Elapsed.TotalSeconds,1)) s"

    Start-Sleep -Seconds 3
    # The first forced probe right after startup can exceed the 1.5 s health
    # budget (client construction while the editor is still booting), and the
    # backend then honestly answers "unconfirmed" instead of a cached green. The
    # panel polls, so wait for the connection to be confirmed rather than
    # demanding it in the very first answer.
    $settle = [System.Diagnostics.Stopwatch]::StartNew()
    $health0 = $null
    while ($settle.Elapsed.TotalSeconds -lt 40) {
        $health0 = Get-Json '/health?force=1' 30
        $shNow = $health0.body.carla.shared_client
        if ($health0.body.carla.connected -eq $true -and (-not $shNow -or $shNow.usable -eq $true)) { break }
        Start-Sleep -Milliseconds 700
    }
    Save-Json "01-health-start.json" $health0.body
    $sh = $health0.body.carla.shared_client
    if ($health0.body.carla.connected -eq $true -and $sh -and $sh.world_ok -eq $true) {
        Ok "start /health: world_query ok in $($sh.duration_s) s, usable=$($sh.usable), settled after $([Math]::Round($settle.Elapsed.TotalSeconds,1)) s" }
    elseif ($health0.body.carla.connected -eq $true) { Ok "start /health: carla connected (no shared client yet)" }
    else { Fail "start /health reports not connected after 40 s: $($health0.body.carla | ConvertTo-Json -Depth 4 -Compress)" }

    # ---- 3. D1: concurrent preview during a load ----------------------------
    $r1 = Post-Json '/sessions/preview_map' @{ map = $MapA }
    Note "preview $MapA -> HTTP $($r1.status) in $($r1.ms) ms state=$($r1.body.state)"
    Start-Sleep -Milliseconds 220
    $r2 = Post-Json '/sessions/preview_map' @{ map = $MapB }
    Save-Json '02-d1-second-preview.json' $r2.body
    $detail = ''
    $parsed = $null
    try { $parsed = $r2.body | ConvertFrom-Json } catch { }
    if ($parsed -and $parsed.detail) { $detail = "$($parsed.detail)" }
    elseif ($r2.body -is [string]) { $detail = $r2.body }
    if ($r2.status -eq 409 -and $detail -match '正在加载地图') { Ok "D1 second preview during load: HTTP 409 '$detail' in $($r2.ms) ms" }
    elseif ($r2.status -eq 200 -and $r2.body.duplicate_request) { Ok "D1 second preview treated as duplicate" }
    else { Fail "D1 second preview: HTTP $($r2.status) '$detail' (expected 409 正在加载地图)" }

    $s1 = Wait-PreviewState $LoadTimeoutS 'D1-load'
    Save-Json '03-d1-first-load.json' $s1
    if ($s1 -and "$($s1.state)" -eq 'preview') { Ok "D1: $MapA loaded, session state=preview map=$($s1.map)" }
    else { Fail "D1: $MapA did not reach preview (state=$($s1.state) error=$($s1.error))" }

    # map name resolution: what the engine was actually told
    $logText = if (Test-Path $logPath) { Get-Content $logPath -Raw } else { '' }
    if ($logText -match "Map '([^']+)' not found") { Fail "engine log still has a bare map name: $($Matches[1])" }
    else { Ok "engine log has no \"Map '<name>' not found\"" }
    $loaded = [regex]::Matches($logText, 'to LoadMap\(([^)]+)\)') | ForEach-Object { $_.Groups[1].Value }
    Note "LoadMap calls seen: $($loaded -join ' | ')"

    # ---- 5. D3: consecutive previews on one backend process ----------------
    foreach ($round in 1, 2) {
        $mapForRound = if ($round -eq 1) { $MapB } else { $MapA }
        $r = Post-Json '/sessions/preview_map' @{ map = $mapForRound }
        Note "D3 round ${round}: preview $mapForRound -> HTTP $($r.status) in $($r.ms) ms state=$($r.body.state)"
        $s = Wait-PreviewState $LoadTimeoutS "D3-round$round"
        Save-Json "05-d3-round$round.json" $s
        if ($s -and "$($s.state)" -eq 'preview') { Ok "D3 round ${round}: loaded in $($s._elapsed_s) s (health polls=$($s._health_polls), max $($s._health_max_ms) ms)" }
        else { Fail "D3 round ${round}: state=$($s.state) error=$($s.error)" }
    }

    # ---- 6. D1: identical preview twice -----------------------------------
    $d1 = Post-Json '/sessions/preview_map' @{ map = $MapB }
    Note "preview $MapB -> HTTP $($d1.status) ms=$($d1.ms) state=$($d1.body.state)"
    Start-Sleep -Milliseconds 200
    $d2 = Post-Json '/sessions/preview_map' @{ map = $MapB }
    Save-Json '06-d1-duplicate.json' $d2.body
    if ($d2.status -eq 200 -and $d2.body.duplicate_request) { Ok "D1 duplicate preview: HTTP 200 duplicate_request, $($d2.ms) ms" }
    elseif ($d2.status -eq 409) { Ok "D1 duplicate preview rejected: 409 $($d2.body.detail)" }
    else { Fail "D1 duplicate preview: HTTP $($d2.status) $($d2.body | ConvertTo-Json -Depth 4 -Compress)" }
    $s = Wait-PreviewState $LoadTimeoutS 'D1-duplicate-load'
    if ($s -and "$($s.state)" -eq 'preview') { Ok "D1 duplicate path settled: preview after $($s._elapsed_s) s" }
    else { Fail "D1 duplicate path settled: state=$($s.state)" }

    # ---- 7. D3: wedge the editor, watch /health, recover -------------------
    if (-not ('Win32.Nt' -as [type])) {
        Add-Type -Namespace Win32 -Name Nt -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr ProcessHandle);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr ProcessHandle);
'@
    }
    $ep = Get-Process -Id $script:editorPid
    Note "suspending editor pid $($script:editorPid) for 10 s (a world query then cannot answer)"
    [void][Win32.Nt]::NtSuspendProcess($ep.Handle)
    Start-Sleep -Milliseconds 700
    $w1 = Get-Json '/health?force=1' 40
    Save-Json '07-d3-wedged-health.json' $w1.body
    Start-Sleep -Milliseconds 4200
    $w2 = Get-Json '/health?force=1' 40
    Save-Json '08-d3-wedged-health2.json' $w2.body
    $wedgedConnected = $w1.body.carla.connected
    $wedgedUsable = $w2.body.carla.shared_client.usable
    if ($wedgedConnected -eq $false) { Ok "D3 while world unreadable: carla.connected=false (probe took $($w1.ms) ms)" }
    else { Fail "D3 while world unreadable: carla.connected still $wedgedConnected" }
    if ($wedgedUsable -eq $false) { Ok "D3 while world unreadable: shared_client.usable=false error=$($w2.body.carla.shared_client.error)" }
    else { Fail "D3 while world unreadable: shared_client.usable=$wedgedUsable" }
    [void][Win32.Nt]::NtResumeProcess($ep.Handle)
    Note "resumed editor"
    Start-Sleep -Seconds 4
    $after = Get-Json '/health?force=1' 40
    Save-Json '09-d3-after-resume.json' $after.body
    if ($after.body.carla.connected -eq $true) { Ok "D3 after resume: probe answered again (connected=true)" }
    else { Note "D3 after resume: connected=$($after.body.carla.connected) (a stall may need a rebuild)" }

    # the recovery itself: a preview must rebuild the client and load
    $rec = Post-Json '/sessions/preview_map' @{ map = $MapA }
    Note "D3 recovery: preview $MapA -> HTTP $($rec.status) ms=$($rec.ms) state=$($rec.body.state)"
    $s = Wait-PreviewState $LoadTimeoutS 'D3-recovery'
    Save-Json '10-d3-recovery.json' $s
    if ($s -and "$($s.state)" -eq 'preview') { Ok "D3 recovery: rebuilt client loaded $MapA in $($s._elapsed_s) s" }
    else { Fail "D3 recovery: state=$($s.state) error=$($s.error)" }

    # ---- 9. D2: assertion check ------------------------------------------
    $logText = if (Test-Path $logPath) { Get-Content $logPath -Raw } else { '' }
    $assertLines = ($logText -split "`r?`n") | Select-String -Pattern 'HttpConnectionPool crashed|InheritedContext\.cpp|Assertion failed' -SimpleMatch:$false
    if ($assertLines) { Fail "editor log has an assertion: $($assertLines -join ' || ')" }
    else { Ok "D2: no HttpConnectionPool/InheritedContext assertion in $logPath" }
    $alive = $null -ne (Get-Process -Id $script:editorPid -ErrorAction SilentlyContinue)
    Note "editor alive at the end: $alive"
    if (-not $alive) { Fail "editor exited during the run" }
} catch {
    Fail "exception: $($_.Exception.Message)"
} finally {
    if ($script:editorPid -and (Get-Process -Id $script:editorPid -ErrorAction SilentlyContinue)) {
        try { Stop-Process -Id $script:editorPid -Force -ErrorAction Stop; Note "stopped editor $($script:editorPid)" } catch { }
    }
    Start-Sleep -Seconds 2
    Stop-PortOwners
    Start-Sleep -Milliseconds 800
    $busy = @()
    foreach ($port in $runPorts) {
        if (Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue) { $busy += $port }
    }
    if ($busy.Count -eq 0) { Note 'ports 2000/2001/2002/8765 are free' } else { Fail "ports still listening: $($busy -join ',')" }
    Note "failures: $($script:failures)"
    $out = Join-Path $OutDir "verify-$stamp.txt"
    $script:results | Set-Content -Path $out -Encoding utf8
    Note "wrote $out"
    exit ([int]($script:failures -gt 0))
}
