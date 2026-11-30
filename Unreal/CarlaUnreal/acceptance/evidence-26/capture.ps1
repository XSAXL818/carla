param([string]$Out = "shot.png")
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
# Capture the primary screen so the rendered simulator view can be inspected as
# an artifact instead of trusting the backend's own status JSON.
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
$b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$bmp = New-Object System.Drawing.Bitmap([int]$b.Width, [int]$b.Height)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose()
$bmp.Dispose()
$res = [ordered]@{ out = ($Out -replace '\\', '/'); w = $b.Width; h = $b.Height }
$res | ConvertTo-Json -Compress
