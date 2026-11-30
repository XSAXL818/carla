"""Post-loop freshness probe: repeated previews on an already-warm map (no map change)."""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import driver as d

out = {"event": "post_loop_repeat", "at": time.time(), "editor_pid": d.EPID}
out["health_idle"] = d.health()
out["proc_idle"] = d.proc_metrics({"backend": d.BPID, "editor": d.EPID})
series = []
for i in range(4):
    m = "Town05" if i < 3 else "Town10HD"
    p = d.preview(m)
    st = p.get("status") or {}
    series.append({"i": i + 1, "map": m, "ok": p["ok"], "secs": p["preview_s"],
                   "state": st.get("state"), "tick": st.get("tick")})
    # one immediate start/stop to prove the fresh session is usable, not just "loaded"
    if p["ok"]:
        t0 = time.perf_counter()
        c, sp, _ = d.start(p["id"])
        samples, lost = d.sample_sync(1.0)
        c2, _, dt2 = d.req("POST", "/sessions/%s/stop" % p["id"], None, timeout=120)
        series[-1].update({"start_code": c, "start_s": round(time.perf_counter() - t0 - 1.0, 2),
                           "sync_lost_any": bool(lost), "sync_samples": len(samples),
                           "stop_code": c2, "stop_s": round(dt2, 2)})
out["series"] = series
out["health_after"] = d.health()
out["proc_after"] = d.proc_metrics({"backend": d.BPID, "editor": d.EPID})
d.append(out)
print(json.dumps(out, ensure_ascii=False, indent=1))
