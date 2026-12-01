"""Crop the two interesting regions out of each probe capture and stack them so one
look at the montage says whether a click changed anything."""
import os
from PIL import Image, ImageDraw

out = r"C:\Temp\accept-start-degrade"
shots = ["probe-e1-offline.png", "probe-e2-weather.png", "probe-e3-retry.png", "probe-e4-start.png"]
regions = {
    "weather": (880, 180, 1030, 310),
    "card": (555, 300, 720, 440),
}
tiles = []
for shot in shots:
    img = Image.open(os.path.join(out, shot)).convert("RGB")
    for name, box in regions.items():
        crop = img.crop(box)
        label = f"{shot.replace('probe-', '').replace('.png', '')} / {name} {box}"
        canvas = Image.new("RGB", (crop.width + 8, crop.height + 26), (20, 20, 20))
        canvas.paste(crop, (4, 22))
        ImageDraw.Draw(canvas).text((4, 4), label, fill=(255, 230, 120))
        tiles.append(canvas)

width = max(t.width for t in tiles)
height = sum(t.height for t in tiles)
montage = Image.new("RGB", (width, height), (0, 0, 0))
y = 0
for t in tiles:
    montage.paste(t, (0, y))
    y += t.height
montage.save(os.path.join(out, "probe-montage.png"))
print("saved probe-montage.png", montage.size)
