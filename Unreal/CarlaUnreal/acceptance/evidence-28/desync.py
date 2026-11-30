"""Statement 4: false 'sync lost' at /start, and does a REAL desync still get reported?

Real desync is produced by an out-of-band settings overwrite: a second CARLA client
flips the running world to asynchronous mode with fixed_delta_seconds=0, which is
exactly the situation the session's sync watch is supposed to notice.
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import driver as d

import carla

out = {"event": "stmt4_desync", "at": time.time(), "editor_pid": d.EPID}

# --- 0. leftovers from the superseded sessions (statement 3 resource release)
c = carla.Client("127.0.0.1", 2000)
c.set_timeout(20.0)
w = c.get_world()
acts = list(w.get_actors())
veh = [a for a in acts if a.type_id.startswith("vehicle.")]
wlk = [a for a in acts if a.type_id.startswith("walker.")]
out["actors_before"] = {"total": len(acts), "vehicles": len(veh), "walkers": len(wlk),
                        "vehicle_roles": sorted({a.attributes.get("role_name", "") for a in veh})[:10]}

# --- 1. false-alarm sampling right after /start
p = d.preview("Town05")
out["preview"] = {"ok": p["ok"], "secs": p["preview_s"], "id": p["id"]}
sid = p["id"]
if not p["ok"]:
    d.append(out); print(json.dumps(out, ensure_ascii=False, indent=1)); sys.exit(0)

t_start = time.perf_counter()
code, sp, _ = d.start(sid)
out["start"] = {"code": code, "state": (sp or {}).get("state"), "secs": round(time.perf_counter() - t_start, 2)}
dense = []
t0 = time.perf_counter()
while time.perf_counter() - t0 < 3.0:
    s = d.status()
    dense.append({"t": round(time.perf_counter() - t0, 2), "state": s.get("state"),
                  "sync_mode": s.get("sync_mode"), "sync_lost": s.get("sync_lost"),
                  "detail": (s.get("sync_lost_detail") or "")[:120],
                  "tick": s.get("tick"), "reasserts": s.get("sync_reasserts")})
    time.sleep(0.1)
out["first_3s"] = {"n": len(dense), "lost_any": any(x["sync_lost"] for x in dense),
                   "sync_mode_false_any": any(x["sync_mode"] is False for x in dense),
                   "samples": dense}

# --- 2. real desync: second client drops the world to async / no fixed delta
try:
    ws = w.get_settings()
    out["settings_before"] = {"synchronous_mode": ws.synchronous_mode,
                              "fixed_delta_seconds": ws.fixed_delta_seconds,
                              "no_rendering_mode": ws.no_rendering_mode}
    ws.synchronous_mode = False
    ws.fixed_delta_seconds = 0.0
    w.apply_settings(ws)
    out["settings_flip"] = "ok"
except Exception as e:  # noqa: BLE001
    out["settings_flip"] = "failed: %r" % (e,)

t1 = time.perf_counter()
during = []
while time.perf_counter() - t1 < 8.0:
    s = d.status()
    during.append({"t": round(time.perf_counter() - t1, 2), "state": s.get("state"),
                   "sync_mode": s.get("sync_mode"), "sync_lost": s.get("sync_lost"),
                   "detail": (s.get("sync_lost_detail") or "")[:160],
                   "tick": s.get("tick"), "reasserts": s.get("sync_reasserts")})
    time.sleep(0.2)
out["after_flip"] = {"n": len(during),
                     "lost_any": any(x["sync_lost"] for x in during),
                     "first_lost": next((x for x in during if x["sync_lost"]), None),
                     "reasserts_max": max(x["reasserts"] for x in during),
                     "last": during[-1],
                     "samples": during}
out["events_after_flip"] = d.req("GET", "/sessions/%s/events.json" % sid)[1]
out["proc_during"] = d.proc_metrics({"backend": d.BPID})

# --- 3. does it come back
back = []
t2 = time.perf_counter()
while time.perf_counter() - t2 < 12.0:
    s = d.status()
    back.append({"t": round(time.perf_counter() - t2, 2), "sync_mode": s.get("sync_mode"),
                 "sync_lost": s.get("sync_lost"), "tick": s.get("tick"),
                 "reasserts": s.get("sync_reasserts")})
    if s.get("sync_mode") and not s.get("sync_lost"):
        break
    time.sleep(1.0)
out["recovery"] = back
out["settings_after"] = {k: getattr(w.get_settings(), k) for k in ("synchronous_mode", "fixed_delta_seconds")}
out["health"] = d.health()
out["stop"] = d.req("POST", "/sessions/%s/stop" % sid, None, timeout=120)[0]
d.append(out)
print(json.dumps(out, ensure_ascii=False, indent=1))
