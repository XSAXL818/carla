"""Statement 1: Town01 x 4 presets — preview, spawn pose, real run.

Sequential on purpose: the editor is a singleton and two concurrent load_world
calls collide (the panel's own preview_map has the same constraint).
"""
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:8765"
OUT = r"C:\Temp\acc-maps-hz"
PY = r"C:\SoftWare\MiniConda\envs\chat_carla\python.exe"
PRESETS = ["loop", "arterial", "cross", "turns"]


def cfg(map_name, preset):
    return {
        "schema_version": 1,
        "map": map_name,
        "ego": {"blueprint": "vehicle.tesla.model3"},
        "route": {"source": "preset", "preset_id": preset},
        "weather": {"preset": "ClearNoon"},
        "traffic": {"preset": "light", "vehicles": 4, "walkers": 0},
        "algorithm": {"id": "carla.behavior",
                      "params": {"behavior": "normal", "target_speed_kmh": 50}},
        "run": {"sync_mode": True, "fixed_delta_seconds": 0.05,
                "record": False, "max_duration_s": 120},
    }


def call(method, path, body=None, timeout=60):
    url = BASE + path
    data = None
    headers = {}
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    t = time.strftime("%Y-%m-%dT%H:%M:%S")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            payload = resp.read().decode("utf-8")
            return {"at": t, "status": resp.status,
                    "json": json.loads(payload) if payload else None}
    except urllib.error.HTTPError as exc:
        body_txt = exc.read().decode("utf-8", "replace")
        return {"at": t, "status": exc.code, "error": body_txt}
    except Exception as exc:  # noqa: BLE001
        return {"at": t, "status": None, "error": repr(exc)}


def status():
    r = call("GET", "/sessions/current")
    return r.get("json") or {"state": "unreachable", "raw": r}


def wait_state(want, timeout_s, trace, label):
    """Poll until state is in `want` (set) or an error/terminal state shows up."""
    t0 = time.time()
    last = None
    while time.time() - t0 < timeout_s:
        s = status()
        st = s.get("state")
        if st != last:
            trace.append({"at": time.strftime("%Y-%m-%dT%H:%M:%S"),
                          "elapsed_s": round(time.time() - t0, 1),
                          "state": st, "tick": s.get("tick"),
                          "error": s.get("error")})
            last = st
        if st in want:
            return s
        if st in ("error", "stopped") and st not in want:
            return s
        time.sleep(2)
    return status()


def measure(seconds, out_name, label):
    path = os.path.join(OUT, out_name)
    proc = subprocess.run([PY, os.path.join(OUT, "measure_ticks.py"),
                           str(seconds), path, label],
                          capture_output=True, text=True)
    try:
        with open(path, "r", encoding="utf-8") as fh:
            data = json.load(fh)
    except Exception:  # noqa: BLE001
        data = {"error": "no measurement", "stdout": proc.stdout, "stderr": proc.stderr}
    data["stdout"] = proc.stdout.strip().splitlines()[-12:]
    return data


def one(map_name, preset):
    rec = {"map": map_name, "preset": preset,
           "started_at": time.strftime("%Y-%m-%dT%H:%M:%S")}
    trace = []
    rec["preview_post"] = call("POST", "/sessions/preview_map", cfg(map_name, preset))
    s = wait_state({"preview"}, 300, trace, "preview")
    rec["preview_trace"] = trace
    rec["preview_status"] = s
    rec["preview_state"] = s.get("state")
    rec["preview_error"] = s.get("error")
    rec["route"] = s.get("route")
    rec["preview_degraded"] = s.get("preview_degraded")

    if s.get("state") == "preview":
        before = status()
        rec["preview_tick_hz_backend_before"] = {
            "tick": before.get("tick"), "tick_hz": before.get("tick_hz"),
            "target_tick_hz": before.get("target_tick_hz"),
            "measured_tick_hz": before.get("measured_tick_hz")}
        rec["preview_measure"] = measure(
            8, "ticks-%s-%s-preview.json" % (map_name, preset),
            "%s %s preview" % (map_name, preset))
        after = status()
        rec["preview_tick_hz_backend_after"] = {
            "tick": after.get("tick"), "tick_hz": after.get("tick_hz"),
            "target_tick_hz": after.get("target_tick_hz"),
            "measured_tick_hz": after.get("measured_tick_hz")}

        sid = s.get("id")
        rec["start_post"] = call("POST", "/sessions/%s/start" % sid, {})
        trace2 = []
        s2 = wait_state({"running"}, 240, trace2, "running")
        rec["run_trace"] = trace2
        rec["run_state"] = s2.get("state")
        rec["run_error"] = s2.get("error")
        if s2.get("state") == "running":
            time.sleep(8)
            s3 = status()
            rec["run_status_t8"] = s3
            rec["run_tick_delta_8s"] = (s3.get("tick") or 0) - (s2.get("tick") or 0)
            rec["run_simtime_delta_8s"] = round(
                (s3.get("sim_time") or 0) - (s2.get("sim_time") or 0), 3)
            rec["run_ego"] = s3.get("ego")
            rec["run_tick_hz"] = {"tick_hz": s3.get("tick_hz"),
                                  "target": s3.get("target_tick_hz"),
                                  "measured": s3.get("measured_tick_hz")}
            rec["run_measure"] = measure(
                8, "ticks-%s-%s-run.json" % (map_name, preset),
                "%s %s running" % (map_name, preset))
        rec["stop_post"] = call("POST", "/sessions/%s/stop" % sid, {})
        time.sleep(3)
        rec["after_stop_state"] = status().get("state")
    rec["finished_at"] = time.strftime("%Y-%m-%dT%H:%M:%S")
    with open(os.path.join(OUT, "s1-%s-%s.json" % (map_name, preset)),
              "w", encoding="utf-8") as fh:
        json.dump(rec, fh, indent=1, ensure_ascii=False)
    return rec


def main():
    maps = sys.argv[1:] or ["Town01"]
    for m in maps:
        for p in PRESETS:
            r = one(m, p)
            print(json.dumps({
                "map": m, "preset": p,
                "preview": r.get("preview_state"), "preview_error": r.get("preview_error"),
                "spawn": (r.get("route") or {}).get("spawn"),
                "plan": (r.get("route") or {}).get("plan"),
                "run": r.get("run_state"), "run_error": r.get("run_error"),
                "run_tick_delta_8s": r.get("run_tick_delta_8s"),
                "run_simtime_delta_8s": r.get("run_simtime_delta_8s"),
                "ego_speed": ((r.get("run_ego") or {}).get("speed_kmh")),
                "chip": r.get("run_tick_hz"),
            }, ensure_ascii=False))
            sys.stdout.flush()


if __name__ == "__main__":
    main()
