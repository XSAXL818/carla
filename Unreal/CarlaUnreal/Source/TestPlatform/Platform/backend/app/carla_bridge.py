"""Lazy CARLA client probe.

The configuration endpoints must work with the simulator closed (the UI is often
opened before the world is running), so every CARLA touch is guarded and the
result is cached briefly instead of blocking a request.
"""
from __future__ import annotations

import importlib.metadata as _importlib_metadata
import os
import socket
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
# Separate from _lock on purpose: a probe can block for as long as the
# simulator takes to answer (one second, or much longer when the port is
# listening but the world is still loading). _lock therefore only ever guards
# the cached fields, and nobody ever waits behind a probe they did not start.
_probe_lock = threading.Lock()
# Set once the stderr filter is installed (see install_stderr_filter).
_stderr_filter_installed = False
_client = None
_client_target: tuple[str, int] | None = None
_client_created_count = 0
_client_reused_count = 0
_status: dict | None = None
_status_at = 0.0
_probe_started_at = 0.0
_TTL = 5.0
# D3: how long one world query may block. It is also the longest this process
# can freeze (a CARLA call holds the GIL for its whole timeout), so it stays
# under the 2 s the panel is willing to wait; a live editor answers in a few ms,
# a wedged client cannot answer at all and is reported as wedged instead.
WORLD_PROBE_TIMEOUT_S = 1.5

# Watchdog that notices a simulator appearing after the backend is already up.
# The cheap TCP precheck runs on every tick; a full handshake runs at most once
# per WATCH_PROBE_INTERVAL_S while the port is open, which is what the startup
# path relies on to stay under "one retry per five seconds".
WATCH_INTERVAL_S = 1.0
WATCH_PROBE_INTERVAL_S = 5.0
_watch_lock = threading.Lock()
_watch_started = False
_watch_state: dict = {"last_probe_at": 0.0, "ticks": 0}
_disconnect_callbacks: list = []


def register_disconnect_callback(fn) -> None:
    """Register a callback invoked when CARLA's RPC port closes after being connected."""
    with _watch_lock:
        if fn not in _disconnect_callbacks:
            _disconnect_callbacks.append(fn)
# The boot-time "clear a stale synchronous mode" attempt used to run
# unconditionally at startup, where it could hold the GIL for its own timeout.
# It now rides on the watchdog: only once a simulator is actually there, at most
# a few times, because the first attempt can land while the map is still loading.
_boot_reset_attempts = 0
BOOT_RESET_MAX_ATTEMPTS = 3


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


# The native client library prints a three-line WARNING whenever its own
# version string differs from the simulator's -- and it compares the strings
# *exactly*. The simulator side of this build reports "1.0-1fd066f84-dirty"
# (a git-describe string, dirty included) while the installed wheel reports
# "1.0", so every single connect printed:
#
#   WARNING: Version mismatch detected: You are trying to connect to a
#            simulator that might be incompatible with this API
#   WARNING: Client API version     = 1.0
#   WARNING: Simulator API version  = 1.0-1fd066f84-dirty
#
# The two sides are the same code and the backend checks the versions itself,
# by major version (see version_check), so the warning is pure noise -- and
# the backend connects repeatedly, so it repeats. These markers are dropped
# from whatever the library writes while a client is being built.
_VERSION_NOISE_MARKERS = (
    "WARNING: Version mismatch detected",
    "WARNING: Client API version",
    "WARNING: Simulator API version",
)


def _is_version_noise(raw: bytes) -> bool:
    """True for a line of the version-mismatch block."""
    text = raw.decode("utf-8", errors="replace")
    return any(marker in text for marker in _VERSION_NOISE_MARKERS)


