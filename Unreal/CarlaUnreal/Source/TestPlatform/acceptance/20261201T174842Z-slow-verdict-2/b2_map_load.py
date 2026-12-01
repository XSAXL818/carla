"""B2 (second half): is a long map-loading gap exempt from the silence
criterion?

Runs a 20 Hz sync session, cues once, then blocks the client in load_world
(exactly what a session runner does while it waits for a map), and measures how
long the client went without a cue and what the engine said about it.

Usage: python b2_map_load.py <editor_log> <out.json> [map]
"""
import json
import os
import sys
import time

import carla

LOG, OUT = sys.argv[1], sys.argv[2]
MAP = sys.argv[3] if len(sys.argv) > 3 else "Town01"
LOG_START = os.path.getsize(LOG)

client = carla.Client("127.0.0.1", 2000)
client.set_timeout(180.0)  # load_world may take a while
world = client.get_world()

s = world.get_settings()
s.synchronous_mode = True
s.fixed_delta_seconds = 0.05
world.apply_settings(s)

result = {"from_map": world.get_map().name, "to_map": MAP}
t0 = time.time()
world.tick()
result["first_tick_s"] = round(time.time() - t0, 2)

t1 = time.time()
world = client.load_world(MAP)
t2 = time.time()
result["load_world_s"] = round(t2 - t1, 2)
result["sync_after_load"] = world.get_settings().synchronous_mode

t3 = time.time()
world.tick()
result["first_tick_after_load_s"] = round(time.time() - t3, 2)
result["gap_without_cue_s"] = round(t3 - t1, 2)
result["map_now"] = world.get_map().name

with open(LOG, "r", encoding="utf-8", errors="replace") as fh:
    fh.seek(LOG_START)
    tail = fh.read()
result["sync_lost_lines"] = [
    ln.strip() for ln in tail.splitlines()
    if "Synchronous mode lost" in ln or "No tick cue" in ln or "SyncCueSilenceGrace" in ln
]
result["map_load_gap_lines"] = [
    ln.strip() for ln in tail.splitlines()
    if "game-thread gap" in ln or "map-load windows" in ln
]

s = world.get_settings()
s.synchronous_mode = False
s.fixed_delta_seconds = None
world.apply_settings(s)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(result, fh, indent=2, ensure_ascii=False)
print(json.dumps(result, indent=2, ensure_ascii=False))
