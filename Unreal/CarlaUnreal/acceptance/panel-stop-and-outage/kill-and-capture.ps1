# Kill the backend and photograph the gate while it is up.
#
# The gate is only on screen for as long as the panel needs to notice the restart
# (about 4 s), so the capture has to be triggered by the log rather than by a
# fixed sleep: this waits for the gate-opened line, then captures immediately.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$AbsLog,
    [Parameter(Mandatory = $true)][string]$Out
)

$ErrorActionPreference = 'Stop'
$ui = Join-Path $env:TEMP 'panel-polish\tools\ui.ps1'

$pids = @(Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue |
    Select-Object -ExpandProperty OwningProcess | Sort-Object -Unique)
if ($pids.Count -eq 0) { throw 'nothing is listening on 8765' }
Write-Host ("backend listeners before kill: " + ($pids -join ', '))

$offset = (Get-Item -LiteralPath $AbsLog).Length
$stopwatch = [System.Diagnostics.Stopwatch]::StartNew()
foreach ($pidValue in $pids) { $null = & taskkill /PID $pidValue /T /F 2>&1 }
Write-Host 'killed; waiting for the gate to open'

$deadline = (Get-Date).AddSeconds(60)
$opened = $false
while ((Get-Date) -lt $deadline -and -not $opened) {
    Start-Sleep -Milliseconds 120
    $stream = [System.IO.File]::Open($AbsLog, 'Open', 'Read', 'ReadWrite')
    try {
        $null = $stream.Seek($offset, 'Begin')
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        $offset = $stream.Position
    } finally { $stream.Dispose() }
    if ($text -and $text.Contains('backend gate: opened')) { $opened = $true }
}
Write-Host ("gate opened at t={0:N2} s" -f $stopwatch.Elapsed.TotalSeconds)

& powershell -NoProfile -ExecutionPolicy Bypass -File $ui -Action cap -Out $Out -SettleMs 250 2>&1
Write-Host ("captured at t={0:N2} s -> {1}" -f $stopwatch.Elapsed.TotalSeconds, $Out)
