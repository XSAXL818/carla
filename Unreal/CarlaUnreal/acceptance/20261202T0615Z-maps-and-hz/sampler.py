"""Sample the live session and an independent frame counter side by side.

The independent side is a *second* carla.Client that only reads
world.get_snapshot().frame -- it never ticks the world, so it cannot change the
rate it measures. One JSONL line per sample.
"""
import json
import sys
import time
import urllib.request

import carla

BACKEND = "http://127.0.0.1:8765"
OUT = sys.argv[1]
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 45.0
PERIOD = float(sys.argv[3]) if len(sys.argv) > 3 else 1.0

client = carla.Client("127.0.0.1", 2000)
client.set_timeout(20.0)
world = client.get_world()

# the first snapshot of a fresh client can be the placeholder frame 0
deadline = time.time() + 20
frame = 0
while frame == 0 and time.time() < deadline:
    frame = world.get_snapshot().frame
    if frame == 0:
        time.sleep(0.5)

start = time.time()
with open(OUT, "w", encoding="utf-8") as fh:
    while time.time() - start < SECONDS:
        t = time.time()
        try:
            frame = world.get_snapshot().frame
        except Exception as exc:  # noqa: BLE001 - a sample must not kill the run
            frame = -1
            err = repr(exc)
        else:
            err = None
        try:
            with urllib.request.urlopen(BACKEND + "/sessions/current", timeout=20) as resp:
                cur = json.load(resp)
        except Exception as exc:  # noqa: BLE001
            cur = {"_error": repr(exc)}
        fh.write(json.dumps({
            "t": round(t, 3),
            "iso": time.strftime("%H:%M:%S", time.localtime(t)),
            "frame": frame,
            "frame_error": err,
            "state": cur.get("state"),
            "tick": cur.get("tick"),
            "tick_hz": cur.get("tick_hz"),
            "measured_tick_hz": cur.get("measured_tick_hz"),
            "target_tick_hz": cur.get("target_tick_hz"),
            "actual_tick_interval_seconds": cur.get("actual_tick_interval_seconds"),
            "sync_mode": cur.get("sync_mode"),
            "fixed_delta": cur.get("fixed_delta"),
            "ego_speed_kmh": (cur.get("ego") or {}).get("speed_kmh"),
        }, ensure_ascii=False) + "\n")
        fh.flush()
        time.sleep(max(0.0, PERIOD - (time.time() - t)))
print("done", OUT)
