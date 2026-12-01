# Burst-capture the panel and record machine timestamps for every frame.
# Prints: idx,tStart,tEnd,file   and writes the same rows to <OutDir>\<Tag>-timeline.csv
# Usage: powershell -NoProfile -File burst.ps1 -OutDir <dir> -Tag b1 -Count 12 [-IntervalMs 0] [-Duration 20]
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$OutDir,
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$Count = 12,
    [int]$IntervalMs = 0,
    [double]$Duration = 0,
    [switch]$Quiet
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$csv = Join-Path $OutDir ("{0}-timeline.csv" -f $Tag)
"idx,tStart,tEnd,file" | Set-Content -Path $csv
$sw = [Diagnostics.Stopwatch]::StartNew()
$i = 0
while ($true) {
    if ($Duration -gt 0 -and $sw.Elapsed.TotalSeconds -ge $Duration) { break }
    if ($Duration -le 0 -and $i -ge $Count) { break }
    $i++
    $t0 = $sw.Elapsed.TotalSeconds
    $file = Join-Path $OutDir ("{0}-{1:D2}-t{2:N2}s.png" -f $Tag, $i, $t0)
    $null = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') -Out $file 2>&1
    $t1 = $sw.Elapsed.TotalSeconds
    ("{0},{1:N3},{2:N3},{3}" -f $i, $t0, $t1, (Split-Path -Leaf $file)) | Add-Content -Path $csv
    if (-not $Quiet) { Write-Host ("frame {0}  t={1:N2}..{2:N2} s  {3}" -f $i, $t0, $t1, (Split-Path -Leaf $file)) }
    if ($IntervalMs -gt 0) { Start-Sleep -Milliseconds $IntervalMs }
}
