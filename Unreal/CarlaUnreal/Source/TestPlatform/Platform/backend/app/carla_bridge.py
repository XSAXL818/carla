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


# --------------------------------------------------------------------------- #
# tick liveness (D3)
#
# The counters above are *fed by* the tick thread, so the one case they cannot
# see is the tick thread itself stopping: `world.tick()` blocks inside a wedged
# editor, no call completes, and a counter that stops updating looks exactly
# like a healthy idle one. That is how a 24 s NtSuspendProcess hang read as
# `healthy: true` all the way through.
#
# So the tick thread also stamps the time of every completed tick, together with
# the session state it saw and the period it expected. /health then answers the
# only question that separates "hung" from "idle": is a session supposed to be
# ticking right now, and how long ago did the last tick actually happen?
#
# No extra thread and no extra RPC: in synchronous mode a second thread's calls
# would queue behind the stalled tick and make the hang worse, and it would also
# be an independent check that can disagree with the runtime. This one is fed by
# the very thread whose stall we want to see.
# --------------------------------------------------------------------------- #
STALL_FACTOR = 3.0    # a tick is late after 3x its expected period...
STALL_MIN_S = 5.0     # ...but never call it stalled under 5 s (jitter, GC, a map)

_tick_lock = threading.Lock()
_tick_state: dict = {
    "session_id": None,
    "session_state": None,
    "expected_period": None,
    "last_tick_at": None,      # time.monotonic(), for deltas
    "last_tick_wall": None,    # time.time(), for humans
    "running_since": None,     # monotonic time the session entered "running"
}

# Only "running" expects a steady tick. "preview" is deliberately excluded: a
# paused preview and a preview that degraded itself to PREVIEW_FALLBACK_HZ are
# both normal, and a stopped/created/error session must never look hung.
_TICKING_STATES = ("running",)


def _arm_locked(state: dict, session_state, expected_period, now_mono: float) -> None:
    """Apply a (possibly changed) state/period to a watch entry."""
    if expected_period is not None:
        try:
            period = float(expected_period)
        except (TypeError, ValueError):
            period = None
        if period is not None and period > 0:
            state["expected_period"] = period
    if session_state != state["session_state"]:
        state["session_state"] = session_state
        if session_state in _TICKING_STATES:
            # Arming point: a run that has not ticked *yet* is not late, so the
            # clock starts when the session declares itself running.
            state["running_since"] = now_mono
        elif session_state is not None:
            state["running_since"] = None


def note_tick(session_id: str, session_state=None, expected_period=None) -> None:
    """Record one completed tick. Called from the session tick thread only."""
    now_mono = time.monotonic()
    with _tick_lock:
        if _tick_state["session_id"] != session_id:
            # First tick of a (new) session: start a fresh watch rather than
            # inheriting the previous session's timestamps.
            _tick_state.update(
                session_id=session_id,
                session_state=None,
                expected_period=None,
                last_tick_at=None,
                last_tick_wall=None,
                running_since=None,
            )
        _tick_state["last_tick_at"] = now_mono
        _tick_state["last_tick_wall"] = time.time()
        _arm_locked(_tick_state, session_state, expected_period, now_mono)


def note_state(session_id: str, session_state, expected_period=None) -> None:
    """Record a session state change for an already-watched session.

    Used for the transition into "running", so the stall clock is armed at the
    moment the session claims to be running instead of waiting for a tick that
    may be the one that hangs.
    """
    now_mono = time.monotonic()
    with _tick_lock:
        if _tick_state["session_id"] != session_id:
            return
        _arm_locked(_tick_state, session_state, expected_period, now_mono)


def clear_tick_watch(session_id: str | None = None) -> None:
    """Forget the watched session (it stopped, was destroyed, or errored out).

    ``session_id=None`` always clears; a mismatched id is ignored so a stale
    teardown cannot erase a newer session's watch.
    """
    with _tick_lock:
        if session_id is not None and _tick_state["session_id"] not in (None, session_id):
            return
        _tick_state.update(
            session_id=None,
            session_state=None,
            expected_period=None,
            last_tick_at=None,
            last_tick_wall=None,
            running_since=None,
        )


