"""D: stay connected to the CARLA RPC port in synchronous mode, then go silent.

The criterion under test is `carla.SyncCueSilenceGrace` (default 120 s): a
client that is still connected but stops sending tick cues must not keep the
game thread blocked forever.

usage: python d_silence_client.py <silence-seconds> <out.json>
"""
import json
import sys
import time

import carla

SILENCE = float(sys.argv[1]) if len(sys.argv) > 1 else 135.0
OUT = sys.argv[2] if len(sys.argv) > 2 else "d_silence.json"

res = {"silence_s": SILENCE}
client = carla.Client("127.0.0.1", 2000)
client.set_timeout(30.0)
world = client.get_world()
res["map"] = world.get_map().name

s = world.get_settings()
s.synchronous_mode = True
s.fixed_delta_seconds = 0.05
world.apply_settings(s)
time.sleep(0.5)

frames = []
for _ in range(3):
    world.tick()
    frames.append(world.get_snapshot().frame)
    time.sleep(0.1)
res["frames_before_silence"] = frames
res["silence_started_at"] = time.time()

time.sleep(SILENCE)

res["silence_ended_at"] = time.time()
res["silence_measured_s"] = round(res["silence_ended_at"] - res["silence_started_at"], 3)

after = world.get_settings()
res["settings_after"] = {
    "synchronous_mode": bool(after.synchronous_mode),
    "fixed_delta_seconds": after.fixed_delta_seconds,
}
# If the engine abandoned synchronous mode, no tick is owed any more and this
# call returns instead of blocking. In synchronous mode it would hand a cue.
try:
    world.tick()
    res["tick_after_silence"] = "returned"
except Exception as exc:  # noqa: BLE001 - the point is to record what happened
    res["tick_after_silence"] = f"raised: {type(exc).__name__}: {exc}"

with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(res, fh, indent=2, ensure_ascii=False)
print(json.dumps(res, indent=2, ensure_ascii=False))