def _pump_stderr(read_fd: int, write_fd: int) -> None:
    """Forward stderr, minus the version-mismatch block, to write_fd.

    A write that fails (the operator's terminal closed) must not kill this
    thread: fd 2 would still point at the pipe, whose buffer fills up, and
    from then on every write the process makes to stderr would block for
    ever. So a failed write restores fd 2 to the original stderr and stops
    filtering instead.
    """
    with os.fdopen(read_fd, "rb", 0) as stream:
        for raw in iter(stream.readline, b""):
            if _is_version_noise(raw):
                continue
            try:
                os.write(write_fd, raw)
            except OSError:
                # The real stderr is gone: put it back and let the rest of
                # the process write to it directly.
                try:
                    os.dup2(write_fd, 2)
                except OSError:
                    pass
                return


def install_stderr_filter() -> bool:
    """Route the process's stderr through a filter that drops that block.

    The warning is not printed by the connect: the native library prints it
    from get_world(), the first time a client asks for the world. Every
    later world query would print it again, so filtering one connect window
    would only hide the first occurrence. The filter is therefore installed
    once, for the whole process: stderr is redirected into a pipe and a small
    thread forwards everything except that three-line block to the real
    stderr. Nothing else is discarded -- a failed handshake, an OpenDRIVE
    parse error, uvicorn's own log lines all still reach the terminal.
    """
    global _stderr_filter_installed
    if _stderr_filter_installed:
        return True
    try:
        read_fd, write_fd = os.pipe()
        saved = os.dup(2)
    except OSError:
        return False
    os.dup2(write_fd, 2)
    os.close(write_fd)
    _stderr_filter_installed = True
    threading.Thread(target=_pump_stderr, args=(read_fd, saved),
                     name="stderr-filter", daemon=True).start()
    return True


def make_client(host: str, port: int, timeout: float | None = None):
    """Build a carla.Client (the version warning is filtered out globally)."""
    if carla is None:
        raise RuntimeError(f"carla package unavailable: {_import_error}")
    client = carla.Client(host, port)
    if timeout is not None:
        client.set_timeout(timeout)
    return client


def _query_probe_client(client, base_result: dict) -> dict:
    """Query versions and world on a candidate CARLA client."""
    result = dict(base_result)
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
    # D3: a handshake is not a world. `get_server_version()` answers on a
    # client whose world stream is stuck, which is how a backend reported
    # "connected" while every load_world timed out (126 s / 30 s / 47 s) and
    # a brand-new client in another process read the world in 0.0 s. So the
    # probe asks the same question a session asks -- give me the world -- and
    # only a world that answers keeps `connected` true.
    world_started = time.monotonic()
    try:
        client.get_world()
    except Exception as exc:  # noqa: BLE001
        result.update({
            "connected": False,
            "rpc_handshake": "ok",
            "world_query": "failed",
            "world_query_ms": round(
                (time.monotonic() - world_started) * 1000.0, 1),
            "world_query_error": str(exc),
            "error": (
                "模拟器握手正常，但读不到世界（世界查询失败："
                f"{exc}）；客户端已失效，需要重建"),
        })
        return result
    result.update({
        "rpc_handshake": "ok",
        "world_query": "ok",
        "world_query_ms": round((time.monotonic() - world_started) * 1000.0, 1),
    })
    return result


