"""Session lifecycle endpoints (preview -> running -> stopped + export)."""
from __future__ import annotations

import json

from fastapi import APIRouter, Body, HTTPException
from fastapi.responses import FileResponse, JSONResponse

from . import catalog, session_runner, paths

router = APIRouter(prefix="/sessions", tags=["sessions"])


def _payload(body: dict) -> dict:
    """Fill defaults so the UI can post a partial config."""
    cfg = dict(body or {})
    cfg.setdefault("schema_version", 1)
    cfg.setdefault("ego", {"blueprint": "vehicle.tesla.model3",
                           "spawn": {"mode": "route_start"}})
    cfg.setdefault("route", {"source": "preset", "preset_id": "loop"})
    cfg.setdefault("weather", {"preset": "ClearNoon"})
    cfg.setdefault("traffic", {"preset": "light", "autopilot": True})
    cfg.setdefault("algorithm", {"id": "carla.behavior", "params": {}})
    cfg.setdefault("run", {"sync_mode": True, "fixed_delta_seconds": 0.05,
                           "record": True, "max_duration_s": 120})
    if "map" not in cfg:
        raise HTTPException(status_code=422, detail="缺少 map 字段")
    return cfg


@router.post("")
def create_session(config: dict = Body(...)):
    try:
        cfg = _payload(config)
        # Validate before the session (and its run dir) exists: an invalid map
        # or weather block must be a clean 400, not a session stuck in "created"
        # that only fails once preview loads the world.
        session_runner.validate_new_session_config(cfg)
        # Creating a session destroys the current one, so it must not land in the
        # middle of another session's map load (D1: that destroy is what left the
        # first worker inside load_world while its world was being swapped).
        holder = session_runner.world_load_gate.holder()
        if holder is not None:
            raise HTTPException(
                status_code=409,
                detail=f"正在加载地图 {holder['map']}（已 {holder['seconds']:.0f} 秒），"
                       "请等它加载完再新建会话")
        session = session_runner.manager.create(cfg)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    return session.status()


@router.get("")
def list_sessions():
    return {"sessions": session_runner.manager.all(),
            "current": session_runner.manager.current_id}


@router.get("/current")
def current_session():
    session = session_runner.manager.current()
    if session is None:
        return JSONResponse({"state": "none", "cameras": {"preview": None, "follow": None},
                             "ego": None, "id": None})
    return session.status()


@router.get("/{session_id}")
def get_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).status()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc


@router.post("/preview_map")
def preview_map(config: dict = Body(...)):
    """One call for "user picked a map": tear the old session down, load the map.

    The load itself runs in the backend's worker thread and this answers
    immediately with ``state=preview_loading`` so the UI stays alive; the panel
    polls ``/sessions/current`` and re-points the camera once the world is up.

    D1: ``load_world`` blocks the one editor for tens of seconds, so the slot is
    reserved *before* the current session is torn down. A second request for a
    different map is refused with a readable 409 (the panel prints it) instead of
    racing the first load and dying on a 30 s timeout; a second request for the
    map that is already loading gets the in-flight session back, so double
    clicking the same tile is harmless.
    """
    try:
        cfg = _payload(config)
        # Validate the *whole* fresh config before touching the live world. The
        # current session is destroyed below, so a bad weather value (or map)
        # discovered only after that would cost the operator a running preview;
        # validating first means an invalid request leaves it exactly as it was.
        session_runner.validate_new_session_config(cfg)
        map_id = cfg["map"]
        lease = session_runner.world_load_gate.reserve(map_id, "preview_map")
        if lease is None:
            holder = session_runner.world_load_gate.holder() or {}
            current = session_runner.manager.current()
            if holder.get("map") == map_id and current is not None and \
                    current.state == "preview_loading":
                # Same map, already on its way: follow that load instead of
                # starting a rival one.
                return {**current.status(), "duplicate_request": True}
            raise HTTPException(
                status_code=409,
                detail=session_runner.world_load_gate.busy_message(map_id))
        try:
            current = session_runner.manager.current()
            if current is not None and current.state in (
                    "preview", "preview_loading", "running", "paused", "stopping",
                    "error", "created"):
                try:
                    current.destroy()
                except Exception:  # noqa: BLE001  (never block the new map on cleanup)
                    pass
            session = session_runner.manager.create(cfg)
            session.adopt_load_lease(lease)
        except Exception:
            session_runner.world_load_gate.release(lease)
            raise
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    return session.preview_async()


