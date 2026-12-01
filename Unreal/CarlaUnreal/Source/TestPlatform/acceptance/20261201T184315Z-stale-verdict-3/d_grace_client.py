"""D: prove carla.SyncCueSilenceGrace fires -- a client keeps the RPC connection
open, holds synchronous mode, then goes silent (stops sending tick cues).
The engine's criterion is 'connected but silent', so this is the exact shape.

Usage: python d_grace_client.py <silence-seconds> [host] [port]
"""
import sys
import time

import carla

SILENCE = float(sys.argv[1]) if len(sys.argv) > 1 else 132.0
HOST = sys.argv[2] if len(sys.argv) > 2 else "127.0.0.1"
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 2000


def log(msg):
    print(f"[{time.strftime('%H:%M:%S')}] {msg}", flush=True)


def main():
    client = carla.Client(HOST, PORT)
    client.set_timeout(300.0)
    world = client.get_world()
    log(f"connected, map={world.get_map().name}, frame={world.get_snapshot().frame}")

    settings = carla.WorldSettings(synchronous_mode=True, fixed_delta_seconds=0.05,
                                  no_rendering_mode=False)
    world.apply_settings(settings)
    log(f"sync mode on, fixed_delta={world.get_settings().fixed_delta_seconds}")

    for _ in range(3):
        world.tick()
    frame_before = world.get_snapshot().frame
    log(f"ticked to frame {frame_before}; now staying SILENT for {SILENCE:.0f} s "
        f"(connection kept open, no tick cues)")

    t_silent = time.monotonic()
    time.sleep(SILENCE)
    log(f"silence ended after {time.monotonic() - t_silent:.1f} s")

    # the world must still be advancing on its own after the grace fired
    time.sleep(2.0)
    snap = world.get_snapshot()
    log(f"frame now {snap.frame} (delta {snap.frame - frame_before} since silence began)")
    log(f"settings after the silence: sync={world.get_settings().synchronous_mode} "
        f"delta={world.get_settings().fixed_delta_seconds}")

    # leave the world asynchronous again
    world.apply_settings(carla.WorldSettings(synchronous_mode=False))
    log("sync mode off")
    time.sleep(1.0)
    log(f"final frame {world.get_snapshot().frame}")


if __name__ == "__main__":
    main()
