"""B2: would carla.SyncCueSilenceGrace (120 s) misfire on a healthy but slow
session?

A "20 Hz session that needs 400 ms per frame" cues the server once every
400 ms: each frame's cue arrives late, and the *sum* of the waiting time over a
long session far exceeds 120 s.  If the criterion measured elapsed-since-the-
wait-started instead of the current gap, it would abandon a perfectly healthy
session after two minutes.  This script drives exactly that session and then
prints the cue gaps, so the conclusion is a measurement, not an opinion.

It also reloads a map mid-session, which is the other long-gap case.

Usage: python b2_slow_client.py <editor_log> <out.json> [seconds] [gap]
"""
import json
import os
import statistics
import sys
import time

import carla

LOG = sys.argv[1]
OUT = sys.argv[2]
SECONDS = float(sys.argv[3]) if len(sys.argv) > 3 else 130.0
GAP = float(sys.argv[4]) if len(sys.argv) > 4 else 0.4
LOG_START = os.path.getsize(LOG)

client = carla.Client("127.0.0.1", 2000)
client.set_timeout(30.0)

world = client.get_world()
settings = world.get_settings()
settings.synchronous_mode = True
settings.fixed_delta_seconds = 0.05  # 20 Hz: this session is *meant* to be slow
world.apply_settings(settings)
time.sleep(0.5)

result = {
    "map": world.get_map().name,
    "fixed_delta_seconds": world.get_settings().fixed_delta_seconds,
    "target_gap_s": GAP,
    "target_seconds": SECONDS,
    "cues": 0,
    "gaps": [],
    "load_world": None,
}

# The map switch happens a third of the way in, so the session around it is
# already slow-but-healthy and the load is measured on its own.
load_at = int(SECONDS / GAP / 3)

t_start = time.time()
last = time.time()
i = 0
while time.time() - t_start < SECONDS:
    i += 1
    world.tick()
    now = time.time()
    result["gaps"].append({"cue": i, "gap": round(now - last, 3)})
    result["cues"] = i
    last = now
    if i == load_at:
        before = time.time()
        try:
            client.load_world("Town01")
            loaded = True
        except Exception as exc:  # noqa: BLE001 - report, do not hide
            loaded = f"{type(exc).__name__}: {exc}"
        after = time.time()
        after_settings = world.get_settings()
        # A map load resets the world settings, so put the session back into the
        # slow-sync shape and let the loop carry on.
        if not after_settings.synchronous_mode:
            reset = world.get_settings()
            reset.synchronous_mode = True
            reset.fixed_delta_seconds = 0.05
            world.apply_settings(reset)
        result["load_world"] = {
            "ok": loaded,
            "seconds": round(after - before, 2),
            "sync_after_load": after_settings.synchronous_mode,
            "reset_to_sync": not after_settings.synchronous_mode,
        }
        last = time.time()  # the load itself is not a cue gap we want to blame on pacing
        continue
    time.sleep(GAP)

gaps = [g["gap"] for g in result["gaps"]]
result["max_gap_s"] = max(gaps) if gaps else None
result["median_gap_s"] = round(statistics.median(gaps), 3) if gaps else None
result["total_wait_s"] = round(sum(gaps), 1)
result["wall_s"] = round(time.time() - t_start, 1)
result["settings_after"] = {
    "synchronous_mode": world.get_settings().synchronous_mode,
    "fixed_delta_seconds": world.get_settings().fixed_delta_seconds,
}

# What did the engine say about the silence criterion in the meantime?
with open(LOG, "r", encoding="utf-8", errors="replace") as fh:
    fh.seek(LOG_START)
    tail = fh.read()
hits = [ln.strip() for ln in tail.splitlines()
        if "Synchronous mode lost" in ln or "No tick cue" in ln or "SyncCueSilenceGrace" in ln]
result["sync_lost_lines"] = hits

# Leave the world asynchronous: the panel's own backend is not running.
settings = world.get_settings()
settings.synchronous_mode = False
settings.fixed_delta_seconds = None
world.apply_settings(settings)
result["settings_final"] = {
    "synchronous_mode": world.get_settings().synchronous_mode,
    "fixed_delta_seconds": world.get_settings().fixed_delta_seconds,
}

with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(result, fh, indent=2, ensure_ascii=False)
print(json.dumps({k: v for k, v in result.items() if k != "gaps"}, indent=2, ensure_ascii=False))
