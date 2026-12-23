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
import sys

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
    # Before anything can talk to the simulator: the native client prints a
    # version-mismatch warning from get_world(), and the operator asked for
    # that noise to be gone. The filter drops exactly that block and lets
    # everything else through (see carla_bridge.install_stderr_filter).
    if not carla_bridge.install_stderr_filter():
        print("提示：stderr 过滤器安装失败，版本不匹配告警仍会出现在终端",
              file=sys.stderr)
    preflight.run_preflight(verbose=False)
    carla_bridge.register_disconnect_callback(
        session_runner.manager.on_simulator_disconnected)
    carla_bridge.start_watcher()


@app.on_event("shutdown")
def shutdown_release_world() -> None:
    """Hand the world back in async mode when the backend exits mid-run.

    Without this, closing the backend (Ctrl+C, the console window, a crash of
    uvicorn's loop) during a synchronous run left UE waiting for a tick nobody
    would send, with the recorder and every spawned actor still in the world.
    """
    try:
        session = session_runner.manager.current()
    except Exception:  # noqa: BLE001
        return
    if session is None:
        return
    try:
        if session.state in ("running", "paused", "stopping"):
            session.stop()
    except Exception as exc:  # noqa: BLE001
        print(f"[shutdown] 释放会话失败：{exc}", file=sys.stderr, flush=True)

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
    # World width of the racing line, in metres: "a real band on the road", so
    # half a car's width ... wider than any lane. Half a metre is a hairline at
    # the overview; 20 m is already a whole road. This is the only clamp.
    "racing_width_m": (0.5, 20.0),
    # Screen-space floor for the band in the map overview, in pixels: 0 = paint
    # the true world width everywhere, 40 = a slab. It is a *rendering* fallback
    # for the 676 m config view (the band would otherwise be ~5 px and read as
    # "no route on the map"), so it lives beside racing_width_m, not inside it.
    "racing_overview_floor_px": (0.0, 40.0),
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
        # An explicit `mode` also says what the racing renderer should do: it is
        # the pre-existing field and old callers post it, so "lane_ratio" there
        # means "give me a lane-relative band" and "pixels" means "the world
        # number is the authority". Without this, posting mode alone would leave
        # a previous racing_width_mode behind and the two would disagree.
        # `racing_width_mode` in the same body wins (applied below).
        patch["racing_width_mode"] = ("lane_ratio" if mode == "lane_ratio"
                                      else "racing_width")
    if "racing_width_mode" in body:
        racing_mode = body["racing_width_mode"]
        if racing_mode not in session_runner._ROUTE_WIDTH_RACING_MODES:
            accepted = " / ".join(session_runner._ROUTE_WIDTH_RACING_MODES)
            raise HTTPException(
                status_code=400,
                detail=f"racing_width_mode 只能是 {accepted}（收到 {racing_mode}）")
        patch["racing_width_mode"] = racing_mode
    for key, (low, high) in _ROUTE_WIDTH_LIMITS.items():
        if key in body:
            patch[key] = _route_width_number(body, key, low, high)
    if "renderer" in body:
        renderer = body["renderer"]
        if renderer not in session_runner._ROUTE_RENDERERS:
            # One list, one message: the accepted values are the tuple the
            # backend validates against, so adding a renderer cannot leave a
            # stale "mesh 或 debug" text behind.
            accepted = " / ".join(session_runner._ROUTE_RENDERERS)
            raise HTTPException(
                status_code=400,
                detail=f"renderer 只能是 {accepted}（收到 {renderer}）")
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
    # What the racing renderer paints, from the same two numbers the module
    # uses: racing_width_m metres, or lane_ratio * lane width when the operator
    # asked for a lane-relative band. `width_source` is the readback that says
    # which of the two is in force -- the field that was missing when
    # racing_width_m was silently ignored.
    racing_width_mode = str(cfg.get("racing_width_mode", "racing_width"))
    if racing_width_mode == "lane_ratio":
        racing_m = float(cfg.get("lane_ratio", 0.28)) * lane_width_m
        width_source = "lane_ratio"
        width_source_label = "宽度来源：lane_ratio（车道比例）"
    else:
        racing_m = float(cfg.get("racing_width_m", 3.5))
        width_source = "racing_width_m"
        width_source_label = "宽度来源：racing_width_m（世界尺寸）"
    # The overview is a different camera from the chase view, so it has a
    # different focal length: ROUTE_FOCAL_PX (1604.6) is the CHASE calibration
    # of record, and feeding it to an overview quantity under-reported the band
    # by ~1.67x -- it printed `racing_drawn_overview_m` 4.213 m for a band the
    # module logs as `width 715 cm` (and draws at 10 px, exactly as configured).
    # The overview focal is half the viewport width (FOV 90, no aspect
    # constraint); see session_runner._overview_focal_px.
    overview_focal = session_runner._overview_focal_px()
    racing_overview_px = (racing_m * overview_focal
                          / session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M)
    racing_follow_px = (racing_m * session_runner.ROUTE_FOCAL_PX
                        / session_runner.ROUTE_FOLLOW_DISTANCE_M)
    # What the module will *draw* the band at in the overview: the world width,
    # or the screen floor -- whichever is wider. Same rule as
    # ARacingLineActor::GetEffectiveWidthCm (max(WidthCm, OverviewFloorCm)), so
    # the number here is the number on screen and not a separate opinion. The
    # module converts px -> cm with `PixelsPerCm = RouteHintFocalPx() / depth`,
    # i.e. the *overview* focal, which is why this uses it too: both sides now
    # divide by the same number, so the two numbers agree instead of differing
    # by a constant factor that read as "the render is the wrong width".
    floor_px = float(cfg.get("racing_overview_floor_px", 10.0))
    overview_floor_m = (floor_px * session_runner.ROUTE_DEFAULT_OVERVIEW_HEIGHT_M
                        / overview_focal)
    return {
        "mode": cfg["mode"],
        "follow_px": round(float(cfg["follow_px"]), 2),
        "overview_px": round(float(cfg["overview_px"]), 2),
        "lane_ratio": round(float(cfg["lane_ratio"]), 4),
        # World width of the racing line, metres (default 3.5). Beside the
        # on-screen width fields, never inside them: a racing line is a physical
        # band, so it means something different from follow_px/lane_ratio.
        "racing_width_m": round(float(cfg.get("racing_width_m", 3.5)), 2),
        # Which field decides that width, and what it works out to right now.
        "racing_width_mode": racing_width_mode,
        "width_source": width_source,
        "width_source_label": width_source_label,
        "racing_width_cm": round(racing_m * 100.0, 1),
        "racing_width_overview_px": round(racing_overview_px, 1),
        "racing_width_follow_px": round(racing_follow_px, 1),
        # The overview screen floor (px) and what it works out to on the ground at
        # the 676 m preview depth. `racing_drawn_overview_m` is the width the band
        # is actually painted at there: max(world width, floor).
        "racing_overview_floor_px": round(floor_px, 2),
        "racing_drawn_overview_m": round(max(racing_m, overview_floor_m), 3),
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
            "racing_overview_floor_m": round(overview_floor_m, 2),
            "racing_overview_floor_px_on_screen": round(floor_px, 1),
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


@app.post("/route/view_rect")
async def post_route_view_rect(request: Request):
    """The panel's report of the 3D area its opaque cards do NOT cover.

    Normalized 0..1, origin top-left: ``{"x","y","w","h"}``, plus an optional
    ``viewport_px: [w, h]`` (the size it was measured in -- the fit is a pixel
    computation, so this is what makes the two agree). ``{}`` / ``null`` clears
    it and the overview falls back to the whole-network framing.

    Why the panel sends it: the frontend cannot see the Slate layout, and the
    layout is what covers the route (round 13: the band was drawn correctly and
    completely hidden behind the vehicle cards). This endpoint therefore exists
    to carry *geometry* only -- it cannot move a card, and a wrong rect changes
    nothing but the camera.
    """
    try:
        body = await request.json()
    except Exception as exc:  # noqa: BLE001  (a malformed body is a 400, not a 500)
        raise HTTPException(status_code=400,
                            detail=f"请求体不是合法 JSON：{exc}") from exc

    if body is None or (isinstance(body, dict) and not body):
        session_runner._route_view_rect_update(None)
        return {"view_rect": None, "cleared": True}

    if not isinstance(body, dict):
        raise HTTPException(status_code=400, detail="请求体必须是 JSON 对象")

    rect: dict = {}
    for key in ("x", "y", "w", "h"):
        if key not in body:
            raise HTTPException(status_code=400, detail=f"缺少字段 {key}")
        value = body[key]
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise HTTPException(
                status_code=400, detail=f"{key} 必须是数字（收到 {value!r}）")
        number = float(value)
        if not math.isfinite(number):
            raise HTTPException(
                status_code=400, detail=f"{key} 必须是有限数字（收到 {number}）")
        if number < 0.0 or number > 1.0:
            raise HTTPException(
                status_code=400,
                detail=f"{key} 必须在 0–1 之间（归一化屏幕坐标，收到 {number:g}）")
        rect[key] = number
    if rect["w"] <= 0.0 or rect["h"] <= 0.0:
        raise HTTPException(
            status_code=400,
            detail=f"w/h 必须大于 0（收到 w={rect['w']:g} h={rect['h']:g}）")
    if rect["x"] + rect["w"] > 1.0 + 1e-6 or rect["y"] + rect["h"] > 1.0 + 1e-6:
        raise HTTPException(
            status_code=400,
            detail=(f"矩形超出屏幕：x+w={rect['x'] + rect['w']:.3f} "
                    f"y+h={rect['y'] + rect['h']:.3f}（都不得超过 1）"))

    viewport = body.get("viewport_px")
    if viewport is not None:
        if (not isinstance(viewport, (list, tuple)) or len(viewport) < 2
                or isinstance(viewport[0], bool) or isinstance(viewport[1], bool)
                or not isinstance(viewport[0], (int, float))
                or not isinstance(viewport[1], (int, float))):
            raise HTTPException(
                status_code=400,
                detail="viewport_px 必须是 [宽, 高]（像素）")
        if float(viewport[0]) <= 0.0 or float(viewport[1]) <= 0.0:
            raise HTTPException(status_code=400, detail="viewport_px 必须大于 0")

    before_rect = session_runner._route_view_rect_snapshot()
    before_viewport = session_runner._route_view_rect_viewport_snapshot()
    stored = session_runner._route_view_rect_update(rect, viewport)

    # Re-frame the live preview, but not by touching the camera from this
    # thread: a load in flight owns the pose and would overwrite it. The session
    # recomputes on its own tick when the rect changed (see the tick loop).
    # Only when it *changed*: the cockpit reports its free band as a
    # heartbeat (it is a constant of the design, so the value is the same every
    # time), and re-framing on every heartbeat would throw away a view the
    # operator had panned or zoomed by hand. A changed rectangle or a changed
    # viewport size (the fit is a pixel computation) is a real change.
    changed = (before_rect != stored
               or before_viewport != session_runner._route_view_rect_viewport_snapshot())

    session = session_runner.manager.current()
    if session is not None and changed:
        session.request_preview_reframe()

    return {
        "view_rect": stored,
        "viewport_px": list(viewport) if viewport else None,
        "active_session": session.id if session is not None else None,
    }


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



