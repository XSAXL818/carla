"""Independent tick-rate measurement: a second CARLA client that only reads frames.

Usage: python measure_ticks.py <seconds> <out.json> [label]
Never calls world.tick(); it samples world.get_snapshot().frame with a wall clock,
so it observes the rate the server is actually running at.
"""
import json
import sys
import time

import carla


def main():
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 10.0
    out = sys.argv[2] if len(sys.argv) > 2 else "ticks.json"
    label = sys.argv[3] if len(sys.argv) > 3 else ""
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(10.0)
    world = client.get_world()
    settings = world.get_settings()
    map_name = world.get_map().name
    t0 = time.perf_counter()
    f0 = world.get_snapshot().frame
    samples = []
    while True:
        time.sleep(0.25)
        now = time.perf_counter()
        f = world.get_snapshot().frame
        samples.append([round(now - t0, 3), f])
        if now - t0 >= seconds:
            break
    t1 = time.perf_counter()
    f1 = world.get_snapshot().frame
    span = t1 - t0
    frames = f1 - f0
    result = {
        "label": label,
        "map": map_name,
        "wall_span_s": round(span, 3),
        "frame_start": f0,
        "frame_end": f1,
        "frames_advanced": frames,
        "measured_hz": round(frames / span, 3) if span > 0 else None,
        "server_sync_mode": settings.synchronous_mode,
        "fixed_delta_seconds": settings.fixed_delta_seconds,
        "samples": samples,
        "started_at": time.strftime("%Y-%m-%dT%H:%M:%S"),
    }
    with open(out, "w", encoding="utf-8") as fh:
        json.dump(result, fh, indent=1)
    print(json.dumps({k: v for k, v in result.items() if k != "samples"}, indent=1))


if __name__ == "__main__":
    main()
