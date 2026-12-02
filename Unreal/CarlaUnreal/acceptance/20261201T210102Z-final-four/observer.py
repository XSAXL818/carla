"""Independent observer: count real CARLA ticks over a wall-clock window.

Uses a second carla.Client (no backend imports).  Reads WorldSettings directly
and correlates with the backend's GET /sessions/current, but the tick count and
the fixed_delta come from the simulator, not from the backend.
"""
import argparse
import json
import statistics
import threading
import time
import urllib.request

import carla


def status(base):
    try:
        with urllib.request.urlopen(base.rstrip("/") + "/sessions/current", timeout=5) as r:
            return json.loads(r.read().decode("utf-8"))
    except Exception as exc:  # noqa: BLE001
        return {"_error": str(exc)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--base", default="http://127.0.0.1:8765")
    ap.add_argument("--seconds", type=float, default=10.0)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ticks-out", default="")
    args = ap.parse_args()

    client = carla.Client(args.host, args.port)
    client.set_timeout(10.0)
    world = client.get_world()
    s0 = world.get_settings()
    st0 = status(args.base)
    try:
        frame0 = world.get_snapshot().frame
    except Exception:  # noqa: BLE001
        frame0 = None

    stamps = []
    lock = threading.Lock()

    def on_tick(_ts):
        with lock:
            stamps.append(time.monotonic())

    world.on_tick(on_tick)
    t0 = time.monotonic()
    time.sleep(args.seconds)
    t1 = time.monotonic()
    with lock:
        ticks = list(stamps)
    try:
        frame1 = world.get_snapshot().frame
    except Exception:  # noqa: BLE001
        frame1 = None
    s1 = world.get_settings()
    st1 = status(args.base)

    ivals = [b - a for a, b in zip(ticks, ticks[1:]) if b > a]
    result = {
        "wall_start": t0,
        "wall_end": t1,
        "wall_seconds": round(t1 - t0, 3),
        "tick_count": len(ticks),
        "measured_hz": round(len(ticks) / (t1 - t0), 3) if t1 > t0 else None,
        "interval_median_s": round(statistics.median(ivals), 4) if ivals else None,
        "interval_min_s": round(min(ivals), 4) if ivals else None,
        "interval_max_s": round(max(ivals), 4) if ivals else None,
        "world_settings_start": {
            "synchronous_mode": bool(s0.synchronous_mode),
            "fixed_delta_seconds": s0.fixed_delta_seconds,
            "no_rendering_mode": bool(s0.no_rendering_mode),
        },
        "world_settings_end": {
            "synchronous_mode": bool(s1.synchronous_mode),
            "fixed_delta_seconds": s1.fixed_delta_seconds,
            "no_rendering_mode": bool(s1.no_rendering_mode),
        },
        "world_frame_start": frame0,
        "world_frame_end": frame1,
        "backend_before": {k: st0.get(k) for k in
                           ("state", "tick", "sim_time", "tick_hz", "fixed_delta",
                            "preview_degraded", "run_degraded", "sync_mode")},
        "backend_after": {k: st1.get(k) for k in
                          ("state", "tick", "sim_time", "tick_hz", "fixed_delta",
                           "preview_degraded", "run_degraded", "sync_mode")},
    }
    with open(args.out, "w", encoding="utf-8") as fh:
        json.dump(result, fh, indent=2)
    if args.ticks_out:
        with open(args.ticks_out, "w", encoding="utf-8") as fh:
            fh.write("epoch_monotonic\n")
            for t in ticks:
                fh.write(f"{t:.6f}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