def _probe() -> dict:
    global _client, _client_target, _client_created_count, _client_reused_count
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
    # A CARLA call is not merely slow, it holds the GIL: the pybind11 binding
    # does not release it, so a client call that waits out its timeout freezes
    # every other thread in this process -- including uvicorn's startup handler
    # and /health. On a machine that drops the SYN of a closed port that wait is
    # the full timeout, which is how a backend with no simulator to talk to used
    # to spend seconds "starting". Ask the socket first; it is 0.3 s and it is
    # released while it waits.
    if not port_open():
        _client = None
        _client_target = None
        result["port_open"] = False
        result["error"] = (
            f"CARLA 未运行：{paths.CARLA_HOST}:{paths.CARLA_PORT} 上没有监听"
            "（先启动模拟器）")
        return result
    result["port_open"] = True
    target = (paths.CARLA_HOST, paths.CARLA_PORT)
    if _client is not None and _client_target == target:
        try:
            _client.set_timeout(WORLD_PROBE_TIMEOUT_S)
            reused = _query_probe_client(_client, result)
            if reused.get("connected"):
                _client_reused_count += 1
                return reused
        except Exception:  # noqa: BLE001
            pass
        _client = None
        _client_target = None
    try:
        client = make_client(paths.CARLA_HOST, paths.CARLA_PORT,
                               WORLD_PROBE_TIMEOUT_S)
        _client_created_count += 1
        fresh = _query_probe_client(client, result)
        if fresh.get("connected"):
            _client = client
            _client_target = target
        else:
            _client = None
            _client_target = None
        return fresh
    except Exception as exc:
        _client = None
        _client_target = None
        result["error"] = str(exc)
        return result


def port_open(host: str | None = None, port: int | None = None,
              timeout: float = 0.3) -> bool:
    """True when something listens on the RPC port (no CARLA call made).

    A closed port is the common case (backend up, simulator not started yet) and
    normally costs one refused connection, while a *full* probe against a port
    that is open but not answering costs the client timeout. Every caller that
    only needs "is CARLA there at all" should ask this first.

    The timeout is short and explicit because a closed port is not always
    refused: on a machine where something drops the SYN (firewall, a half-dead
    listener) the connect itself waits out the timeout, so the default has to be
    small enough for a poller to use it every second.
    """
    try:
        with socket.create_connection(
                (host or paths.CARLA_HOST, port or paths.CARLA_PORT),
                timeout=timeout):
            return True
    except OSError:
        return False


def _unknown() -> dict:
    """Status shape for "no answer yet", used where a real result is missing."""
    return {
        "connected": False,
        "host": paths.CARLA_HOST,
        "port": paths.CARLA_PORT,
        "client_version": "",
        "client_package_version": _package_version(),
        "pending": True,
        "error": None,
    }


def _fresh() -> dict | None:
    """Cached status while it is younger than _TTL, else None."""
    with _lock:
        if _status is not None and (time.time() - _status_at) < _TTL:
            return _status
        return None


def _last() -> dict | None:
    """Cached status whatever its age (None when nothing was probed yet)."""
    with _lock:
        return _status


def _status_stamp() -> float:
    """When the cached status was written (0.0 when there is none)."""
    with _lock:
        return _status_at


def _unconfirmed(reason: str) -> dict:
    """The previous status, downgraded to "could not confirm just now".

    Keeps ``last_known_connected`` so a UI can say "was connected" without
    pretending the connection is still good (D3).
    """
    stale = dict(_last() or _unknown())
    stale["last_known_connected"] = stale.get("connected")
    stale["connected"] = False
    stale["pending"] = True
    stale["probe_timeout"] = True
    stale["error"] = reason
    return stale


def _probe_inflight_s() -> float:
    """How long the probe that holds the lock has been running (0 when none)."""
    started = _probe_started_at
    return 0.0 if not started else time.time() - started


def status(force: bool = False) -> dict:
    global _status, _status_at, _probe_started_at
    if not force:
        cached = _fresh()
        if cached is not None:
            return cached
    # Whoever is already probing owns the answer. Queueing behind it would put
    # the SIMULATOR's latency on /health, which is exactly how a hanging CARLA
    # turned into a hanging backend. But an overdue probe means the cached
    # answer is stale evidence, not a current fact -- so downgrade it rather
    # than repeat "connected" while the world is unreadable (D3).
    if not _probe_lock.acquire(blocking=False):
        if _probe_inflight_s() > HEALTH_PROBE_BUDGET_S:
            return _unconfirmed(
                f"世界查询已进行 {_probe_inflight_s():.1f} 秒仍未返回，无法确认连接")
        return _last() or _unknown()
    try:
        if not force:
            cached = _fresh()
            if cached is not None:
                return cached
        _probe_started_at = time.time()
        result = _probe()
        with _lock:
            _status = result
            _status_at = time.time()
        return result
    finally:
        _probe_started_at = 0.0
        _probe_lock.release()


