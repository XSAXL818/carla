"""Acceptance-24 probe: HTTP behaviour of the three claimed fixes.

Talks to the backend on 127.0.0.1:8765 only (plus a read-only carla client to
verify world state).  Nothing is written into the repo.
"""
from __future__ import annotations

import json
import time
import urllib.error
import urllib.request

import carla

BASE = "http://127.0.0.1:8765"
OBS = carla.Client("127.0.0.1", 2000)
OBS.set_timeout(60.0)


def call(method: str, path: str, body=None, raw: str | None = None, timeout=180.0):
    data = None
    if raw is not None:
        data = raw.encode()
    elif body is not None:
        data = json.dumps(body).encode()
    req = urllib.request.Request(BASE + path, data=data, method=method,
                                 headers={"Content-Type": "application/json"})
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            status, text = resp.status, resp.read().decode()
    except urllib.error.HTTPError as exc:
        status, text = exc.code, exc.read().decode()
    except Exception as exc:  # noqa: BLE001
        status, text = -1, f"{type(exc).__name__}: {exc}"
    elapsed = time.time() - t0
    print(f"  {method} {path}  -> {status}  ({elapsed:.2f}s)")
    print(f"    {text[:600]}")
    return status, text, elapsed


def world_weather():
    w = OBS.get_world().get_weather()
    return {f: getattr(w, f) for f in
            ("cloudiness", "sun_altitude_angle", "sun_azimuth_angle", "precipitation",
             "precipitation_deposits", "wetness", "fog_density", "fog_distance",
             "wind_intensity", "dust_storm")}


def world_settings():
    w = OBS.get_world()
    s = w.get_settings()
    snap = w.get_snapshot()
    return {"synchronous_mode": s.synchronous_mode,
            "fixed_delta_seconds": s.fixed_delta_seconds,
            "substepping": s.substepping,
            "max_substep_delta_time": s.max_substep_delta_time,
            "max_substeps": s.max_substeps,
            "frame": snap.frame, "sim_time": round(snap.timestamp.elapsed_seconds, 3),
            "actor_count": len(w.get_actors())}


print("=" * 78)
print("PART 1 — first entry with weather preset 'custom' and no custom params")
print("=" * 78)
cfg = {"schema_version": 1, "map": "Town10HD",
       "ego": {"blueprint": "vehicle.tesla.model3", "spawn": {"mode": "route_start"}},
       "route": {"source": "preset", "preset_id": "loop"},
       "weather": {"preset": "custom"},
       "traffic": {"preset": "light", "autopilot": True, "seed": 20261126},
       "algorithm": {"id": "carla.behavior", "params": {}},
       "run": {"sync_mode": True, "fixed_delta_seconds": 0.05, "record": True,
               "max_duration_s": 120}}
st, txt, _ = call("POST", "/sessions", cfg)
sid = json.loads(txt)["id"]
print("  session id:", sid)
st, txt, preview_s = call("POST", f"/sessions/{sid}/preview", body={})
print("  preview elapsed: %.2fs" % preview_s)
st, txt, _ = call("GET", f"/sessions/{sid}/plan.json")
plan = json.loads(txt)
print("  plan stats:", json.dumps(plan["stats"], ensure_ascii=False))
st, txt, _ = call("GET", f"/sessions/{sid}/events.json")
try:
    events = json.loads(txt)
except Exception:  # noqa: BLE001
    events = txt
print("  events:", json.dumps(events, ensure_ascii=False)[:900])
ww = world_weather()
print("  world weather after 'custom' with no params:", json.dumps(ww, ensure_ascii=False))
print("  equals ClearNoon (cloudiness 5, sun_alt 45, fog 2, wind 10, rest 0):",
      abs(ww["cloudiness"] - 5.0) < 1e-6 and abs(ww["sun_altitude_angle"] - 45.0) < 1e-6
      and abs(ww["fog_density"] - 2.0) < 1e-6 and abs(ww["wind_intensity"] - 10.0) < 1e-6)

