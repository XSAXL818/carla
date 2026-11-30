param(
  [Parameter(Mandatory = $true)][string]$A,
  [Parameter(Mandatory = $true)][string]$B,
  [int]$Stride = 4,
  [int]$ChangedThreshold = 8
)
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
# Pixel-level diff of two PNGs: proves the rendered simulator view is still
# producing new frames (a frozen camera would give meanDiff ~0).
Add-Type -AssemblyName System.Drawing
$ia = [System.Drawing.Bitmap]::FromFile((Resolve-Path $A))
$ib = [System.Drawing.Bitmap]::FromFile((Resolve-Path $B))
$w = [Math]::Min($ia.Width, $ib.Width)
$h = [Math]::Min($ia.Height, $ib.Height)
$n = 0
$sum = 0.0
$changed = 0
for ($y = 0; $y -lt $h; $y += $Stride) {
  for ($x = 0; $x -lt $w; $x += $Stride) {
    $pa = $ia.GetPixel($x, $y)
    $pb = $ib.GetPixel($x, $y)
    $d = [Math]::Abs($pa.R - $pb.R) + [Math]::Abs($pa.G - $pb.G) + [Math]::Abs($pa.B - $pb.B)
    $sum += $d / 3.0
    if ($d -gt (3 * $ChangedThreshold)) { $changed++ }
    $n++
  }
}
$ia.Dispose()
$ib.Dispose()
$mean = 0
if ($n -gt 0) { $mean = [Math]::Round($sum / $n, 4) }
$pct = 0
if ($n -gt 0) { $pct = [Math]::Round(100.0 * $changed / $n, 2) }
$res = [ordered]@{ a = ($A -replace '\\', '/'); b = ($B -replace '\\', '/'); w = $w; h = $h; samples = $n; meanDiff = $mean; changedPct = $pct }
$res | ConvertTo-Json -Compress

