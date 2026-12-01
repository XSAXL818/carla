# Reverse case 2: the backend is alive but answers in 30 s.
# The panel must keep saying "正在启动后端…" and must never say "后端进程已退出".
# Then the fake is killed, to prove the same panel does say "已退出" when it is
# really gone -- so the difference is the panel's judgement, not a frozen string.
[CmdletBinding()]
param(
    [string]$AbsLog = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\editor.log',
    [string]$OutDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\b2r2-slow',
    [int]$Port = 8765,
    [double]$Delay = 30.0,
    [int]$WatchSeconds = 45,
    [switch]$KeepFake
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$py = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
New-Item -ItemType Directory -Force $OutDir | Out-Null

function Get-ListenerPid([int]$p) {
    (Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue | Select-Object -First 1).OwningProcess
}

# 1. the real backend goes away, the fake takes the port in the same breath
$real = Get-ListenerPid $Port
if ($real) {
    $proc = Get-CimInstance Win32_Process -Filter "ProcessId = $real"
    Write-Host ("t=0.000 s taskkill /PID {0} /T /F  ({1} | {2})" -f $real, $proc.Name, $proc.CommandLine)
    taskkill /PID $real /T /F | Out-String | Write-Host
}
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$fake = Start-Process -FilePath $py -ArgumentList @((Join-Path $here 'slow_backend.py'), $Delay, $Port) `
    -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput (Join-Path $OutDir 'slow-backend.out.log') `
    -RedirectStandardError (Join-Path $OutDir 'slow-backend.err.log')
for ($i = 0; $i -lt 50 -and -not (Get-ListenerPid $Port); $i++) { Start-Sleep -Milliseconds 100 }
Write-Host ("t={0:N3} s fake backend pid {1} listening on {2}" -f $sw.Elapsed.TotalSeconds, $fake.Id, $Port)

$offset = (Get-Item -LiteralPath $AbsLog).Length
$capture = Join-Path $here 'capture_panel.ps1'
$shots = @(5, 12, 20, 30, 40) | Where-Object { $_ -le $WatchSeconds }
$markers = [ordered]@{
    'panel: gate opened'    = 'backend gate: opened'
    'panel: gate released'  = 'backend gate: released'
    'panel: nothing listen' = 'nothing is listening'
    'panel: tick liveness'  = 'tick liveness:'
}
$seen = [ordered]@{}
$nextShot = 0
$deadline = (Get-Date).AddSeconds($WatchSeconds)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 100
    $t = $sw.Elapsed.TotalSeconds
    if ($nextShot -lt $shots.Count -and $t -ge $shots[$nextShot]) {
        $name = '{0:D2}-t{1:0}s-slow.png' -f ($nextShot + 1), $t
        & powershell -NoProfile -ExecutionPolicy Bypass -File $capture -Out (Join-Path $OutDir $name) 2>&1 |
            Select-String -Pattern 'captured|error' | ForEach-Object { Write-Host ("t={0,7:N2} s  {1}" -f $t, $_.Line.Trim()) }
        $nextShot++
    }
    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($offset, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $offset = $stream.Position
    } finally { $stream.Dispose() }
    foreach ($line in ($text -split "`r?`n")) {
        if ($line -eq '') { continue }
        foreach ($name in @($markers.Keys)) {
            if (-not $seen.Contains($name) -and $line.Contains($markers[$name])) {
                $seen[$name] = $t
                Write-Host ("t={0,7:N2} s  [{1}] {2}" -f $t, $name, $line.Trim())
            }
        }
    }
}

Write-Host ''
Write-Host '--- slow phase summary (seconds from the kill) ---'
foreach ($name in @($markers.Keys)) {
    $value = if ($seen.Contains($name)) { '{0:N2} s' -f $seen[$name] } else { 'not seen' }
    Write-Host ("{0,-22} {1}" -f $name, $value)
}
$pythons = Get-CimInstance Win32_Process -Filter "Name = 'python.exe'" |
    Select-Object ProcessId, CommandLine
Write-Host '--- python processes ---'
$pythons | ForEach-Object { Write-Host ("  {0}  {1}" -f $_.ProcessId, $_.CommandLine) }

if ($KeepFake) { Write-Host "fake backend left running: pid $($fake.Id)"; return }

# 2. now take the fake away: the same panel must conclude "已退出"
$off2 = (Get-Item -LiteralPath $AbsLog).Length
$t2 = [System.Diagnostics.Stopwatch]::StartNew()
Write-Host ("t=0.000 s (phase 2) taskkill /PID {0} /T /F  (slow backend)" -f $fake.Id)
taskkill /PID $fake.Id /T /F | Out-String | Write-Host
$gone = $null
while ($t2.Elapsed.TotalSeconds -lt 15) {
    Start-Sleep -Milliseconds 100
    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($off2, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $off2 = $stream.Position
    } finally { $stream.Dispose() }
    if (-not $gone -and $text -match 'nothing is listening') {
        $gone = $t2.Elapsed.TotalSeconds
        Write-Host ("t={0,7:N2} s  [panel: nothing listen] {1}" -f $gone,
            (($text -split "`r?`n") | Where-Object { $_ -match 'nothing is listening' } | Select-Object -First 1).Trim())
    }
    if ($gone -and $t2.Elapsed.TotalSeconds -gt ($gone + 2)) { break }
}
& powershell -NoProfile -ExecutionPolicy Bypass -File $capture -Out (Join-Path $OutDir '99-after-fake-killed.png') 2>&1 |
    Select-String -Pattern 'captured|error' | ForEach-Object { Write-Host $_.Line.Trim() }
Write-Host ("phase 2 verdict: nothing-is-listening at {0}" -f $(if ($gone) { '{0:N2} s' -f $gone } else { 'NOT SEEN within 15 s' }))
