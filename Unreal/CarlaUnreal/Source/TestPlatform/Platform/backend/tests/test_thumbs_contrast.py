"""Regression tests for the readable map thumbnail.

The panel's map cards were "a dark smear": ROAD (47, 68, 83) sat 1.89:1 away from
the BG plate (10, 16, 21), the route overlay never appeared at all (the renderer
call raised AttributeError into a bare except), and 1 px road lines broke into
single scattered pixels on diagonals.  These tests pin the four properties the
fix relies on, so a future palette or geometry tweak cannot quietly undo them:

* ROAD clears the 3:1 that inline graphics need against the plate, and is the
  lighter of the two;
* ROUTE is the same colour the 3D route overlay uses, so card and viewport agree;
* the panel-sized render really draws a route (the bug above);
* the palette is part of the cache key, so changing it cannot keep serving the
  old PNGs.

Needs Town10HD.xodr; the render test skips when the map is not installed.
Runs under stdlib unittest (pytest is not installed here):

    python -m unittest discover -s tests -v
"""
import io
import tempfile
import unittest
from pathlib import Path

from PIL import Image

from app import paths, preview, session_runner, thumbs

PANEL_W, PANEL_H = 272, 84
MAP = "Town10HD"
PRESET = "loop"


def _lin(channel: int) -> float:
    value = channel / 255.0
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def _rel_lum(rgb) -> float:
    r, g, b = (_lin(c) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def _contrast(a, b) -> float:
    la, lb = _rel_lum(a), _rel_lum(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def _near(pixel, target, tol: int) -> bool:
    return sum((int(p) - int(t)) ** 2 for p, t in zip(pixel, target)) <= tol * tol


class PaletteTest(unittest.TestCase):
    def test_road_clears_three_to_one_against_the_plate(self):
        ratio = _contrast(thumbs.BG, thumbs.ROAD)
        self.assertGreaterEqual(
            ratio, 3.0,
            f"ROAD {thumbs.ROAD} is only {ratio:.2f}:1 against BG {thumbs.BG}; "
            "inline graphics need 3:1 to stay readable at 272x84",
        )
        self.assertGreater(
            _rel_lum(thumbs.ROAD), _rel_lum(thumbs.BG),
            "the roads must be lighter than the plate, not darker",
        )

    def test_route_matches_the_3d_overlay_colour(self):
        self.assertEqual(
            tuple(thumbs.ROUTE), tuple(session_runner.ROUTE_COLOR_RGB),
            "the card's route line and the 3D route overlay must be the same colour",
        )

    def test_palette_is_part_of_the_cache_key(self):
        before = thumbs._thumb_cache_path(MAP, PRESET, PANEL_W, PANEL_H).name
        original = thumbs.ROAD
        try:
            thumbs.ROAD = (120, 140, 160)
            after = thumbs._thumb_cache_path(MAP, PRESET, PANEL_W, PANEL_H).name
        finally:
            thumbs.ROAD = original
        self.assertNotEqual(
            before, after,
            "the cache key must change with the palette, or an old PNG keeps "
            "being served after a colour change",
        )


@unittest.skipUnless(preview.xodr_path(MAP) is not None,
                     f"{MAP}.xodr is not installed")
class PanelThumbnailTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._cache = tempfile.TemporaryDirectory()
        cls._original_cache = paths.PREVIEW_CACHE
        paths.PREVIEW_CACHE = Path(cls._cache.name)
        payload = thumbs.thumb_png(MAP, PANEL_W, PANEL_H, PRESET)
        cls.image = Image.open(io.BytesIO(payload)).convert("RGB")

    @classmethod
    def tearDownClass(cls):
        paths.PREVIEW_CACHE = cls._original_cache
        cls._cache.cleanup()

    def test_size_is_the_one_the_card_asks_for(self):
        self.assertEqual(self.image.size, (PANEL_W, PANEL_H))

    def test_route_overlay_is_drawn(self):
        pixels = self.image.getdata()
        route = sum(1 for p in pixels if _near(p, thumbs.ROUTE, 60))
        # a 2.5 px route across a 272x84 card is a few hundred pixels; the two
        # endpoint markers alone would be under 60.
        self.assertGreater(
            route, 120,
            f"only {route} route-coloured pixels: the route overlay is missing "
            "again (thumbs used to call a non-existent preview.renderer)",
        )

    def test_road_ink_is_thick_enough_to_see(self):
        pixels = list(self.image.getdata())
        total = len(pixels)
        road = sum(1 for p in pixels if _near(p, thumbs.ROAD, 24)
                   and not _near(p, thumbs.ROUTE, 40))
        share = 100.0 * road / total
        self.assertGreaterEqual(
            share, 3.0,
            f"only {share:.2f}% of the card is road ink; at 1 px lines and the "
            "old palette this map covered 4.05% and still read as a smear",
        )
        plate = sum(1 for p in pixels if _near(p, thumbs.BG, 6))
        self.assertGreater(
            plate, total * 0.5,
            "most of the card should still be plate, not ink",
        )


if __name__ == "__main__":
    unittest.main()
