"""Count overlay-coloured pixels, to make "obvious" measurable.

The overlay colour is the backend's ROUTE_COLOR_RGB. A visible line covers
thousands of pixels at 1600x900; a sub-pixel line covers a few hundred at most
and usually zero, because a sub-pixel quad lands between samples. So the count
is the cheapest honest test of "you can see it", independent of my judgement.

Colour tolerance is generous on purpose: the line is blended (DrawTranslucentLine)
over whatever is behind it and the scene has its own lighting, so an exact match
would undercount badly.
"""
from __future__ import annotations

import sys

from PIL import Image

# Keep in sync with session_runner.ROUTE_COLOR_RGB.
TARGET = (255, 40, 210)
# A magenta test: red and blue clearly above green. Stated as a predicate rather
# than a distance because blending toward grey keeps the hue but moves all three
# channels, so a fixed radius would miss the dimmer, farther parts of the line.
MIN_RB = 90
MIN_RB_OVER_G = 45


def count(path):
    img = Image.open(path).convert("RGB")
    w, h = img.size
    px = img.load()
    hits = 0
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            if r >= MIN_RB and b >= MIN_RB and (r - g) >= MIN_RB_OVER_G and (b - g) >= MIN_RB_OVER_G:
                hits += 1
    return hits, w * h


def main():
    bad = False
    for path in sys.argv[1:]:
        hits, total = count(path)
        pct = 100.0 * hits / total
        # Frames that should show no line are the negative controls: the route
        # hidden via the toggle. Named "-off" or "-hidden" by the capture scripts.
        low = path.lower()
        hidden = ("-off" in low) or ("hidden" in low)
        verdict = ("PASS" if hits < 500 else "FAIL") if hidden else \
                  ("PASS" if hits >= 2000 else "FAIL")
        if verdict == "FAIL":
            bad = True
        print(f"{path:<28} magenta px {hits:>8}  ({pct:6.3f} % of frame)  "
              f"{'expected near zero' if hidden else 'expected thousands':<20} {verdict}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
