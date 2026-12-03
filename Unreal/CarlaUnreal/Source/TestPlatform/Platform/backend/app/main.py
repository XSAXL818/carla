"""FastAPI entry point: read-only catalog + vector previews.

Phase 1 endpoints (no simulation):
    GET /health
    GET /maps                       maps the picker offers + their route presets (4 each)
    GET /maps/{map}/routes          full preset list incl. (road_id, lane_id, s)
    GET /maps/{map}/preview.svg     real road network (+ optional route overlay)
    GET /vehicles
    GET /weather
    GET /traffic
    GET /algorithms
    GET /config/schema

Every map-scoped path parameter (`/maps/{map}/*`) goes through
session_runner.resolve_map_id, so only the maps in paths.ALLOWED_MAPS answer 200;
the panel's picker and the API cannot disagree about which maps exist.

The session lifecycle (POST /sessions, /start, /stop, metrics, exports) is served
by sessions_api.py, whose router this module includes. There is no websocket -
progress is polled via GET /sessions/current.
"""
from __future__ import annotations

import math

from fastapi import FastAPI, HTTPException, Query, Request, Response
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import JSONResponse
from fastapi.staticfiles import StaticFiles

from . import carla_bridge, catalog, paths, preflight, preview, session_runner, thumbs
from . import sessions_api
from .session_runner import SessionError, resolve_map_id

app = FastAPI(
    title="CARLA 测试平台后端",
    version="0.1.0",
    description="配置界面与仿真会话的后端；配置类接口在模拟器未启动时也可用。",
)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],  # permissive for local dev tools (Swagger UI, direct browser hits)
    allow_methods=["*"],
    allow_headers=["*"],
)


@app.on_event("startup")
def startup_checks_and_unfreeze() -> None:
    """Fail with a readable message before serving, then reset a stale world.

    ``run.py`` already runs the preflight before importing this module; calling
    it again here covers ``uvicorn app.main:app`` and is a no-op when the first
    call connected. A missing ``tools/`` module or an incompatible carla client
    raises here, so uvicorn reports the reason instead of the app serving with a
    broken preview / dead simulator link.

    A crashed backend can leave the world in synchronous mode with nobody
    ticking it, which makes every later client time out. Clearing that is now
    part of the watchdog's job (``carla_bridge.start_watcher``): it happens the
    first time a simulator is actually reachable, instead of unconditionally at
    startup, where the attempt cost its client timeout on every launch -- and a
    CARLA call holds the GIL, so that timeout was charged to startup itself.

    The watcher also keeps retrying the handshake, so a backend that came up
    before the simulator did connects on its own once CARLA is ready, without a
    restart and without any request blocking on the RPC port.
    """
    preflight.run_preflight(verbose=False)
    carla_bridge.start_watcher()

_spin_dir = paths.DATA_DIR / "vehicle_spin"
if _spin_dir.is_dir():
    app.mount("/vehicle_spin", StaticFiles(directory=str(_spin_dir)), name="vehicle_spin")

app.include_router(sessions_api.router)


@app.get("/")
def root():
    return {
        "name": "CARLA test platform backend",
        "version": "0.1.0",
        "docs": "/docs",
        "carla": carla_bridge.health_status(),
    }


