# D2 reproducer: does the panel's own HTTP polling during a map load / backend
# outage make the editor die with
#   "Runnable thread HttpConnectionPool crashed"
#   "Assertion failed: RefCount... == 0 [InheritedContext.cpp:130]"
#
# The crash was captured once in
#   acceptance\2026-12-02T1515Z-readme-client\editor-2.log:1881
# The panel is what polls, so the panel does the polling here too; this script
# only creates the same conditions and watches the process:
#
#   t=0      start the editor (-game).  It starts the backend on 8765 itself
#            (TestPlatform.BackendAutoStart 1), so the first seconds are the
#            "backend not answering yet" window the crash happened in.
#   t=+10s   ask for a heavy map preview (Town10HD, 38 MB) so the game thread is
#            blocked inside a load while the poll is in flight.
#   t=+30s   kill the backend (pid of the 8765 listener) -> the panel's next
#            polls time out exactly like the evidence log.
#   t=+60s   stop watching.
#
# Exit code 0 = editor still alive and no assertion in the log, 1 = it died.
param(
    [int]$Rounds = 1,
    [string]$Map = 'Town10HD',
    [int]$WatchSeconds = 185,
    [int]$KillBackendAt = 110,
    [string]$OutDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\d2-http-pool'
)

$ErrorActionPreference = 'Stop'
$engine = 'G:\Epic\EpicApps\UE_5.8_Carla\Engine\Binaries\Win64\UnrealEditor.exe'
$project = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\CarlaUnreal.uproject'
$backend = 'http://127.0.0.1:8765'

function Get-ListenerPid([int]$Port) {
    (Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue |
        Select-Object -First 1).OwningProcess
}

function Test-Health([int]$TimeoutMs = 1500) {
    $sec = [Math]::Max(1, [int][Math]::Ceiling($TimeoutMs / 1000.0))
    try {
        $r = Invoke-WebRequest -Uri "$backend/health" -TimeoutSec $sec -UseBasicParsing
        if ($r.StatusCode -eq 200) { return $r.Content }
    } catch { }
    return $null
}

$overall = 0
for ($round = 1; $round -le $Rounds; $round++) {
    $stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssZ')
    $log = Join-Path $OutDir "editor-r$round-$stamp.log"
    $trace = Join-Path $OutDir "repro-r$round-$stamp.txt"
    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue

    $argLine = (@(
            "`"$project`"", '-game', '-windowed', '-ResX=1280', '-ResY=720', '-nosound',
            "`"-TestPlatformBackend=$backend`"",
            "`"-ABSLOG=$log`""
        ) -join ' ')

    $t0 = Get-Date
    $killAt = $KillBackendAt
    $editor = Start-Process -FilePath $engine -ArgumentList $argLine -PassThru
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("round=$round editor_pid=$($editor.Id) log=$log")
    $lines.Add("launched=$($t0.ToString('o'))")

    $killed = $false
    $previewed = $false
    $nextPreviewAt = 20
    $polls = 0; $misses = 0; $maxMs = 0
    while (((Get-Date) - $t0).TotalSeconds -lt $WatchSeconds) {
        $elapsed = ((Get-Date) - $t0).TotalSeconds
        $alive = -not $editor.HasExited
        if (-not $alive) {
            $lines.Add(("t={0:N1} EDITOR EXITED exitcode={1}" -f $elapsed, $editor.ExitCode))
            break
        }
        if (-not $previewed -and $elapsed -ge $nextPreviewAt -and $elapsed -lt ($killAt - 10)) {
            $body = @{ map = $Map } | ConvertTo-Json -Compress
            $nextPreviewAt = $elapsed + 5
            try {
                $sw = [System.Diagnostics.Stopwatch]::StartNew()
                $r = Invoke-WebRequest -Uri "$backend/sessions/preview_map" -Method Post -Body $body `
                    -ContentType 'application/json' -TimeoutSec 10 -UseBasicParsing
                $sw.Stop()
                $previewed = $true
                $lines.Add(("t={0:N1} POST /sessions/preview_map map={1} -> {2} in {3:N2}s {4}" -f `
                            $elapsed, $Map, $r.StatusCode, $sw.Elapsed.TotalSeconds, $r.Content))
            } catch {
                $lines.Add(("t={0:N1} POST /sessions/preview_map failed: {1}" -f $elapsed, $_.Exception.Message))
            }
        }
        if (-not $killed -and $elapsed -ge $killAt) {
            $killed = $true
            $pid8765 = Get-ListenerPid 8765
            $lines.Add(("t={0:N1} killing backend pid={1} (8765 listener)" -f $elapsed, $pid8765))
            if ($pid8765) { Stop-Process -Id $pid8765 -Force -ErrorAction SilentlyContinue }
        }
        # stand-in client: proves the backend is (un)reachable at this moment.
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $h = Test-Health 1500
        $sw.Stop()
        $polls++
        if (-not $h) { $misses++ }
        elseif ($sw.Elapsed.TotalMilliseconds -gt $maxMs) { $maxMs = $sw.Elapsed.TotalMilliseconds }
        Start-Sleep -Milliseconds 500
    }

    $alive = -not $editor.HasExited
    $lines.Add(("t={0:N1} editor_alive={1} health_polls={2} health_misses={3} health_max_ms={4:N0}" -f `
                ((Get-Date) - $t0).TotalSeconds, $alive, $polls, $misses, $maxMs))

    $assert = $null
    if (Test-Path $log) {
        $assert = Select-String -Path $log -Pattern 'HttpConnectionPool crashed|InheritedContext.cpp|Assertion failed' -ErrorAction SilentlyContinue
    }
    if ($assert) {
        $lines.Add("ASSERTION FOUND:")
        foreach ($a in $assert) { $lines.Add("  $($a.Line.Trim())") }
        $overall = 1
    } else {
        $lines.Add("no assertion in $log")
    }
    if ($alive) { $lines.Add("editor survived the window") } else { $overall = 1 }

    # teardown: editor first, then whatever still listens on our ports.
    if (-not $editor.HasExited) {
        Stop-Process -Id $editor.Id -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 3
    }
    foreach ($port in 2000, 2001, 2002, 8765) {
        $p = Get-ListenerPid $port
        if ($p) { $lines.Add("teardown: killing pid=$p on $port"); Stop-Process -Id $p -Force -ErrorAction SilentlyContinue }
    }
    $lines | Set-Content -LiteralPath $trace -Encoding utf8
    $lines | ForEach-Object { Write-Output $_ }
}

exit $overall

