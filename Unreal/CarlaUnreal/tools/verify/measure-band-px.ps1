#requires -Version 7.0
<#
  Measure the drawn racing band's width in pixels in a capture.

  The band is a cyan tint over asphalt; it is detected as "blue channel exceeds
  red channel by more than a threshold", which survives the material's feathered
  edge (a hard threshold clips it and under-reports). Several thresholds are
  reported so the clipped and the feathered reading are both visible; the
  middle one (d>6) is the number quoted in the acceptance report.

  usage:
    pwsh -NoProfile -File measure-band-px.ps1 -Image shot.png -X 820,860,900 -Y0 150 -Y1 300
#>
param(
  [Parameter(Mandatory)][string]$Image,
  [Parameter(Mandatory)][string]$X,   # "820,860,900" (a string: int[] binding mangles it)
  [Parameter(Mandatory)][int]$Y0,
  [Parameter(Mandatory)][int]$Y1,
  [string]$Python = 'C:\SoftWare\MiniConda\envs\chat_carla\python.exe'
)

$code = @'
import sys
from PIL import Image
path, y0, y1 = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
xs = [int(v) for v in sys.argv[4].split(",")]
im = Image.open(path).convert("RGB")
print(f"IMAGE {path} {im.size[0]}x{im.size[1]}")
for x in xs:
    for thr in (2, 4, 6, 10):
        ys = [y for y in range(y0, y1) if (lambda c: c[2] - c[0])(im.getpixel((x, y))) > thr]
        if ys:
            print(f"x={x} thr={thr} y=[{min(ys)},{max(ys)}] px={max(ys)-min(ys)+1}")
        else:
            print(f"x={x} thr={thr} px=0")
'@

$tmp = [System.IO.Path]::GetTempFileName() + '.py'
Set-Content -LiteralPath $tmp -Value $code -Encoding utf8
try {
  & $Python $tmp $Image $Y0 $Y1 $X
} finally {
  Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue
}