@app.get("/health")
def health(force: bool = Query(False, description="re-probe CARLA instead of using the cache")):
    # Bounded on purpose: the panel asks every couple of seconds and treats a
    # slow answer as a dead backend. A probe that does not finish in time leaves
    # the previous status in place and completes in the background.
    carla_status = dict(carla_bridge.health_status(force=force))
    # D3: the probe above builds a fresh client and asks it for the world, so it
    # can say "a new client reads the world fine" while the *long-lived* client
    # the sessions borrow is wedged -- which is exactly the state that made every
    # load_world time out for minutes while /health stayed green. Report that
    # client's own last world query (bounded, cached, refreshed off-thread) and
    # let a wedged one turn `connected` false instead of repeating a handshake
    # that no longer means anything.
    shared = session_runner.shared_client_health()
    carla_status["shared_client"] = shared
    connected = bool(carla_status.get("connected"))
    if shared["usable"] is False:
        connected = False
        detail = shared.get("error") or ""
        carla_status["shared_client_error"] = (
            "会话共用的 CARLA 客户端已失效（读不到世界），下一次预览会重建它"
            + (f"：{detail}" if detail else ""))
    if not connected and shared.get("usable") is True:
        # One answer, not two (live run v5: `connected=false` next to
        # `shared_client.usable=true` during a suspension, because the borrowed
        # client's handshake is answered from its cached version string and the
        # probe's own world query is what timed out). If this backend could not
        # confirm the world within its budget, it may not advertise the shared
        # client as usable -- the very pairing D3 was about.
        shared = dict(shared)
        shared["world_ok"] = False
        shared["usable"] = False
        shared["error"] = (carla_status.get("error")
                           or "世界查询无应答，无法确认共享客户端可用")
        carla_status["shared_client"] = shared
    carla_status["connected"] = connected
    return {
        "backend": {"ok": True, "host": paths.API_HOST, "port": paths.API_PORT},
        "carla": carla_status,
        # `carla.connected` alone cannot see a wedged long-lived client (D3), and
        # the RPC counters alone cannot see the tick thread itself stopping (a
        # suspended editor: no call completes, so nothing increments). This
        # reports recent-call outcomes *and* the age of the last tick of the
        # session that is supposed to be ticking, so a hang is not green.
        "carla_rpc": carla_bridge.rpc_health(connected=connected),
        "maps_dir": str(paths.MAPS_DIR),
        "routes_dir": str(paths.ROUTES_DIR),
    }


# ---- route width (runtime-tunable overlay width) --------------------------
# The route overlay's width used to be a pair of module constants that only a
# restart could change. These two endpoints make it a live setting: the tuner
# tool (tools/route_width_tuner.py) drags a slider, this writes the process-wide
# config in session_runner, and the session's tick loop repaints on its next tick
# through Session.request_route_redraw(). Both answers come from one builder, so
# GET and POST cannot disagree about the shape of the document.
_ROUTE_WIDTH_LIMITS = {
    "follow_px": (1.0, 200.0),
    "overview_px": (1.0, 200.0),
    "lane_ratio": (0.01, 3.0),
}


def _route_width_number(body: dict, key: str, low: float, high: float) -> float:
    """One numeric field, validated, with a Chinese 400 on any violation.

    ``bool`` is an ``int`` in Python and JSON ``true`` must not become 1.0, so it
    is rejected explicitly; NaN/Inf are rejected because they would pass every
    comparison and reach the drawing loop as a nonsense width.
    """
    value = body[key]
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise HTTPException(
            status_code=400,
            detail=f"{key} 必须是数字（收到 {value!r}）")
    number = float(value)
    if not math.isfinite(number):
        raise HTTPException(
            status_code=400,
            detail=f"{key} 必须是有限数字（收到 {number}）")
    if number < low or number > high:
        raise HTTPException(
            status_code=400,
            detail=f"{key} 必须在 {low:g}–{high:g} 之间（收到 {number:g}）")
    return number


def _route_width_patch(body: object) -> dict:
    """Pick the fields present in the request; unknown keys are ignored."""
    if not isinstance(body, dict):
        raise HTTPException(status_code=400, detail="请求体必须是 JSON 对象")
    patch: dict = {}
    if "mode" in body:
        mode = body["mode"]
        if mode not in session_runner._ROUTE_WIDTH_MODES:
            raise HTTPException(
                status_code=400,
                detail=f"mode 只能是 pixels 或 lane_ratio（收到 {mode}）")
        patch["mode"] = mode
    for key, (low, high) in _ROUTE_WIDTH_LIMITS.items():
        if key in body:
            patch[key] = _route_width_number(body, key, low, high)
    if "renderer" in body:
        renderer = body["renderer"]
        if renderer not in session_runner._ROUTE_RENDERERS:
            raise HTTPException(
                status_code=400,
                detail=f"renderer 只能是 mesh 或 debug（收到 {renderer}）")
        patch["renderer"] = renderer
    if "color" in body:
        colour = body["color"]
        # "#RRGGBB" or "RRGGBB": the same field feeds the mesh tint and the debug
        # line colour, and the width fields above keep their own meaning.
        text = colour.strip() if isinstance(colour, str) else ""
        if text.startswith("#"):
            text = text[1:]
        if len(text) != 6 or any(c not in "0123456789abcdefABCDEF" for c in text):
            raise HTTPException(
                status_code=400,
                detail=f"color 必须是 #RRGGBB（收到 {colour!r}）")
        patch["color"] = "#" + text.upper()
    if "material" in body:
        # Asset path of the band material ("/Game/..." or "/Engine/..."), or ""
        # for the built-in default. Swappable while a run is live, which is how
        # the look is compared without a rebuild.
        material = body["material"]
        text = material.strip() if isinstance(material, str) else None
        if text is not None and text and not text.startswith("/"):
            raise HTTPException(
                status_code=400,
                detail=f"material 必须是 /Game/… 或 /Engine/… 的资产路径（收到 {material}）")
        if text is not None:
            patch["material"] = text
    return patch


