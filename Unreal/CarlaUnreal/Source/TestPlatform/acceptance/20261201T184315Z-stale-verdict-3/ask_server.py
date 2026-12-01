"""Ask the CARLA server directly (a client that has nothing to do with the
TestPlatform backend) what the world settings actually are, so the panel's
同步模式 chip can be compared against the server rather than against itself."""
import json
import sys

import carla

out = {}
client = carla.Client("127.0.0.1", 2000)
client.set_timeout(20.0)
world = client.get_world()
s = world.get_settings()
out["map"] = world.get_map().name
out["synchronous_mode"] = s.synchronous_mode
out["fixed_delta_seconds"] = s.fixed_delta_seconds
out["implied_hz"] = (1.0 / s.fixed_delta_seconds) if s.fixed_delta_seconds else None
out["no_rendering_mode"] = s.no_rendering_mode
out["substepping"] = s.substepping
out["max_substep_delta_time"] = s.max_substep_delta_time
out["max_substeps"] = s.max_substeps
out["elapsed_seconds"] = world.get_snapshot().timestamp.elapsed_seconds
out["frame"] = world.get_snapshot().frame
if len(sys.argv) > 1:
    with open(sys.argv[1], "w", encoding="utf-8") as fh:
        json.dump(out, fh, indent=2)
print(json.dumps(out, ensure_ascii=False))
