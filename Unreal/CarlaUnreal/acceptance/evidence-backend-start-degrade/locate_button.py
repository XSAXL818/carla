"""Locate the offline card's buttons by colour so the click lands on them exactly.

The primary button is filled with the panel's accent teal; the ghost button is a
dark outline. Print the bounding box of the accent colour inside the card area.
"""
import sys

from PIL import Image

path = sys.argv[1] if len(sys.argv) > 1 else r"C:\Temp\accept-start-degrade\panel-08-pending.png"
box = (540, 360, 740, 450)
img = Image.open(path).convert("RGB")
crop = img.crop(box)

# collect the accent colour: the most common strongly-cyan pixel
from collections import Counter

counts = Counter(crop.getdata())
teal = [c for c, n in counts.most_common(60) if c[1] > 120 and c[1] - c[0] > 40 and c[2] > 100 and c[2] < c[1] + 60]
print("candidate accent colours:", teal[:6])

if teal:
    target = teal[0]
    xs, ys = [], []
    for x in range(crop.width):
        for y in range(crop.height):
            r, g, b = crop.getpixel((x, y))
            if abs(r - target[0]) <= 12 and abs(g - target[1]) <= 12 and abs(b - target[2]) <= 12:
                xs.append(x + box[0])
                ys.append(y + box[1])
    print("accent bbox in image coords:", min(xs), min(ys), max(xs), max(ys))
    cx = (min(xs) + max(xs)) // 2
    cy = (min(ys) + max(ys)) // 2
    print("center image:", cx, cy)
    print("center client (image - (8,31)):", cx - 8, cy - 31)
    print("center client (image - (12,39)):", cx - 12, cy - 39)

# also report the ghost button: darker grey region right of the accent button
ghost = [c for c, n in counts.most_common(80) if 30 < c[0] < 70 and abs(c[0] - c[1]) < 12 and abs(c[1] - c[2]) < 12]
print("candidate ghost colours:", ghost[:6])
if ghost:
    target = ghost[0]
    xs, ys = [], []
    for x in range(crop.width):
        for y in range(crop.height):
            if crop.getpixel((x, y)) == target:
                xs.append(x + box[0])
                ys.append(y + box[1])
    print("ghost bbox:", min(xs), min(ys), max(xs), max(ys))
    print("ghost center image:", (min(xs) + max(xs)) // 2, (min(ys) + max(ys)) // 2)
