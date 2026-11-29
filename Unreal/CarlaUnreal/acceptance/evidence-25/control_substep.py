"""Control experiment: deliberately violate the physics substep constraints and
see whether the Unreal log reports it. Proves the "no warning" observation is
meaningful (the warning channel is live).

Usage: python control_substep.py <port> <mode>
  mode = violate_delta  -> fixed_delta 0.2 > max_substep_dt(0.01) * substeps(5)
  mode = violate_steps  -> max_substeps 20 (> the 16 hard ceiling)
  mode = restore        -> put the preview settings back (30 Hz, 4 steps)
"""
import sys
import time

import carla


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 2000
    mode = sys.argv[2] if len(sys.argv) > 2 else "violate_delta"
    client = carla.Client("127.0.0.1", port)
    client.set_timeout(30.0)
    world = client.get_world()
    s = world.get_settings()
    print("before:", s.synchronous_mode, s.fixed_delta_seconds, s.max_substeps,
          s.max_substep_delta_time, s.substepping)
    if mode == "violate_delta":
        s.synchronous_mode = True
        s.fixed_delta_seconds = 0.2
        s.substepping = True
        s.max_substeps = 5
        s.max_substep_delta_time = 0.01
    elif mode == "violate_steps":
        s.synchronous_mode = True
        s.fixed_delta_seconds = 0.2
        s.substepping = True
        s.max_substeps = 20
        s.max_substep_delta_time = 0.05
    elif mode == "restore":
        s.synchronous_mode = True
        s.fixed_delta_seconds = 1.0 / 30.0
        s.substepping = True
        s.max_substeps = 4
        s.max_substep_delta_time = 0.00875
    world.apply_settings(s)
    for _ in range(10):
        world.tick()
        time.sleep(0.02)
    after = world.get_settings()
    print("after:", after.synchronous_mode, after.fixed_delta_seconds, after.max_substeps,
          after.max_substep_delta_time, after.substepping)


if __name__ == "__main__":
    main()
