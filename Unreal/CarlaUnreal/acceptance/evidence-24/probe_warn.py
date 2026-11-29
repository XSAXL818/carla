# Acceptance probe 24: prove the substep warning channel is live on this build,
# i.e. that "no warning in the backend log" means something.
# Deliberately applies settings that violate the constraint, then restores.
import sys, time, json
import carla

HOST, PORT = "127.0.0.1", 2000

def show(tag, c, w):
    s = w.get_settings()
    print(f"[{tag}] sync={s.synchronous_mode} delta={s.fixed_delta_seconds} "
          f"substepping={s.substepping} dt={s.max_substep_delta_time} steps={s.max_substeps}")
    sys.stdout.flush()

def main():
    c = carla.Client(HOST, PORT)
    c.set_timeout(30.0)
    w = c.get_world()
    print("world:", w.get_map().name)
    show("before", c, w)

    # 1) fixed_delta(0.2) > dt(0.01) * steps(5) = 0.05  -> "values ... not valid" warning
    print("--- applying violating settings A: delta=0.2 dt=0.01 steps=5 (n=20 > 5) ---")
    sys.stdout.flush()
    s = w.get_settings()
    s.synchronous_mode = True
    s.fixed_delta_seconds = 0.2
    s.substepping = True
    s.max_substep_delta_time = 0.01
    s.max_substeps = 5
    w.apply_settings(s)
    time.sleep(0.5)

    # 2) max_substeps out of CARLA's [1,16] -> "number of substeps is not valid" warning
    print("--- applying violating settings B: delta=0.05 dt=0.01 steps=32 ---")
    sys.stdout.flush()
    s = w.get_settings()
    s.max_substeps = 32
    w.apply_settings(s)
    time.sleep(0.5)

    # 3) restore what the backend uses at 20 Hz (panel default)
    print("--- restoring 20 Hz settings ---")
    sys.stdout.flush()
    s = w.get_settings()
    s.synchronous_mode = True
    s.fixed_delta_seconds = 0.05
    s.substepping = True
    s.max_substep_delta_time = 0.0105
    s.max_substeps = 5
    w.apply_settings(s)
    time.sleep(0.3)

    # 4) back to plain async so nothing is frozen
    s = w.get_settings()
    s.synchronous_mode = False
    s.fixed_delta_seconds = 0.0
    w.apply_settings(s)
    time.sleep(0.3)
    show("after", c, w)
    print("done")

if __name__ == "__main__":
    main()
