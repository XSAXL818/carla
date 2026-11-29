# Acceptance probe 24c (final): no second carla client during the runs, so the
# backend is the only client -- rules out observer interference.
# A) 20/1/5/100 Hz runs, stderr attribution per run
# B) custom weather WITH params still reaches the world
# C) pre-fix mechanism: apply sync+delta only (substep fields untouched)
# D) per-tick cost in sync mode at delta 0.05 vs 0.01
import json, os, sys, time, urllib.request

BASE = "http://127.0.0.1:8765"
EV = os.path.dirname(os.path.abspath(__file__))
ERR = os.path.join(EV, "backend.err.log")
OUT = os.path.join(EV, "backend.out.log")


def post(path, payload=None, timeout=180.0):
    data = json.dumps(payload).encode() if payload is not None else b"{}"
    req = urllib.request.Request(BASE + path, data=data,
                                 headers={"Content-Type": "application/json"}, method="POST")
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read().decode(), time.time() - t0
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(), time.time() - t0


def suffix(path, size):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        f.seek(size)
        return f.read()


def session(hz, weather=None):
    cfg = {"schema_version": 1, "map": "Town10HD",
           "route": {"source": "preset", "preset_id": "loop"},
           "weather": weather or {"preset": "ClearNoon"},
           "algorithm": {"id": "carla.behavior", "params": {}},
           "run": {"sync_mode": True, "fixed_delta_seconds": 1.0 / hz,
                   "record": False, "max_duration_s": 120}}
    code, body, _ = post("/sessions", cfg)
    assert code == 200, (code, body)
    return json.loads(body)["id"]


def run_rate(hz):
    s_in, o_in = os.path.getsize(ERR), os.path.getsize(OUT)
    sid = session(hz)
    c1, b1, dt1 = post(f"/sessions/{sid}/preview")
    c2, b2, dt2 = post(f"/sessions/{sid}/start")
    st = json.loads(b2)
    f0, t0 = st["tick"], st["sim_time"]
    p0 = st.get("fixed_delta")
    time.sleep(8.0)
    c3, b3, _ = post(f"/sessions/{sid}/stop")
    ss = json.loads(b3)
    err = suffix(ERR, s_in).strip()
    out = suffix(OUT, o_in)
    print(f"\n===== {hz} Hz  session {sid} =====")
    print(f"  preview {c1} {dt1:.2f}s | start {c2} {dt2:.2f}s | fixed_delta reported after start: {p0}")
    print(f"  8 s dwell: frames +{ss['tick']-f0} ({(ss['tick']-f0)/8.0:.2f} Hz), "
          f"sim_time +{ss['sim_time']-t0:.3f}s, sync_mode={ss['sync_mode']}, "
          f"sync_lost={ss['sync_lost']}, reasserts={ss['sync_reasserts']}")
    if ss.get("sync_lost_detail"):
        print(f"  sync_lost_detail: {ss['sync_lost_detail']}")
    for line in out.splitlines():
        if "同步" in line or "子步" in line:
            print("  out: " + line.strip())
    print("  stderr added during this run:")
    print("    " + (err.replace("\n", "\n    ") if err else "(nothing)"))
    post(f"/sessions/{sid}/destroy")
    time.sleep(0.3)


def main():
    for hz in (20.0, 1.0, 5.0, 100.0):
        run_rate(hz)

    # B) custom weather with real params must still reach the world
    import carla
    print("\n===== B) custom weather with params =====")
    sid = session(20.0, weather={"preset": "custom"})
    post(f"/sessions/{sid}/preview")
    code, body, _ = post(f"/sessions/{sid}/weather",
                         {"preset": "custom", "custom": {"cloudiness": 87.5, "sun_altitude_angle": -30.0}})
    print(f"  POST weather custom {{cloudiness:87.5, sun_altitude_angle:-30}} -> {code}")
    c = carla.Client("127.0.0.1", 2000); c.set_timeout(20.0)
    w = c.get_world().get_weather()
    print(f"  readback: cloudiness={w.cloudiness} sun_altitude_angle={w.sun_altitude_angle}")
    post(f"/sessions/{sid}/destroy")

    # C) pre-fix mechanism: only sync + delta set, substep fields left alone
    print("\n===== C) pre-fix mechanism (substep fields untouched) =====")
    wd = c.get_world()
    s_in = os.path.getsize(ERR)
    for delta in (1.0, 0.2, 0.05):
        s = wd.get_settings()
        cur = (s.max_substep_delta_time, s.max_substeps)
        s.synchronous_mode = True
        s.fixed_delta_seconds = delta
        # deliberately do NOT touch max_substep_delta_time / max_substeps
        wd.apply_settings(s)
        time.sleep(0.4)
        print(f"  delta={delta}: left dt={cur[0]} steps={cur[1]} -> "
              f"needed steps = {delta/cur[0]:.1f} vs allowed {cur[1]}")
    err = suffix(ERR, s_in)
    print("  stderr during the pre-fix-style applies:")
    print("    " + (err.strip().replace("\n", "\n    ") if err.strip() else "(nothing)"))

    # D) per-tick cost in sync mode at 0.05 vs 0.01
    print("\n===== D) engine per-tick cost in sync mode =====")
    for delta, dt, steps in ((0.05, 0.0105, 5), (0.01, 0.0105, 1)):
        s = wd.get_settings()
        s.synchronous_mode = True
        s.fixed_delta_seconds = delta
        s.max_substep_delta_time = dt
        s.max_substeps = steps
        wd.apply_settings(s)
        time.sleep(0.3)
        t0 = time.perf_counter()
        n = 10
        for _ in range(n):
            wd.tick()
        dtick = (time.perf_counter() - t0) / n
        snap = wd.get_snapshot()
        print(f"  delta={delta} dt={dt} steps={steps}: {dtick*1000:.1f} ms/tick "
              f"over {n} ticks; snapshot frame={snap.frame}")

    s = wd.get_settings()
    s.synchronous_mode = False
    s.fixed_delta_seconds = 0.0
    wd.apply_settings(s)
    print("\nworld left async; done")


if __name__ == "__main__":
    main()
