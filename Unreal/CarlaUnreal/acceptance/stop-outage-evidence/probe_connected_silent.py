"""Does a *connected* client get ejected by carla.SyncCueAbsentGrace (2 s)?

The change is only supposed to cost a killed client ~2-3 s. A client that is
still connected but silent -- a debugger pause, a heavy agent step -- must keep
the server waiting exactly as before. This connects, switches the world to
synchronous, sends no tick cue for 10 s (five times the absent grace), then
ticks once and reads the settings back: they must still be synchronous.
"""
import time

import carla

c = carla.Client("127.0.0.1", 2000)
c.set_timeout(30.0)
w = c.get_world()
before = w.get_settings()
print(f"before: synchronous_mode={before.synchronous_mode} fixed_delta={before.fixed_delta_seconds}")

s = w.get_settings()
s.synchronous_mode = True
s.fixed_delta_seconds = 0.05
w.apply_settings(s)
print("asked for synchronous_mode=True fixed_delta=0.05; no tick cue for 10 s ...")
time.sleep(10.0)
print("ticking once now")
w.tick()
time.sleep(0.5)
after = w.get_settings()
print(f"after 10 s of silence: synchronous_mode={after.synchronous_mode} fixed_delta={after.fixed_delta_seconds}")
print("VERDICT:", "still synchronous -- a connected client is NOT ejected"
      if after.synchronous_mode else "EJECTED to async -- the 2 s grace hit a connected client")

s = after
s.synchronous_mode = False
s.fixed_delta_seconds = 0.0
w.apply_settings(s)
time.sleep(0.3)
final = w.get_settings()
print(f"restored: synchronous_mode={final.synchronous_mode} fixed_delta={final.fixed_delta_seconds}")