def tick_health(now_mono: float | None = None) -> dict:
    """Is the tick thread supposed to be running, and is it still ticking?"""
    now_mono = time.monotonic() if now_mono is None else now_mono
    with _tick_lock:
        state = dict(_tick_state)

    period = state["expected_period"]
    threshold = None
    if period is not None:
        threshold = max(STALL_FACTOR * float(period), STALL_MIN_S)

    # A tick that predates "running" does not count: the clock starts when the
    # session starts expecting ticks.
    baseline = None
    for candidate in (state["last_tick_at"], state["running_since"]):
        if candidate is not None and (baseline is None or candidate > baseline):
            baseline = candidate
    since = None if baseline is None else max(0.0, now_mono - baseline)

    stalled = bool(
        threshold is not None
        and state["session_state"] in _TICKING_STATES
        and since is not None
        and since > threshold
    )

    if stalled:
        tick_state = "stalled"
    elif state["session_state"] in _TICKING_STATES:
        tick_state = "running"
    elif state["session_state"] == "preview":
        tick_state = "preview"
    else:
        tick_state = "idle"

    reason = None
    if stalled:
        reason = (f"tick thread stalled for {since:.1f} s "
                  f"(expected every {period:.2f} s)")

    return {
        "tick_state": tick_state,
        "stalled": stalled,
        "seconds_since_last_tick": None if since is None else round(since, 2),
        "last_tick_at": state["last_tick_wall"],
        "expected_tick_period": None if period is None else round(float(period), 4),
        "tick_stall_threshold": None if threshold is None else round(threshold, 3),
        "session_id": state["session_id"],
        "session_state": state["session_state"],
        "reason": reason,
    }


def rpc_health(connected: bool | None = None) -> dict:
    """Recent-CARLA-call + tick-liveness health for /health.

    ``connected`` lets the caller pass the already-probed ``status()["connected"]``
    (main.py does) so /health does not probe the simulator twice.
    """
    now = time.time()
    with _rpc_lock:
        state = dict(_rpc_state)
    tick = tick_health()

    def age(ts):
        return None if ts is None else round(now - ts, 2)

    if connected is None:
        try:
            connected = status().get("connected")
        except Exception:  # noqa: BLE001
            connected = None

    reasons: list[str] = []
    if tick["reason"]:
        reasons.append(tick["reason"])
    if connected is False:
        detail = (_status or {}).get("error")
        reasons.append("not connected to the simulator"
                       + (f": {detail}" if detail else ""))
    # Nothing calls record_rpc() while no session is ticking, so a single
    # timeout (a hang, a map load that ran out of time) would otherwise keep
    # /health red forever -- including while the backend sits idle, which the
    # D3 brief forbids. A connectivity probe is a real CARLA call, so a probe
    # that succeeded *after* the last timeout ended the streak. The legacy
    # `consecutive_timeouts` field keeps its own meaning (what record_rpc saw);
    # this new flag is the one `healthy` consults.
    streak_broken = bool(
        state["consecutive_timeouts"]
        and connected is True
        and state["last_timeout_at"] is not None
        and _status_at > state["last_timeout_at"]
    )
    if state["consecutive_timeouts"] > 0 and not streak_broken:
        reasons.append(f"{state['consecutive_timeouts']} consecutive CARLA call "
                       f"timeout(s) since the last success")

    healthy = (connected is not False
               and not tick["stalled"]
               and (state["consecutive_timeouts"] == 0 or streak_broken))
    # `last_error` does not become a reason on its own: it can be stale (a
    # five-minute-old map-load timeout) and a reason printed next to
    # `"healthy": true` reads like a contradiction. It keeps its own field
    # either way; as a last resort it only explains an already-unhealthy verdict.
    if not healthy and not reasons and state["last_error"]:
        reasons.append(f"last CARLA call failed: {state['last_error']}")

    return {
        # `healthy` keeps its old meaning (recent calls are not timing out) and
        # gains the two cases it could not see before: a tick thread that stopped
        # ticking while a session is running, and a simulator nothing answers
        # from. Existing fields below keep their meaning -- only added ones.
        "healthy": healthy,
        "reason": "; ".join(reasons) if reasons else None,
        "reasons": reasons,
        "connected": connected,
        "consecutive_timeouts": state["consecutive_timeouts"],
        "timeout_streak_broken": streak_broken,
        "total_timeouts": state["total_timeouts"],
        "total_calls": state["total_calls"],
        "seconds_since_last_success": age(state["last_success_at"]),
        "seconds_since_last_timeout": age(state["last_timeout_at"]),
        "last_success_at": state["last_success_at"],
        "last_timeout_at": state["last_timeout_at"],
        "last_error": state["last_error"],
        "tick_state": tick["tick_state"],
        "stalled": tick["stalled"],
        "seconds_since_last_tick": tick["seconds_since_last_tick"],
        "last_tick_at": tick["last_tick_at"],
        "expected_tick_period": tick["expected_tick_period"],
        "tick_stall_threshold": tick["tick_stall_threshold"],
        "session_id": tick["session_id"],
        "session_state": tick["session_state"],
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