def status_bounded(budget: float = 2.0) -> dict:
    """status(force=True), but never blocks longer than `budget` seconds.

    Backend startup needs an answer fast and must not care whether the
    simulator is there: the probe runs in a daemon thread, and if it has not
    finished within `budget` the caller gets a ``"pending": True`` status (no
    connection, no error text) while the thread keeps running and fills the
    cache for the next request. This is what keeps uvicorn's startup hook under
    the panel's patience even when CARLA is wedged rather than merely absent.
    """
    done = threading.Event()

    def run() -> None:
        try:
            status(force=True)
        finally:
            done.set()

    threading.Thread(target=run, name="carla-probe-bounded", daemon=True).start()
    if done.wait(budget):
        return _fresh() or _last() or _unknown()
    # Not answered in time. The probe keeps running and will fill the cache for
    # the next request, but *this* answer may not repeat the previous "connected":
    # D3's failure mode was exactly that -- /health kept saying connected (and the
    # panel kept showing 已连接) while every preview timed out, because a stale
    # green answer was preferred over "we could not confirm". A probe that cannot
    # read the world within `budget` means the world is not readable right now.
    return _unconfirmed(
        f"模拟器 {budget:.1f} 秒内没有应答（世界查询未在预算内返回），无法确认连接")


# Ceiling for one HTTP request's CARLA probe. Long enough for a healthy
# handshake (~0.1 s locally) with room for a busy simulator, short enough that a
# wedged one cannot hold an HTTP response open.
HEALTH_PROBE_BUDGET_S = 1.5


def health_status(force: bool = False) -> dict:
    """Status for an HTTP request: cached when possible, never unbounded.

    ``force`` keeps its meaning ("re-probe instead of using the cache"); what
    changed is that the re-probe is bounded, so ``/health`` answers on time even
    when the simulator does not.
    """
    if not force:
        cached = _fresh()
        if cached is not None:
            return cached
    return status_bounded(HEALTH_PROBE_BUDGET_S)


def start_watcher() -> bool:
    """Start the daemon that retries the handshake while CARLA is down.

    Returns True when this call started the thread (False when it was already
    running). The watcher is what makes "start the backend first, start CARLA
    afterwards" recover without restarting anything: the panel keeps asking
    /health, and this thread turns the connection on within one probe interval
    of the RPC port opening.
    """
    global _watch_started
    with _watch_lock:
        if _watch_started:
            return False
        _watch_started = True
    thread = threading.Thread(target=_watch_loop, name="carla-watcher",
                              daemon=True)
    thread.start()
    return True


def watcher_running() -> bool:
    with _watch_lock:
        return _watch_started


def _watch_loop() -> None:
    while True:
        time.sleep(WATCH_INTERVAL_S)
        try:
            _watch_tick()
        except Exception:  # noqa: BLE001 - a watchdog must never die
            pass


def _watch_tick() -> None:
    global _boot_reset_attempts, _client, _client_target, _status, _status_at
    _watch_state["ticks"] += 1
    if not port_open():
        # Simulator closed or restarted: immediately invalidate the cached
        # probe client and notify session_runner so no HTTP poll ever touches
        # dangling LibCarla C++ handles from a dead UE process.
        had_connection = False
        with _lock:
            was_connected = bool(_status and _status.get("connected"))
            if was_connected or _client is not None:
                had_connection = True
                _client = None
                _client_target = None
                if _status is not None:
                    _status = dict(_status)
                    _status["connected"] = False
                    _status["error"] = "模拟器已关闭或正在重启，等待重新连接"
                    _status_at = time.time()
        if had_connection:
            _boot_reset_attempts = 0
            with _watch_lock:
                callbacks = list(_disconnect_callbacks)
            for cb in callbacks:
                try:
                    cb()
                except Exception:  # noqa: BLE001
                    pass
        return
    last = _last()
    if last is not None and last.get("connected"):
        # Connected: the 5 s cache TTL is enough to notice a simulator going
        # away, and there is nothing to accelerate.
        _boot_reset_once()
        return
    now = time.time()
    if now - _watch_state["last_probe_at"] < WATCH_PROBE_INTERVAL_S:
        return
    before = _status_stamp()
    result = status(force=True)
    # Only a probe that actually ran consumes the interval: when another caller
    # already held the probe lock this tick was a no-op, and the next one should
    # try again instead of waiting out a throttle it never used.
    if _status_stamp() != before:
        _watch_state["last_probe_at"] = now
        result["watch_probe_at"] = now
    if result.get("connected"):
        _boot_reset_once()


