"""Chip-vs-reality probe.

Times a window during which BOTH are sampled:
  * the backend's own reported rate (`/sessions/current` -> tick_hz / measured_tick_hz)
    -- this is the number the panel chip renders
  * an independent world frame counter, read by this second client

The second client only reads snapshots; it never calls world.tick().
Frame deltas are used (not the snapshot clock) because the first snapshot a
fresh client receives can be the placeholder frame 0.
"""
import json
import sys
import time
import urllib.request

import carla

BASE = "http://127.0.0.1:8765"


def backend():
    with urllib.request.urlopen(BASE + "/sessions/current", timeout=10) as resp:
        s = json.loads(resp.read().decode("utf-8"))
    return {k: s.get(k) for k in ("state", "tick", "tick_hz", "target_tick_hz",
                                  "measured_tick_hz", "actual_tick_interval_seconds",
                                  "sim_time", "map")}


def main():
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 20.0
    out = sys.argv[2] if len(sys.argv) > 2 else "chip-probe.json"
    label = sys.argv[3] if len(sys.argv) > 3 else ""

    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(15.0)
    world = client.get_world()
    # wait for a real snapshot (a fresh client can read the placeholder frame 0)
    f0 = 0
    for _ in range(40):
        f0 = world.get_snapshot().frame
        if f0 > 0:
            break
        time.sleep(0.25)
    b0 = backend()
    t0 = time.perf_counter()
    samples = []
    while True:
        time.sleep(1.0)
        now = time.perf_counter()
        samples.append([round(now - t0, 2), world.get_snapshot().frame])
        if now - t0 >= seconds:
            break
    t1 = time.perf_counter()
    f1 = world.get_snapshot().frame
    b1 = backend()
    span = t1 - t0
    frames = f1 - f0
    result = {
        "label": label,
        "wall_span_s": round(span, 3),
        "independent_frame_start": f0,
        "independent_frame_end": f1,
        "independent_frames_advanced": frames,
        "independent_hz": round(frames / span, 3),
        "backend_before": b0,
        "backend_after": b1,
        "backend_hz_midpoint_estimate": round(
            ((b0.get("tick_hz") or 0) + (b1.get("tick_hz") or 0)) / 2, 3),
        "backend_tick_delta": (b1.get("tick") or 0) - (b0.get("tick") or 0),
        "samples": samples,
        "started_at": time.strftime("%Y-%m-%dT%H:%M:%S"),
        "finished_at": time.strftime("%Y-%m-%dT%H:%M:%S"),
    }
    with open(out, "w", encoding="utf-8") as fh:
        json.dump(result, fh, indent=1)
    print(json.dumps({k: v for k, v in result.items() if k != "samples"}, indent=1))


if __name__ == "__main__":
    main()
