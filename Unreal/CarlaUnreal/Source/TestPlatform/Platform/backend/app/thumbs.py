"""Rasterised map thumbnails for the native (Slate) UI.

Slate cannot draw SVG, so the map cards get a small PNG rendered here from the
same OpenDRIVE geometry the SVG previews use. Cached on disk like the SVGs.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import logging
import sys
from pathlib import Path

from PIL import Image, ImageDraw

from . import catalog, paths, preview as preview_mod

LOGGER = logging.getLogger(__name__)

# Palette.  The plate is deliberately darker than the Slate card behind it
# (ColCard is about sRGB 66,74,82 in STestPlatformUI.cpp) so the thumbnail reads
# as an inset; that leaves the road ink to carry the shape on its own, which is
# why it is a mid grey-blue and not a near-black: L* 4.4 -> 47.7 is a 43.3 step
# (WCAG 3.92:1, above the 3:1 inline graphics need).  The old (47, 68, 83) was
# only 1.89:1 against the plate and turned into one dark smear at 272x84.
BG = (10, 16, 21)
ROAD = (92, 116, 136)
# Same cyan the 3D route overlay uses (session_runner.ROUTE_COLOR_RGB), so the
# card and the viewport agree.  The old amber collided with the road paint the
# 3D side had to move away from.
ROUTE = (0, 235, 255)
START = (34, 211, 166)   # the UI accent colour
END = (255, 180, 84)     # warm dot, so the destination still pops off the cyan
# Drawn widths in final pixels.  At 1 px a diagonal road breaks up into single
# scattered pixels: Town10HD went from 46 broken fragments at 1 px to 16 at 2 px.
ROAD_WIDTH = 2.0
ROUTE_WIDTH = 2.5
# PIL does not antialias; draw at 2x and let LANCZOS filter it down.
SUPERSAMPLE = 2

# Colours and widths are part of the cached bytes, so they belong in the key --
# otherwise a palette change keeps serving yesterday's PNGs.
def _palette_sig() -> str:
    return hashlib.sha1(
        repr((BG, ROAD, ROUTE, START, END, ROAD_WIDTH, ROUTE_WIDTH,
              SUPERSAMPLE)).encode()
    ).hexdigest()[:8]


def _thumb_cache_path(map_name: str, preset_id: str | None, width: int,
                      height: int) -> Path:
    key = hashlib.sha1(
        f"{map_name}|{preset_id or '-'}|{width}x{height}|{_palette_sig()}".encode()
    ).hexdigest()[:12]
    return paths.PREVIEW_CACHE / f"{map_name}-thumb-{key}.png"


def thumb_png(map_name: str, width: int = 208, height: int = 96,
              preset_id: str | None = None) -> bytes:
    cached = _thumb_cache_path(map_name, preset_id, width, height)
    if cached.is_file():
        return cached.read_bytes()

    roads = preview_mod.roads_for(map_name)
    points = [p for parts in roads.values() for _s, pts in parts for p in pts]
    if not points:
        raise ValueError(f"no geometry for {map_name}")

    preset = None
    if preset_id:
        data = catalog.routes_for(map_name)
        if data:
            preset = next((p for p in data.get("presets", [])
                           if p["id"] == preset_id), None)

    # route geometry in the same metres the roads use
    route_parts: list[list[tuple[float, float]]] = []
    if preset:
        try:
            route_parts = [preview_mod.route_polyline(roads, preset)]
        except Exception as exc:  # noqa: BLE001  (a bad preset must not break the card)
            # Keep the card usable, but leave a trace: this used to swallow an
            # AttributeError (preview_mod.renderer does not exist) and every
            # thumbnail silently shipped without a route.
            LOGGER.warning("%s: route overlay skipped (%s: %s)",
                           map_name, type(exc).__name__, exc)
            route_parts = []

    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    min_x, max_x, min_y, max_y = min(xs), max(xs), min(ys), max(ys)
    span_x = max(1e-3, max_x - min_x)
    span_y = max(1e-3, max_y - min_y)

    # Everything below works in supersampled pixels, then one LANCZOS pass
    # brings it back to the requested size.
    ss = max(1, int(SUPERSAMPLE))
    width_px, height_px = width * ss, height * ss

    pad = max(4, min(width, height) // 16) * ss
    scale = min((width_px - 2 * pad) / span_x, (height_px - 2 * pad) / span_y)
    off_x = (width_px - span_x * scale) / 2.0
    off_y = (height_px - span_y * scale) / 2.0

    def to_px(point: tuple[float, float]) -> tuple[float, float]:
        # OpenDRIVE Y grows north, image Y grows down: flip it
        return (off_x + (point[0] - min_x) * scale,
                height_px - (off_y + (point[1] - min_y) * scale))

    image = Image.new("RGB", (width_px, height_px), BG)
    draw = ImageDraw.Draw(image)

    road_width = max(1, round(ROAD_WIDTH * ss))
    for _road_id, parts in roads.items():
        for _s0, pts in parts:
            if len(pts) < 2:
                continue
            draw.line([to_px(p) for p in pts], fill=ROAD, width=road_width,
                      joint="curve")

    if route_parts:
        route_width = max(1, round(ROUTE_WIDTH * ss))
        for pts in route_parts:
            if len(pts) < 2:
                continue
            draw.line([to_px(p) for p in pts], fill=ROUTE, width=route_width,
                      joint="curve")
        start = to_px(route_parts[0][0])
        r1 = 3 * ss
        draw.ellipse([start[0] - r1, start[1] - r1, start[0] + r1, start[1] + r1],
                     outline=START, width=max(1, round(2 * ss)))
        end = to_px(route_parts[-1][-1])
        r2 = 2 * ss
        draw.ellipse([end[0] - r2, end[1] - r2, end[0] + r2, end[1] + r2], fill=END)

    if ss > 1:
        image = image.resize((width, height), Image.LANCZOS)

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    payload = buffer.getvalue()
    cached.write_bytes(payload)
    return payload


def vehicle_png(vehicle_id: str, cls: str, width: int = 132, height: int = 64) -> bytes:
    """Real in-simulator render when available, otherwise simple placeholder art.

    The renders come from ``tools/render_vehicle_thumbs.py`` (an RGB camera sensor
    in the live world) and live in ``backend/data/vehicle_thumbs/<id>.png``.
    """
    rendered = paths.DATA_DIR / "vehicle_thumbs" / f"{vehicle_id}.png"
    if rendered.is_file():
        return rendered.read_bytes()

    key = hashlib.sha1(f"{vehicle_id}|{cls}|{width}x{height}".encode()).hexdigest()[:12]
    cached = paths.PREVIEW_CACHE / f"{vehicle_id.replace('/', '_')}-{key}.png"
    if cached.is_file():
        return cached.read_bytes()

    tint = {
        "轿车": (32, 90, 120),
        "跑车": (120, 60, 90),
        "SUV": (60, 110, 80),
        "卡车": (110, 90, 50),
        "摩托车": (90, 70, 110),
        "自行车": (70, 100, 110),
    }.get(cls, (60, 70, 85))

    image = Image.new("RGB", (width, height), (18, 26, 33))
    draw = ImageDraw.Draw(image)
    # a very schematic car silhouette: body + cabin + two wheels
    body_top = int(height * 0.45)
    body_bottom = int(height * 0.75)
    draw.rounded_rectangle([10, body_top, width - 10, body_bottom], radius=6, fill=tint)
    draw.rounded_rectangle([int(width * 0.28), int(height * 0.26),
                            int(width * 0.72), body_top + 2], radius=5,
                           fill=tuple(min(255, c + 28) for c in tint))
    for cx in (int(width * 0.28), int(width * 0.72)):
        r = int(height * 0.13)
        draw.ellipse([cx - r, body_bottom - r, cx + r, body_bottom + r], fill=(28, 34, 40))

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    payload = buffer.getvalue()
    cached.write_bytes(payload)
    return payload


# --------------------------------------------------------------------------- #
# regeneration entry point
# --------------------------------------------------------------------------- #
# 272x84 is what the Slate map card asks for (STestPlatformUI.cpp, /maps/{m}/
# thumb.png?w=272&h=84&preset=...); 208x96 is this module's own default, which
# the JSON API serves when no size is given.
PANEL_SIZE = (272, 84)
API_SIZE = (208, 96)


def index_maps() -> dict[str, str | None]:
    """Map name -> first preset id, for every map in ``data/routes/index.json``.

    The panel only lists ``paths.ALLOWED_MAPS``, but a thumbnail is worth having
    for every map the backend knows a route for: enabling a map is then a
    one-line change with the art already in place.
    """
    index_file = paths.DATA_DIR / "routes" / "index.json"
    data = json.loads(index_file.read_text(encoding="utf-8"))
    out: dict[str, str | None] = {}
    for name, info in (data.get("maps") or {}).items():
        presets = (info or {}).get("presets") or []
        out[name] = presets[0]["id"] if presets else None
    return out


def purge_cache(keep: set[Path] | None = None) -> int:
    """Delete cached thumbnail PNGs, except the ones in ``keep``."""
    removed = 0
    for stale in sorted(paths.PREVIEW_CACHE.glob("*-thumb-*.png")):
        if keep is not None and stale in keep:
            continue
        stale.unlink()
        removed += 1
    return removed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python -m app.thumbs",
        description="Regenerate the cached map thumbnails from the OpenDRIVE files.",
    )
    parser.add_argument("--maps", nargs="*", default=None,
                        help="map names (default: every map in data/routes/index.json)")
    parser.add_argument("--purge", action="store_true",
                        help="drop every other cached *-thumb-*.png afterwards")
    args = parser.parse_args(argv)
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")

    first_presets = index_maps()
    wanted = args.maps or list(first_presets)
    unknown = [m for m in wanted if m not in first_presets]
    if unknown:
        print(f"not in data/routes/index.json: {', '.join(unknown)}", file=sys.stderr)

    written: list[Path] = []
    failures: list[tuple[str, str]] = []
    for map_name in wanted:
        preset_id = first_presets.get(map_name)
        for size in (PANEL_SIZE, API_SIZE):
            for pid in (preset_id, None):
                try:
                    thumb_png(map_name, size[0], size[1], pid)
                except Exception as exc:  # noqa: BLE001
                    failures.append((map_name, f"{type(exc).__name__}: {exc}"))
                    continue
                written.append(_thumb_cache_path(map_name, pid, *size))
        print(f"{map_name:12s} ok ({len(written)} files so far)")

    if args.purge:
        removed = purge_cache(keep=set(written))
        print(f"purged {removed} stale thumbnail(s)")

    print(f"wrote {len(written)} thumbnail(s) into {paths.PREVIEW_CACHE}")
    for path in written:
        print(f"  {path.name}  {path.stat().st_size} B")
    for map_name, err in failures:
        print(f"FAILED {map_name}: {err}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

