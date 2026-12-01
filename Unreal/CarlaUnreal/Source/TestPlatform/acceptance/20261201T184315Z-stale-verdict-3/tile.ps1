# Assemble a contact sheet: crop the same rectangle out of several frames and stack
# them vertically with the file name and the capture window printed beside each.
# Usage: powershell -NoProfile -File tile.ps1 -Out sheet.png -X 800 -Y 8 -W 340 -H 40 -Scale 3 -Files a.png,b.png
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [Parameter(Mandatory = $true)][int]$X,
    [Parameter(Mandatory = $true)][int]$Y,
    [Parameter(Mandatory = $true)][int]$W,
    [Parameter(Mandatory = $true)][int]$H,
    [double]$Scale = 3.0,
    [Parameter(Mandatory = $true)][string[]]$Files
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$cw = [int]($W * $Scale)
$ch = [int]($H * $Scale)
$labelH = 22
$sheet = New-Object System.Drawing.Bitmap($cw, (($ch + $labelH) * $Files.Count))
$g = [System.Drawing.Graphics]::FromImage($sheet)
$g.Clear([System.Drawing.Color]::FromArgb(255, 20, 20, 24))
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$font = New-Object System.Drawing.Font('Consolas', 13)
$brush = [System.Drawing.Brushes]::White
$row = 0
foreach ($f in $Files) {
    $img = [System.Drawing.Image]::FromFile((Resolve-Path -LiteralPath $f).Path)
    try {
        $src = New-Object System.Drawing.Rectangle($X, $Y, [Math]::Min($W, $img.Width - $X), [Math]::Min($H, $img.Height - $Y))
        $dst = New-Object System.Drawing.Rectangle(0, ($row * ($ch + $labelH)), $cw, $ch)
        $g.DrawImage($img, $dst, $src, [System.Drawing.GraphicsUnit]::Pixel)
    } finally { $img.Dispose() }
    $g.DrawString((Split-Path -Leaf $f), $font, $brush, 4, ($row * ($ch + $labelH) + $ch + 2))
    $row++
}
$sheet.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $sheet.Dispose()
Write-Host ("wrote {0} ({1} rows)" -f $Out, $Files.Count)
