"""Lazy CARLA client probe.

The configuration endpoints must work with the simulator closed (the UI is often
opened before the world is running), so every CARLA touch is guarded and the
result is cached briefly instead of blocking a request.
"""
from __future__ import annotations

import importlib.metadata as _importlib_metadata
import threading
import time

from . import paths

try:  # built from PythonAPI/carla into the backend's configured interpreter
    import carla  # type: ignore
except Exception as exc:  # pragma: no cover - reported through status()
    carla = None
    _import_error = exc
else:
    _import_error = None

_lock = threading.Lock()
_client = None
_status: dict | None = None
_status_at = 0.0
_TTL = 5.0


def _major(version: str) -> int | None:
    """Major version of "1.0-..." / "0.10.0" / "1.0"; None when unparseable."""
    try:
        return int(str(version).strip().split(".")[0])
    except (TypeError, ValueError, IndexError):
        return None


def _package_version() -> str:
    """Installed ``carla`` distribution version, or "" (carla has no __version__)."""
    try:
        return _importlib_metadata.version("carla")
    except Exception:  # noqa: BLE001
        return ""


def version_check(client_version: str, server_version: str,
                  package_version: str = "") -> dict:
    """Compare the client's major version(s) with the simulator's.

    A CARLA RPC client older/newer than the server only prints a WARNING and
    then fails on the first real call, so the backend used to die with no
    explanation. Both the linked client runtime version and the installed
    package version are compared (they agree in a healthy install); any known
    mismatch is reported instead of ignored.
    """
    server_major = _major(server_version)
    candidates = []
    for label, value in (("client runtime", client_version),
                         ("carla package", package_version)):
        if value:
            candidates.append((label, value, _major(value)))
    if server_major is None or not candidates:
        return {"version_compatible": None, "version_error": None}
    bad = [(label, value) for label, value, major in candidates
           if major is not None and major != server_major]
    if not bad:
        return {"version_compatible": True, "version_error": None}
    detail = "、".join(f"{label} {value}" for label, value in bad)
    return {
        "version_compatible": False,
        "version_error": (
            f"CARLA 客户端与模拟器主版本不一致：模拟器 {server_version}，"
            f"{detail}。两边 carla 主版本必须一致，否则连接会被拒绝或在首次"
            "调用时静默中断。"),
    }


def _probe() -> dict:
    global _client
    # The client's own versions are readable without a server (the runtime
    # version comes from the linked library). Reporting them even on a failed
    # handshake is what lets the startup preflight say "client 0.10 vs server
    # 1.0" instead of only "time-out".
    result = {
        "connected": False,
        "host": paths.CARLA_HOST,
        "port": paths.CARLA_PORT,
        "client_version": "",
        "client_package_version": _package_version(),
    }
    if carla is None:
        result["error"] = f"carla package unavailable: {_import_error}"
        return result
    try:
        client = carla.Client(paths.CARLA_HOST, paths.CARLA_PORT)
        client.set_timeout(1.0)
        try:
            result["client_version"] = client.get_client_version()
        except Exception:  # noqa: BLE001
            pass
        version = client.get_server_version()
        result.update({
            "connected": True,
            "server_version": version,
        })
        result.update(version_check(result["client_version"], version,
                                    result["client_package_version"]))
        _client = client
        return result
    except Exception as exc:
        _client = None
        result["error"] = str(exc)
        return result


def status(force: bool = False) -> dict:
    global _status, _status_at
    with _lock:
        if not force and _status is not None and (time.time() - _status_at) < _TTL:
            return _status
        _status = _probe()
        _status_at = time.time()
        return _status


def client():
    """Connected client, or None when no server answers."""
    if status()["connected"]:
        return _client
    return None


def blueprint_ids(kind: str = "vehicle") -> list[str] | None:
    """Vehicle/walker blueprint ids from the live world, or None if offline."""
    cli = client()
    if cli is None:
        return None
    try:
        return sorted(bp.id for bp in cli.get_world().get_blueprint_library().filter(kind))
    except Exception:
        return None


def reset() -> None:
    global _status, _status_at, _client
    with _lock:
        _status = None
        _status_at = 0.0
        _client = None


# --------------------------------------------------------------------------- #
# recent-CARLA-call health (D1)
#
# `carla.connected` only proves a handshake answers right now: it stays true on a
# long-lived backend whose client has wedged, which is exactly the symptom that
# fooled the acceptance (backend 30 s timeouts, health still "connected"). The
# session runtime routes every blocking call it makes through record_rpc(), so
# /health can also report whether recent calls are succeeding and when the last
# success / timeout happened. A normal tick resets the streak; a stall grows it.
# --------------------------------------------------------------------------- #
_rpc_lock = threading.Lock()
_rpc_state: dict = {
    "consecutive_timeouts": 0,
    "total_calls": 0,
    "total_timeouts": 0,
    "last_success_at": None,
    "last_timeout_at": None,
    "last_error": None,
}


def _looks_like_timeout(exc) -> bool:
    text = str(exc).lower()
    return ("time-out" in text or "timeout" in text or "timed out" in text
            or type(exc).__name__ in ("TimeoutException", "TimeoutError"))


def record_rpc(success: bool, error=None) -> None:
    """Record the outcome of one blocking CARLA call (thread-safe)."""
    now = time.time()
    with _rpc_lock:
        _rpc_state["total_calls"] += 1
        if success:
            _rpc_state["consecutive_timeouts"] = 0
            _rpc_state["last_success_at"] = now
            return
        _rpc_state["last_error"] = str(error)[:300] if error is not None else None
        if error is None or _looks_like_timeout(error):
            _rpc_state["consecutive_timeouts"] += 1
            _rpc_state["total_timeouts"] += 1
            _rpc_state["last_timeout_at"] = now


def rpc_health() -> dict:
    """Recent-CARLA-call health for /health, independent of `connected`."""
    now = time.time()
    with _rpc_lock:
        state = dict(_rpc_state)

    def age(ts):
        return None if ts is None else round(now - ts, 2)

    return {
        # Any timeout since the last successful call is unhealthy; a normal tick
        # resets the streak to 0, so a healthy run never trips this. The raw
        # counters are exposed too, so a reader can pick its own threshold.
        "healthy": state["consecutive_timeouts"] == 0,
        "consecutive_timeouts": state["consecutive_timeouts"],
        "total_timeouts": state["total_timeouts"],
        "total_calls": state["total_calls"],
        "seconds_since_last_success": age(state["last_success_at"]),
        "seconds_since_last_timeout": age(state["last_timeout_at"]),
        "last_success_at": state["last_success_at"],
        "last_timeout_at": state["last_timeout_at"],
        "last_error": state["last_error"],
    }

def reset_settings() -> bool:
    """Force the simulator back into asynchronous mode.

    Used at backend startup: if a previous run crashed while the world was in
    synchronous mode, no one ticks it any more and every client call times out
    until the settings are cleared.
    """
    try:
        import carla  # noqa: PLC0415

        client = carla.Client(paths.CARLA_HOST, paths.CARLA_PORT)
        client.set_timeout(5.0)
        world = client.get_world()
        settings = world.get_settings()
        if settings.synchronous_mode or settings.fixed_delta_seconds:
            settings.synchronous_mode = False
            settings.fixed_delta_seconds = 0.0
            world.apply_settings(settings)
            return True
    except Exception:  # noqa: BLE001
        return False
    return False

