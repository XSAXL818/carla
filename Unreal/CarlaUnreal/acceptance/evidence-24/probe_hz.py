# Acceptance probe 24b: attribute the client warnings to a specific run, and
# re-check the panel's real rate (20 Hz) plus the 100 Hz / 1 Hz extremes.
import json, os, sys, time, urllib.request
import carla

BASE = "http://127.0.0.1:8765"
EV = os.path.dirname(os.path.abspath(__file__))
ERR = os.path.join(EV, "backend.err.log")
OUT = os.path.join(EV, "backend.out.log")


def post(path, payload=None, timeout=120.0):
    data = json.dumps(payload).encode() if payload is not None else b"{}"
    req = urllib.request.Request(BASE + path, data=data,
                                 headers={"Content-Type": "application/json"}, method="POST")
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            body = r.read().decode()
            code = r.status
    except urllib.error.HTTPError as e:
        body = e.read().decode()
        code = e.code
    return code, body, time.time() - t0


def new_session(hz):
    cfg = {"map": "Town10HD",
           "weather": {"preset": "ClearNoon"},
           "route": {"source": "preset", "preset_id": "loop"},
           "run": {"sync_mode": True, "fixed_delta_seconds": 1.0 / hz,
                   "record": False, "max_duration_s": 120}}
    code, body, _ = post("/sessions", cfg)
    assert code == 200, (code, body)
    return json.loads(body)["id"]


def suffix(path, size):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        f.seek(size)
        return f.read()


def main():
    c = carla.Client("127.0.0.1", 2000)
    c.set_timeout(30.0)
    w = c.get_world()

    # --- gate cost on a ready map: the two extra RPCs the gate does
    t0 = time.perf_counter(); topo = w.get_map().get_topology(); t_topo = time.perf_counter() - t0
    t0 = time.perf_counter(); n = 0
    for seg in topo:
        if seg:
            wp = seg[0]
            if w.get_map().get_waypoint_xodr(wp.road_id, wp.lane_id, max(0.1, wp.s)) is not None:
                n += 1
            break
    t_probe = time.perf_counter() - t0
    print(f"gate cost on a ready map: get_topology() = {t_topo*1000:.1f} ms for {len(topo)} sections; "
          f"first get_waypoint_xodr probe = {t_probe*1000:.1f} ms (ok={n == 1})")

    for hz in (20.0, 100.0, 1.0):
        print(f"\n===== {hz} Hz =====", flush=True)
        s_in, o_in = os.path.getsize(ERR), os.path.getsize(OUT)
        t_wall = time.strftime("%H:%M:%S")
        sid = new_session(hz)
        code, body, dt_pv = post(f"/sessions/{sid}/preview")
        assert code == 200, (code, body)
        print(f"  {sid}: preview {code} in {dt_pv:.2f}s")
        code, body, dt_st = post(f"/sessions/{sid}/start")
        st = json.loads(body)
        s0 = w.get_settings()
        print(f"  start {code} in {dt_st:.2f}s; sync={s0.synchronous_mode} "
              f"delta={s0.fixed_delta_seconds} dt={s0.max_substep_delta_time} steps={s0.max_substeps}")
        f0, t0 = st["tick"], st["sim_time"]
        time.sleep(8.0)
        code, body, _ = post(f"/sessions/{sid}/stop")
        ss = json.loads(body)
        s1 = w.get_settings()
        print(f"  after 8 s: frames +{ss['tick']-f0}, sim_time +{ss['sim_time']-t0:.3f}s "
              f"({(ss['tick']-f0)/8.0:.2f} Hz effective); sync_lost={ss['sync_lost']} "
              f"reasserts={ss['sync_reasserts']}; world delta={s1.fixed_delta_seconds} steps={s1.max_substeps}")
        print(f"  sync_lost_detail={ss['sync_lost_detail']}")
        ev = json.loads(post(f"/sessions/{sid}/destroy")[1] or "{}")
        time.sleep(0.4)
        new_err, new_out = suffix(ERR, s_in), suffix(OUT, o_in)
        print(f"  --- new stderr lines during this run (start {t_wall}): ---")
        print("  " + (new_err.strip().replace("\n", "\n  ") if new_err.strip() else "(none)"))
        print(f"  --- new stdout lines mentioning sync/设置/同步: ---")
        for line in new_out.splitlines():
            if any(k in line for k in ("同步", "sync", "子步", "设置")):
                print("  " + line.strip())

    # leave the world clean
    s = w.get_settings()
    s.synchronous_mode = False
    s.fixed_delta_seconds = 0.0
    w.apply_settings(s)
    print("\nworld left async; done")


if __name__ == "__main__":
    main()

