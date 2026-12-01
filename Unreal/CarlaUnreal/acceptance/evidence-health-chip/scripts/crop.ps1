param(
  [Parameter(Mandatory=$true)][string]$Png,
  [int]$X = 0, [int]$Y = 0, [int]$W = 1600, [int]$H = 60,
  [double]$Scale = 2.0,
  [Parameter(Mandatory=$true)][string]$Out
)
Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Bitmap]::FromFile($Png)
$rect = New-Object System.Drawing.Rectangle($X, $Y, $W, $H)
$crop = $src.Clone($rect, $src.PixelFormat)
$nw = [int]($W * $Scale); $nh = [int]($H * $Scale)
$dst = New-Object System.Drawing.Bitmap($nw, $nh)
$g = [System.Drawing.Graphics]::FromImage($dst)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
$g.DrawImage($crop, 0, 0, $nw, $nh)
$g.Dispose()
$dst.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$dst.Dispose(); $crop.Dispose(); $src.Dispose()
"cropped x=$X y=$Y w=$W h=$H scale=$Scale -> $Out"
