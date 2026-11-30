# Independent simulator probe (does not go through the product's backend):
# lists vehicles/walkers in the live world and samples their positions twice,
# so "there are cars and they are moving" is measured on the simulator side.
import sys, time, json
import carla

HOST, PORT = "127.0.0.1", 2000
client = carla.Client(HOST, PORT)
client.set_timeout(10.0)

def snap(world):
    out = {}
    for a in world.get_actors():
        if a.type_id.startswith(("vehicle.", "walker.")):
            t = a.get_transform()
            v = a.get_velocity()
            out[a.id] = (a.type_id, round(t.location.x, 3), round(t.location.y, 3), round(t.location.z, 3),
                         round((v.x ** 2 + v.y ** 2 + v.z ** 2) ** 0.5, 3))
    return out

world = client.get_world()
print("world:", world.get_map().name)
print("server/client:", client.get_server_version(), client.get_client_version())
s1 = snap(world)
t1 = world.get_snapshot().timestamp.elapsed_seconds
fh = world.get_settings().fixed_delta_seconds
print(f"sample1: {len(s1)} vehicle/walker actors at sim t={t1:.3f} fixed_delta={fh}")
time.sleep(float(sys.argv[1]) if len(sys.argv) > 1 else 4.0)
world = client.get_world()
s2 = snap(world)
t2 = world.get_snapshot().timestamp.elapsed_seconds
print(f"sample2: {len(s2)} vehicle/walker actors at sim t={t2:.3f}  (sim advanced {t2 - t1:.3f}s)")

moved = 0
for aid, b in sorted(s2.items()):
    a = s1.get(aid)
    if not a:
        print(f"  NEW   {aid} {b[0]} at ({b[1]},{b[2]},{b[3]}) speed={b[4]}")
        continue
    d = ((b[1] - a[1]) ** 2 + (b[2] - a[2]) ** 2 + (b[3] - a[3]) ** 2) ** 0.5
    if d > 0.05:
        moved += 1
    print(f"  {aid:>5} {b[0]:<28} moved {d:7.3f} m  speed {a[4]:5.2f}->{b[4]:5.2f} m/s  "
          f"({a[1]},{a[2]}) -> ({b[1]},{b[2]})")
print(f"MOVED_ACTORS {moved}/{len(s2)}  sim_advanced={t2 - t1:.3f}s")
for aid in s1:
    if aid not in s2:
        print(f"  GONE  {aid} {s1[aid][0]}")
