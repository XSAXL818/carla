import carla, sys, json
ids = json.loads(sys.argv[1])
c = carla.Client("127.0.0.1", 2000); c.set_timeout(20.0)
w = c.get_world()
gone = 0
for i in ids:
    a = w.get_actor(i)
    if a is not None:
        a.destroy(); gone += 1
print("destroyed", gone)
