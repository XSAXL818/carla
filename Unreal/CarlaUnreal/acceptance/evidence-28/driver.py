"""Round-28 acceptance driver (read-only product use; writes only into evidence-28).

Usage:
    python driver.py loop <rounds>
    python driver.py stmt3
    python driver.py stmt4
    python driver.py regress
    python driver.py health_anomaly
    python driver.py coldstart
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:8765"
EV = os.path.dirname(os.path.abspath(__file__))
JSONL = os.path.join(EV, "40-rounds.jsonl")
BACKEND_PID_FILE = os.path.join(EV, "10-backend-pid.txt")
MAPS = ["Town10HD", "Town05"]


def backend_pid() -> int:
    with open(BACKEND_PID_FILE) as fh:
        return int(fh.read().strip().split("=")[1])


BPID = backend_pid()


def req(method: str, path: str, body=None, timeout=180.0):
    data = None if body is None else json.dumps(body).encode()
    r = urllib.request.Request(BASE + path, data=data, method=method,
                               headers={"Content-Type": "application/json"})
    t0 = time.perf_counter()
    try:
        with urllib.request.urlopen(r, timeout=timeout) as resp:
            raw = resp.read()
            code = resp.status
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        code = exc.code
    dt = time.perf_counter() - t0
    try:
        payload = json.loads(raw.decode("utf-8"))
    except Exception:
        payload = {"_raw": raw[:400].decode("utf-8", "replace")}
    return code, payload, dt


def status():
    return req("GET", "/sessions/current", timeout=30)[1]


def wait_state(states, timeout=240.0, session_id=None, poll=0.2):
    states = set(states)
    t0 = time.perf_counter()
    last = None
    while time.perf_counter() - t0 < timeout:
        s = status()
        last = s
        if session_id is not None and s.get("id") != session_id:
            return {"ok": False, "why": f"current changed to {s.get('id')}", "status": s,
                    "seconds": time.perf_counter() - t0}
        if s.get("state") in states:
            return {"ok": True, "status": s, "seconds": time.perf_counter() - t0}
        time.sleep(poll)
    return {"ok": False, "why": "timeout", "status": last, "seconds": time.perf_counter() - t0}


def proc_metrics(pids):
    import psutil
    out = {}
    for name, pid in pids.items():
        try:
            p = psutil.Process(pid)
            mi = p.memory_info()
            try:
                handles = p.num_handles()
            except Exception:
                handles = None
            out[name] = {"threads": p.num_threads(), "rss_mb": round(mi.rss / 1e6, 1),
                         "handles": handles, "cpu_s": round(sum(p.cpu_times()), 1) if hasattr(p, "cpu_times") else None}
        except Exception as exc:  # noqa: BLE001
            out[name] = {"error": str(exc)}
    return out


def editor_pid():
    out = subprocess.run(["powershell", "-NoProfile", "-Command",
                          "(Get-Process UnrealEditor -ErrorAction SilentlyContinue | Sort-Object StartTime | Select-Object -First 1).Id"],
                         capture_output=True, text=True)
    txt = out.stdout.strip()
    return int(txt) if txt.isdigit() else None


def susp(action):
    return subprocess.run(["pwsh", "-NoProfile", "-File", SUSP, "-Id", str(EPID), "-Action", action],
                          capture_output=True, text=True)

SUSP = os.path.join(os.path.dirname(os.path.abspath(__file__)), "susp.ps1")
EPID = editor_pid()


def health():
    code, body, dt = req("GET", "/health?force=true", timeout=30)
    rpc = body.get("carla_rpc") or {}
    carla = body.get("carla") or {}
    return {
        "ms": round(dt * 1000),
        "http": code,
        "connected": carla.get("connected"),
        "carla_error": (carla.get("error") or "")[:160],
        "rpc_healthy": rpc.get("healthy"),
        "consecutive_timeouts": rpc.get("consecutive_timeouts"),
        "total_timeouts": rpc.get("total_timeouts"),
        "total_calls": rpc.get("total_calls"),
        "seconds_since_last_success": rpc.get("seconds_since_last_success"),
        "seconds_since_last_timeout": rpc.get("seconds_since_last_timeout"),
        "last_error": (rpc.get("last_error") or "")[:160],
    }


def append(record):
    with open(JSONL, "a", encoding="utf-8") as fh:
        fh.write(json.dumps(record, ensure_ascii=False) + "\n")
        fh.flush()
        os.fsync(fh.fileno())


def sample_sync(seconds=2.0, poll=0.1):
    """Sample /sessions/current right after start; return any sync_lost seen."""
    samples = []
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < seconds:
        s = status()
        samples.append({"t": round(time.perf_counter() - t0, 3), "state": s.get("state"),
                        "sync_mode": s.get("sync_mode"), "sync_lost": s.get("sync_lost"),
                        "detail": (s.get("sync_lost_detail") or "")[:120],
                        "tick": s.get("tick"), "reasserts": s.get("sync_reasserts")})
        time.sleep(poll)
    lost = [x for x in samples if x["sync_lost"]]
    return samples, lost


def preview(map_name, extra=None):
    body = {"map": map_name}
    if extra:
        body.update(extra)
    t0 = time.perf_counter()
    code, payload, dt = req("POST", "/sessions/preview_map", body, timeout=300)
    if code != 200:
        return {"ok": False, "code": code, "body": payload, "post_s": round(dt, 2)}
    sid = payload.get("id")
    w = wait_state({"preview"}, timeout=300, session_id=sid)
    return {"ok": w["ok"], "code": code, "post_s": round(dt, 2), "preview_s": round(w["seconds"], 2),
            "id": sid, "status": w["status"], "why": w.get("why")}


def start(sid):
    code, payload, dt = req("POST", f"/sessions/{sid}/start", None, timeout=180)
    return code, payload, dt


def stop(sid):
    code, payload, dt = req("POST", f"/sessions/{sid}/stop", None, timeout=180)
    return code, payload, dt


def cmd_loop(rounds):
    print(f"loop start rounds={rounds} backend_pid={BPID} editor_pid={EPID}")
    append({"event": "loop_start", "rounds": rounds, "backend_pid": BPID,
            "editor_pid": EPID, "at": time.time()})
    prev_map = None
    for i in range(1, rounds + 1):
        m = MAPS[(i - 1) % len(MAPS)]
        rec = {"round": i, "map": m, "prev_map": prev_map, "at": time.time()}
        h0 = health()
        rec["health_before"] = h0
        pm = proc_metrics({"backend": BPID, "editor": EPID} if EPID else {"backend": BPID})
        rec["proc_before"] = pm
        p = preview(m)
        rec["preview"] = p
        rec["id"] = p.get("id")
        if not p["ok"]:
            rec["error"] = "preview failed"
            append(rec)
            print(f"round {i}: preview FAILED {p}")
            break
        sid = p["id"]
        c, sp, sdt = start(sid)
        rec["start"] = {"code": c, "post_s": round(sdt, 2),
                        "state": (sp or {}).get("state")}
        if c != 200:
            rec["error"] = "start failed"
            rec["start_body"] = sp
            append(rec)
            print(f"round {i}: start FAILED {c} {sp}")
            break
        samples, lost = sample_sync(1.5)
        rec["sync_after_start"] = {"n": len(samples), "lost_any": bool(lost),
                                   "first": samples[0] if samples else None,
                                   "lost_samples": lost[:5]}
        time.sleep(2.0)
        s = status()
        rec["running_status"] = {k: s.get(k) for k in ("state", "sync_mode", "sync_lost", "tick",
                                                       "map", "sync_reasserts", "sim_time")}
        c2, stp, stt = stop(sid)
        w = wait_state({"stopped", "error"}, timeout=180, session_id=sid)
        rec["stop"] = {"code": c2, "post_s": round(stt, 2), "state": (stp or {}).get("state"),
                       "to_stopped_s": round(w["seconds"], 2), "ok": w["ok"],
                       "why": w.get("why"),
                       "final": {k: (w.get("status") or {}).get(k) for k in ("state", "stop_reason", "sync_lost")}}
        h1 = health()
        rec["health_after"] = h1
        pm1 = proc_metrics({"backend": BPID, "editor": EPID} if EPID else {"backend": BPID})
        rec["proc_after"] = pm1
        append(rec)
        print(f"round {i} map={m} preview={p['preview_s']}s start={c} "
              f"stop={rec['stop']['to_stopped_s']}s lost={rec['sync_after_start']['lost_any']} "
              f"threads={pm1['backend']['threads']} rss={pm1['backend']['rss_mb']}MB "
              f"health={h1['ms']}ms rpc_ok={h1['rpc_healthy']}")
        prev_map = m
    append({"event": "loop_end", "at": time.time()})
    print("loop done")


def cmd_stmt3():
    """Two consecutive POST /sessions while a live session is running."""
    out = {"event": "stmt3", "at": time.time()}
    p = preview("Town05")
    out["preview"] = p
    sid = p.get("id")
    if p["ok"]:
        c, sp, _ = start(sid)
        out["start"] = {"code": c, "state": (sp or {}).get("state")}
        time.sleep(3)
    out["before"] = proc_metrics({"backend": BPID})
    out["sessions_before"] = req("GET", "/sessions")[1]
    out["current_before"] = {k: status().get(k) for k in ("id", "state", "map")}
    c1, s1, d1 = req("POST", "/sessions", {"map": "Town05"}, timeout=120)
    out["post1"] = {"code": c1, "seconds": round(d1, 2),
                    "status": {k: (s1 or {}).get(k) for k in ("id", "state", "map", "stop_reason")}}
    time.sleep(0.5)
    c2, s2, d2 = req("POST", "/sessions", {"map": "Town10HD"}, timeout=120)
    out["post2"] = {"code": c2, "seconds": round(d2, 2),
                    "status": {k: (s2 or {}).get(k) for k in ("id", "state", "map", "stop_reason")}}
    time.sleep(1.0)
    out["sessions_after"] = req("GET", "/sessions")[1]
    out["current_after"] = {k: status().get(k) for k in ("id", "state", "map", "stop_reason")}
    out["after"] = proc_metrics({"backend": BPID})
    old = sid
    if old:
        out["old_session_get"] = req("GET", f"/sessions/{old}")[1]
        out["old_session_get"] = {k: out["old_session_get"].get(k) for k in
                                  ("id", "state", "stop_reason", "map", "tick", "sync_lost")}
    append(out)
    print(json.dumps(out, ensure_ascii=False, indent=1)[:4000])


def cmd_stmt4():
    """Immediate post-/start sync sampling + a real desync via Suspend-Process."""
    out = {"event": "stmt4", "at": time.time()}
    p = preview("Town05")
    out["preview"] = p
    sid = p.get("id")
    if not p["ok"]:
        append(out)
        print(out)
        return
    t0 = time.perf_counter()
    c, sp, sdt = start(sid)
    samples, lost = sample_sync(2.0)
    out["start"] = {"code": c, "post_s": round(sdt, 2), "state": (sp or {}).get("state")}
    out["first_2s"] = {"n": len(samples), "lost_any": bool(lost), "samples": samples}
    out["events_after_start"] = req("GET", f"/sessions/{sid}/events.json")[1]
    # real desync: freeze the simulator process for ~6 s
    out["editor_pid"] = EPID
    susp("suspend")
    t_sus = time.time()
    desync = []
    for i in range(12):
        time.sleep(1.0)
        s = status()
        desync.append({"t": round(time.time() - t_sus, 2), "state": s.get("state"),
                       "sync_mode": s.get("sync_mode"), "sync_lost": s.get("sync_lost"),
                       "detail": (s.get("sync_lost_detail") or "")[:160],
                       "reasserts": s.get("sync_reasserts")})
    out["while_suspended"] = desync
    out["health_while_suspended"] = health()
    susp("resume")
    t_res = time.time()
    recover = []
    for i in range(30):
        time.sleep(1.0)
        s = status()
        recover.append({"t": round(time.time() - t_res, 2), "state": s.get("state"),
                        "sync_mode": s.get("sync_mode"), "sync_lost": s.get("sync_lost"),
                        "reasserts": s.get("sync_reasserts")})
        if recover[-1]["sync_lost"] is False and recover[-1]["sync_mode"] is True:
            break
    out["after_resume"] = recover
    out["health_after_resume"] = health()
    out["events_after_resume"] = req("GET", f"/sessions/{sid}/events.json")[1]
    out["final"] = {k: status().get(k) for k in ("state", "sync_mode", "sync_lost", "tick")}
    stop(sid)
    append(out)
    print(json.dumps(out, ensure_ascii=False, indent=1)[:6000])


def cmd_health_anomaly():
    """Freeze the simulator and watch /health; resume and watch it recover."""
    out = {"event": "health_anomaly", "at": time.time(), "editor_pid": EPID}
    p = preview("Town05")
    out["preview"] = p
    sid = p.get("id")
    if p["ok"]:
        start(sid)
        time.sleep(2)
    out["health_normal"] = health()
    out["susp_probe"] = susp("suspend").stdout.strip()
    t_sus = time.time()
    downs = []
    for i in range(10):
        time.sleep(1.0)
        downs.append({"t": round(time.time() - t_sus, 2), "health": health()})
    out["while_suspended"] = downs
    out["resume_probe"] = susp("resume").stdout.strip()
    t_res = time.time()
    ups = []
    for i in range(30):
        time.sleep(1.0)
        h = health()
        ups.append({"t": round(time.time() - t_res, 2), "health": h})
        if h["connected"] and h["rpc_healthy"]:
            break
    out["after_resume"] = ups
    if sid:
        stop(sid)
    append(out)
    print(json.dumps(out, ensure_ascii=False, indent=1)[:8000])


def cmd_regress():
    out = {"event": "regress", "at": time.time()}
    p = preview("Town05")
    out["preview"] = p
    sid = p.get("id")
    if not p["ok"]:
        append(out)
        print(out)
        return
    before = status()
    out["before_invalid"] = {k: before.get(k) for k in ("id", "state", "map")}
    c, b, d = req("POST", "/sessions/preview_map", {"map": "Town99"}, timeout=60)
    out["invalid_map"] = {"code": c, "body": b, "seconds": round(d, 2)}
    after = status()
    out["after_invalid"] = {k: after.get(k) for k in ("id", "state", "map")}
    # weather: applied preset, custom block, invalid preset
    out["weather_clear"] = req("POST", f"/sessions/{sid}/weather", {"preset": "ClearNoon"}, timeout=60)[:2]
    out["weather_rain"] = req("POST", f"/sessions/{sid}/weather", {"preset": "MidRainSunset"}, timeout=60)[:2]
    out["weather_custom"] = req("POST", f"/sessions/{sid}/weather",
                                {"preset": "ClearNoon",
                                 "custom": {"cloudiness": 55.0, "precipitation": 20.0}}, timeout=60)[:2]
    out["weather_invalid"] = req("POST", f"/sessions/{sid}/weather", {"preset": "BogusWeather"}, timeout=60)[:2]
    out["after_weather"] = {k: status().get(k) for k in ("id", "state", "map", "weather")}
    stop(sid)
    append(out)
    print(json.dumps(out, ensure_ascii=False, indent=1)[:6000])


if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "loop"
    if mode == "loop":
        cmd_loop(int(sys.argv[2]) if len(sys.argv) > 2 else 30)
    elif mode == "stmt3":
        cmd_stmt3()
    elif mode == "stmt4":
        cmd_stmt4()
    elif mode == "health_anomaly":
        cmd_health_anomaly()
    elif mode == "regress":
        cmd_regress()
    else:
        print("unknown mode", mode)



