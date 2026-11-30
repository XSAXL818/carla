"""Read the live world clock three times: does it advance with no session running?

Usage: python probe-frame-advance.py [host] [port]
"""
import sys
import time

import carla

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 2000

client = carla.Client(host, port)
client.set_timeout(20.0)
world = client.get_world()
print("map", world.get_map().name)
for i in range(3):
    snap = world.get_snapshot()
    settings = world.get_settings()
    print(
        f"sample {i}: frame={snap.frame} sim_time={snap.timestamp.elapsed_seconds:.3f} "
        f"sync={settings.synchronous_mode} delta={settings.fixed_delta_seconds} "
        f"substepping={settings.substepping}"
    )
    if i < 2:
        time.sleep(3)
