param(
  [int]$Seconds = 45,
  [string]$Out = ""
)
$rows = @()
$end = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $end) {
  $ts = Get-Date -Format 'HH:mm:ss.fff'
  try {
    $h = curl.exe -s --max-time 3 http://127.0.0.1:8765/health 2>$null | ConvertFrom-Json
  } catch { $h = $null }
  $tick = 'n/a'
  if ($h -and $h.carla_rpc) {
    $r = $h.carla_rpc
    $tick = "tick_state=$($r.tick_state) stalled=$($r.stalled) since_tick=$($r.seconds_since_last_tick) exp=$($r.expected_tick_period) thr=$($r.tick_stall_threshold) to=$($r.total_timeouts) reason=$($r.reason)"
  }
  $sess = 'n/a'
  try {
    $s = curl.exe -s --max-time 3 http://127.0.0.1:8765/sessions/current 2>$null | ConvertFrom-Json
    $sess = "state=$($s.state) tick=$($s.tick)"
  } catch {}
  $line = "$ts | $tick | $sess"
  $rows += $line
  Write-Output $line
  Start-Sleep -Milliseconds 2000
}
if ($Out) { $rows | Set-Content -Encoding utf8 $Out }
