import carla, sys, json
n = int(sys.argv[1]) if len(sys.argv) > 1 else 80
c = carla.Client("127.0.0.1", 2000); c.set_timeout(20.0)
w = c.get_world()
bps = [b for b in w.get_blueprint_library().filter("vehicle.*") if b.has_attribute("number_of_wheels")]
pts = w.get_map().get_spawn_points()
ids = []
for i in range(min(n, len(pts))):
    bp = bps[i % len(bps)]
    a = w.try_spawn_actor(bp, pts[i])
    if a is not None:
        ids.append(a.id)
print(json.dumps({"spawned": len(ids), "ids": ids}))