def _boot_reset_once() -> None:
    """Clear a stale synchronous mode the first few times we see a simulator.

    A crashed backend can leave the world synchronous with nobody ticking it.
    Retries are bounded because the first attempt often lands while the map is
    still loading and times out.
    """
    global _boot_reset_attempts
    if _boot_reset_attempts >= BOOT_RESET_MAX_ATTEMPTS:
        return
    _boot_reset_attempts += 1
    reset_settings()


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
    global _status, _status_at, _client, _client_target
    with _lock:
        _status = None
        _status_at = 0.0
        _client = None
        _client_target = None
    # "Probe now" must not inherit the watcher's throttle, or a caller that
    # resets right after a watcher probe would wait out the interval.
    _watch_state["last_probe_at"] = 0.0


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


def rpc_evidence(window: float = 120.0) -> dict:
    """What the recent CARLA calls say about the client, as of now.

    D3's wedged client left exactly one piece of durable evidence: calls it made
    timed out. Everything else kept looking healthy -- ``get_server_version()``
    is answered from the client's cached version string, and ``get_world()``
    returns a proxy the client already holds -- so the timing of failures, not
    another probe, is what tells the runtime to rebuild.

    Returns ``timeout_age`` (seconds since the last timeout, None when there is
    none or it is older than ``window``) and ``success_after_timeout`` (True when
    a *real* call succeeded after that timeout, which is what makes the timeout
    stale evidence rather than a current verdict).
    """
    with _rpc_lock:
        timeout_at = _rpc_state.get("last_timeout_at")
        success_at = _rpc_state.get("last_success_at")
    if not timeout_at:
        return {"timeout_age": None, "success_after_timeout": False}
    age = time.time() - timeout_at
    return {
        "timeout_age": age if 0.0 <= age <= window else None,
        "success_after_timeout": bool(success_at and success_at > timeout_at),
    }


def recent_timeout_window(window: float = 120.0) -> float | None:
    """Seconds since the last CARLA timeout, when it falls inside ``window``."""
    return rpc_evidence(window)["timeout_age"]


def last_status() -> dict | None:
    """The cached probe result, whatever its age — never probes, never blocks."""
    return _last()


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
# paused preview and a preview running slower than it asked for are both
# normal, and a stopped/created/error session must never look hung.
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

def reset_settings(timeout: float = 1.0) -> bool:
    """Force the simulator back into asynchronous mode.

    Used at backend startup: if a previous run crashed while the world was in
    synchronous mode, no one ticks it any more and every client call times out
    until the settings are cleared.

    Gated on the port being open, and on a one-second client timeout, because
    these calls hold the GIL (see ``_probe``): a five-second wait against a
    simulator that is still loading the map froze every other thread, startup
    included, for five seconds -- for a reset the world did not even need yet.
    A failure is retried, not remembered: the watchdog calls this again once a
    later probe reports connected.
    """
    if not port_open():
        return False
    try:
        import carla  # noqa: PLC0415

        client = make_client(paths.CARLA_HOST, paths.CARLA_PORT, timeout)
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