def _route_width_payload() -> dict:
    """The one GET/POST document: the setting plus what it looks like on screen.

    Every metre value is computed by ``session_runner._route_thickness_for`` --
    the same function the drawing loop calls -- so the numbers the tuner shows
    are the numbers being drawn, in both modes. ``_px_on_screen`` converts back
    through the focal length, which is what makes a lane_ratio setting readable
    as "this is how many pixels wide it will look".
    """
    cfg = session_runner._route_width_snapshot()
    session = session_runner.manager.current()
    lane = getattr(session, "_route_lane_width_avg", None) if session is not None else None
    lane_width_m = (float(lane) if lane
                    else session_runner.ROUTE_FALLBACK_LANE_WIDTH_M)

    follow_m = session_runner._route_thickness_for(
        session_runner.ROUTE_FOLLOW_DISTANCE_M, follow=True,
        lane_width_m=lane_width_m, config=cfg)
    overview_m = session_runner._route_thickness_for(
        session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M, follow=False,
        lane_width_m=lane_width_m, config=cfg)
    follow_px = (follow_m * session_runner.ROUTE_FOCAL_PX
                 / session_runner.ROUTE_FOLLOW_DISTANCE_M)
    overview_px = (overview_m * session_runner.ROUTE_FOCAL_PX
                   / session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M)
    return {
        "mode": cfg["mode"],
        "follow_px": round(float(cfg["follow_px"]), 2),
        "overview_px": round(float(cfg["overview_px"]), 2),
        "lane_ratio": round(float(cfg["lane_ratio"]), 4),
        # The width fields above keep meaning *width*; which renderer paints is a
        # separate field, so an existing caller that only sends follow_px cannot
        # accidentally change how the route is drawn.
        "renderer": cfg["renderer"],
        # Colour travels beside the width, never inside it: "#RRGGBB", the mesh
        # band tint and the debug overlay's line colour.
        "color": cfg.get("color", "#00EBFF"),
        "material": cfg.get("material", ""),
        "lane_width_m": round(lane_width_m, 2),
        "derived": {
            "follow_m": round(follow_m, 2),
            "follow_px_on_screen": round(follow_px, 1),
            "follow_lane_pct": round(follow_m / lane_width_m * 100.0, 1),
            "overview_m": round(overview_m, 2),
            "overview_px_on_screen": round(overview_px, 1),
            "overview_lane_pct": round(overview_m / lane_width_m * 100.0, 1),
        },
        "active_session": session.id if session is not None else None,
    }


@app.get("/route/width")
def get_route_width():
    """Current width setting + its on-screen equivalents (no session needed)."""
    return _route_width_payload()


@app.post("/route/width")
async def post_route_width(request: Request):
    """Change any subset of the width setting, then repaint the live route.

    Deliberately 200 without an active session: the setting is process-wide and
    a map loaded later must use it, so "nothing to redraw yet" is not an error.
    """
    try:
        body = await request.json()
    except Exception as exc:  # noqa: BLE001  (a malformed body is a 400, not a 500)
        raise HTTPException(status_code=400,
                            detail=f"请求体不是合法 JSON：{exc}") from exc
    patch = _route_width_patch(body)
    session_runner._route_width_update(patch)
    session = session_runner.manager.current()
    if session is not None and patch:
        # Flush + repaint on the next tick instead of waiting for the 1 s
        # refresh: the old lines carry the old world width.
        session.request_route_redraw()
    return _route_width_payload()