@router.post("/{session_id}/weather")
def set_weather(session_id: str, body: dict = Body(default={})):
    """Apply weather to the live world: the preview repaints immediately."""
    try:
        session = session_runner.manager.get(session_id)
        preset = body.get("preset") or "ClearNoon"
        return session.set_weather(preset, body.get("custom"))
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/route")
def set_route(session_id: str, body: dict = Body(default={})):
    """Show/hide the planned route in the world, optionally switching preset."""
    try:
        session = session_runner.manager.get(session_id)
        visible = body.get("visible")
        preset_id = body.get("preset_id")
        return session.set_route(None if visible is None else bool(visible), preset_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/algorithm")
def set_algorithm(session_id: str, body: dict = Body(default={})):
    """Replace the session's algorithm + parameter block before /start.

    The panel renders its controls from /algorithms and the user can move them
    after the map preview has been posted; /start builds the agent from the
    config the backend holds, so the parameters have to be pushed here or the
    run would use whatever the preview carried. No map load, no world change.
    """
    try:
        session = session_runner.manager.get(session_id)
        return session.set_algorithm(body.get("id"), body.get("params"))
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/ego")
def set_ego(session_id: str, body: dict = Body(default={})):
    """Update the ego blueprint and/or custom vehicle setup live during preview."""
    try:
        session = session_runner.manager.get(session_id)
        return session.set_ego(body.get("blueprint"), body.get("custom"))
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/preview")
def preview_session(session_id: str):
    """Load the map and park the car: the 'select a map' step."""
    try:
        return session_runner.manager.get(session_id).preview()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/start")
def start_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).start()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/pause")
def pause_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).pause()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/resume")
def resume_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).resume()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/lidar")
def set_session_lidar(session_id: str, payload: dict):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return session.set_lidar_enabled(bool((payload or {}).get("enabled", False)))


@router.get("/{session_id}/lidar")
def get_session_lidar(session_id: str):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return session.get_lidar_snapshot()


@router.post("/{session_id}/stop")
def stop_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).stop()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.post("/{session_id}/destroy")
def destroy_session(session_id: str):
    try:
        return session_runner.manager.get(session_id).destroy()
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@router.get("/{session_id}/summary")
def session_summary(session_id: str):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    summary = session.output_dir / "summary.json"
    if not summary.is_file():
        raise HTTPException(status_code=404, detail="还没有导出结果")
    return JSONResponse(json.loads(summary.read_text(encoding="utf-8")))


@router.get("/{session_id}/metrics.csv")
def session_metrics(session_id: str):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    path = session.output_dir / "metrics.csv"
    if not path.is_file():
        raise HTTPException(status_code=404, detail="还没有指标数据")
    return FileResponse(path, media_type="text/csv", filename=f"{session_id}-metrics.csv")


@router.get("/{session_id}/events.json")
def session_events(session_id: str):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return {"events": session.events, "count": len(session.events)}


@router.get("/{session_id}/plan.json")
def session_plan(session_id: str):
    """The route plan the agent is following, as plain waypoint data.

    Same surface as the events: what the run committed to, readable without
    touching the simulator, so a check can measure the drive against the plan
    instead of against the preset's control points.
    """
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return {"session_id": session.id, "stats": session._plan_stats,
            "points": session.plan_polyline()}


@router.get("/{session_id}/rec.log")
def session_recorder(session_id: str):
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    path = session.output_dir / "rec.log"
    if not path.is_file():
        raise HTTPException(status_code=404, detail="本次运行没有录制文件")
    return FileResponse(path, media_type="application/octet-stream",
                        filename=f"{session_id}-rec.log")


@router.get("/{session_id}/presets")
def session_presets(session_id: str):
    """Route presets for the session's map, so the UI can render its chips."""
    try:
        session = session_runner.manager.get(session_id)
    except session_runner.SessionError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    return catalog.routes_for(session.map_name) or {}