print()
print("=" * 78)
print("PART 2 — weather validation over HTTP")
print("=" * 78)
cases = [
    ("custom, no custom key (panel click shape)", {"preset": "custom"}),
    ("custom, empty custom object", {"preset": "custom", "custom": {}}),
    ("custom, unknown field", {"preset": "custom", "custom": {"cloudines": 0.5}}),
    ("custom, non-numeric value", {"preset": "custom", "custom": {"cloudiness": "abc"}}),
    ("custom, out-of-range value (500%)", {"preset": "custom", "custom": {"cloudiness": 500}}),
    ("custom, negative sun altitude (-500)", {"preset": "custom",
                                              "custom": {"sun_altitude_angle": -500}}),
    ("unknown preset", {"preset": "Bogus"}),
    ("known preset (control)", {"preset": "ClearNoon"}),
]
for label, body in cases:
    print(f"-- {label}: {json.dumps(body)}")
    st, txt, _ = call("POST", f"/sessions/{sid}/weather", body)
raw_nan = '{"preset":"custom","custom":{"cloudiness":NaN}}'
print("-- custom, NaN (raw JSON literal):", raw_nan)
call("POST", f"/sessions/{sid}/weather", raw=raw_nan)
raw_inf = '{"preset":"custom","custom":{"cloudiness":1e999}}'
print("-- custom, 1e999 (parses to inf):", raw_inf)
call("POST", f"/sessions/{sid}/weather", raw=raw_inf)
print("-- weather readback after the rejects (should still be ClearNoon-ish):",
      json.dumps(world_weather(), ensure_ascii=False))

print()
print("=" * 78)
print("PART 3 — readiness gate on a route that can never resolve (bogus road id)")
print("=" * 78)
call("POST", f"/sessions/{sid}/destroy", body={})
cfg2 = dict(cfg)
cfg2["route"] = {"source": "custom",
                 "waypoints": [{"road_id": 99999, "lane_id": -1, "s": 1.0},
                               {"road_id": 99999, "lane_id": -1, "s": 2.0}]}
cfg2["weather"] = {"preset": "ClearNoon"}
st, txt, _ = call("POST", "/sessions", cfg2)
sid2 = json.loads(txt)["id"]
print("  session id:", sid2)
st, txt, gate_s = call("POST", f"/sessions/{sid2}/preview", body={}, timeout=180)
print("  preview elapsed: %.2fs  (pre-gate behaviour was ~0.1 s for the same error)"
      % gate_s)
call("GET", f"/sessions/{sid2}/events.json")
call("POST", f"/sessions/{sid2}/destroy", body={})

print()
print("=" * 78)
print("PART 4 — real runs at 5 Hz and 1 Hz (and 100 Hz) in synchronous mode")
print("=" * 78)


def run_rate(hz: float, dwell_s: float):
    delta = 1.0 / hz
    print(f"-- {hz} Hz  (fixed_delta_seconds={delta})")
    cfg3 = dict(cfg)
    cfg3["weather"] = {"preset": "ClearNoon"}
    cfg3["run"] = {"sync_mode": True, "fixed_delta_seconds": delta, "record": False,
                   "max_duration_s": 60}
    st, txt, _ = call("POST", "/sessions", cfg3)
    sidr = json.loads(txt)["id"]
    call("POST", f"/sessions/{sidr}/preview", body={})
    call("POST", f"/sessions/{sidr}/start", body={})
    time.sleep(1.0)
    before = world_settings()
    print("    settings right after start:", json.dumps(before, ensure_ascii=False))
    time.sleep(dwell_s)
    after = world_settings()
    print("    settings after %.1fs dwell:" % dwell_s, json.dumps(after, ensure_ascii=False))
    print(f"    frames advanced: {after['frame'] - before['frame']}, "
          f"sim_time advanced: {after['sim_time'] - before['sim_time']:.3f}s")
    s = after
    prod_ok = (s["fixed_delta_seconds"] is not None and s["max_substep_delta_time"]
               and s["fixed_delta_seconds"] <= s["max_substep_delta_time"] * s["max_substeps"])
    count_ok = 1 <= (s["max_substeps"] or 0) <= 16
    print(f"    fixed_delta({s['fixed_delta_seconds']}) <= "
          f"max_substep_delta_time({s['max_substep_delta_time']}) * "
          f"max_substeps({s['max_substeps']}) = "
          f"{s['max_substep_delta_time'] * s['max_substeps'] if s['max_substep_delta_time'] else None}: {prod_ok}")
    print(f"    max_substeps in CARLA's [1,16]: {count_ok}")
    call("POST", f"/sessions/{sidr}/stop", body={})
    call("POST", f"/sessions/{sidr}/destroy", body={})
    return sidr


run_rate(5.0, 10.0)
run_rate(1.0, 6.0)
run_rate(100.0, 4.0)
print()
print("done")