@app.get("/maps")
def get_maps():
    items = catalog.maps()
    return {"count": len(items), "maps": items}

def _require_allowed_map(value: str) -> str:
    """Reject any map the picker does not offer, and return the canonical id.

    These routes used to compare against ``EXCLUDED_MAPS`` only, so a map that
    was merely commented out of ``ALLOWED_MAPS`` (Town01 until this round,
    Town03 today) still answered 200 with presets and artwork the UI never
    shows. One allow-list, one resolver: exactly what
    ``POST /sessions`` uses, so the picker and the API cannot disagree.
    """
    try:
        return resolve_map_id(value)
    except SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc


@app.get("/maps/{map_name}/routes")
def get_routes(map_name: str):
    map_id = _require_allowed_map(map_name)
    data = catalog.routes_for(map_id)
    if data is None:
        raise HTTPException(status_code=404,
                            detail=f"没有 {map_id} 的路线预设，请先运行 tools/gen_route_presets.py")
    return data


@app.get("/maps/{map_name}/thumb.png")
def map_thumb(
    map_name: str,
    w: int = Query(208, ge=64, le=512),
    h: int = Query(96, ge=48, le=320),
    preset: str | None = Query(None),
):
    """Rasterised map card art for the native UI (Slate cannot draw SVG)."""
    map_id = _require_allowed_map(map_name)
    try:
        data = thumbs.thumb_png(map_id, w, h, preset)
    except Exception as exc:  # noqa: BLE001
        raise HTTPException(status_code=500, detail=str(exc)) from exc
    return Response(content=data, media_type="image/png",
                    headers={"Cache-Control": "public, max-age=86400"})


@app.get("/vehicles/{blueprint}/thumb.png")
def vehicle_thumb(blueprint: str, cls: str = Query("")):
    try:
        data = thumbs.vehicle_png(blueprint, cls)
    except Exception as exc:  # noqa: BLE001
        raise HTTPException(status_code=500, detail=str(exc)) from exc
    return Response(content=data, media_type="image/png",
                    headers={"Cache-Control": "public, max-age=86400"})

@app.get("/maps/{map_name}/preview.svg")
def get_map_preview(
    map_name: str,
    preset: str | None = Query(None, description="叠加该预设路线，例如 loop"),
    focus_x: float | None = Query(None, description="裁剪中心世界坐标 X"),
    focus_y: float | None = Query(None, description="裁剪中心世界坐标 Y"),
    half: float | None = Query(None, description="裁剪半径（米）"),
    width: int = Query(900, ge=200, le=2400),
    height: int = Query(520, ge=120, le=1600),
    routes_only: bool = Query(False, description="透明背景，只画路线与起终点（叠加到 3D 画面上）"),
):
    map_id = _require_allowed_map(map_name)
    routes = catalog.routes_for(map_id) if preset else None
    if preset and routes is None:
        raise HTTPException(status_code=404, detail=f"没有 {map_id} 的路线预设")
    chosen = None
    if preset:
        chosen = next((p for p in routes.get("presets", []) if p["id"] == preset), None)
        if chosen is None:
            raise HTTPException(status_code=404,
                                detail=f"{map_id} 没有名为 {preset} 的预设")
    focus = (focus_x, focus_y) if focus_x is not None and focus_y is not None else None
    try:
        svg = preview.preview_svg(map_id, chosen, focus, half, width, height,
                                  routes_only=routes_only)
    except FileNotFoundError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return Response(
        content=svg,
        media_type="image/svg+xml",
        headers={"Cache-Control": "public, max-age=86400"},
    )


@app.get("/vehicles")
def get_vehicles():
    return catalog.vehicles()


@app.get("/vehicles/{blueprint}/preview.png")
def get_vehicle_preview(blueprint: str):
    # thumbnails need a live world to render; reported as "not yet generated"
    raise HTTPException(status_code=501,
                        detail="车辆缩略图需要已连接的 CARLA 世界，尚未实现")


@app.get("/weather")
def get_weather():
    return catalog.weather()


@app.get("/traffic")
def get_traffic():
    return catalog.traffic()


@app.get("/algorithms")
def get_algorithms():
    return catalog.algorithms()


@app.get("/config/schema")
def get_config_schema():
    return JSONResponse(catalog.session_schema())



