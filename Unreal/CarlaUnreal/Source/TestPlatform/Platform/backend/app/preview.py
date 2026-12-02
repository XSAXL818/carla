"""Vector map previews rendered from OpenDRIVE, cached on disk.

The preview needs no running CARLA server: the .xodr shipped next to the maps
already carries every road's planView geometry.  The renderer is the offline
tool in `tools/render_map_preview.py`, imported here so the CLI and the API
produce byte-identical output.
"""
from __future__ import annotations

import hashlib
import sys
import threading
from pathlib import Path

from . import paths

if str(paths.TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(paths.TOOLS_DIR))

_renderer = None


def _render():
    """Import the offline renderer on first use, not at module import.

    ``preview.py`` is imported by ``app.main`` while the API is coming up; a
    missing ``tools/render_map_preview.py`` used to abort that import with a
    bare ModuleNotFoundError before the startup preflight could explain it.
    Importing here lets ``app.preflight.check_tools()`` report the real
    problem, and still names the file if something calls the renderer without
    the preflight having run (tests, direct imports).
    """
    global _renderer
    if _renderer is None:
        try:
            import render_map_preview as renderer  # noqa: PLC0415
        except ImportError as exc:
            raise RuntimeError(
                f"缺少地图预览渲染模块：{paths.TOOLS_DIR / 'render_map_preview.py'} "
                f"（{exc}）；运行 tools\\setup.ps1 或从完整仓库恢复该文件"
            ) from exc
        _renderer = renderer
    return _renderer


_roads_lock = threading.Lock()
_roads_cache: dict[str, dict] = {}


def xodr_path(map_name: str) -> Path | None:
    """Locate <Maps>/.../<map>.xodr, ignoring the *_Opt.xodr variants."""
    if not paths.MAPS_DIR.is_dir():
        return None
    direct = paths.MAPS_DIR / "OpenDrive" / f"{map_name}.xodr"
    if direct.is_file():
        return direct
    for candidate in paths.MAPS_DIR.rglob(f"{map_name}.xodr"):
        return candidate
    return None


def roads_for(map_name: str) -> dict:
    with _roads_lock:
        cached = _roads_cache.get(map_name)
        if cached is not None:
            return cached
    path = xodr_path(map_name)
    if path is None:
        raise FileNotFoundError(f"OpenDRIVE for {map_name} not found under {paths.MAPS_DIR}")
    roads = _render().parse_roads(str(path), step=1.5)
    with _roads_lock:
        _roads_cache[map_name] = roads
    return roads


def route_polyline(roads: dict, preset: dict) -> list[tuple[float, float]]:
    """World-space centre line for a preset, in the same metres as ``roads``.

    ``roads_for`` returns planView geometry keyed by road; turning a preset's
    waypoints into one continuous polyline is the offline renderer's job, and
    the PNG thumbnails need exactly that so a card's route overlay lines up with
    its road network.  Thin wrapper so callers do not reach into ``_render()``
    (``thumbs.py`` used to call a non-existent ``preview.renderer`` and silently
    drew no route at all).
    """
    return _render().route_polyline(roads, preset["waypoints"])


def preview_svg(
    map_name: str,
    preset: dict | None = None,
    focus: tuple[float, float] | None = None,
    half_size: float | None = None,
    width: int = 900,
    height: int = 520,
    routes_only: bool = False,
) -> str:
    """Return the SVG for a map (optionally cropped, route-only or with overlay)."""
    roads = roads_for(map_name)
    key = hashlib.sha1(
        "|".join(
            [
                map_name,
                preset["id"] if preset else "-",
                f"{focus[0]:.1f},{focus[1]:.1f}" if focus else "-",
                f"{half_size:.1f}" if half_size else "-",
                f"{width}x{height}",
                "routes" if routes_only else "full",
            ]
        ).encode()
    ).hexdigest()[:12]
    cached = paths.PREVIEW_CACHE / f"{map_name}-{key}.svg"
    if cached.is_file():
        return cached.read_text(encoding="utf-8")

    svg = _render().build_svg(
        roads,
        preset,
        width=width,
        height=height,
        focus=focus,
        half_size=half_size,
        routes_only=routes_only,
    )
    cached.write_text(svg, encoding="utf-8")
    return svg


def clear_memory_cache() -> None:
    with _roads_lock:
        _roads_cache.clear()
