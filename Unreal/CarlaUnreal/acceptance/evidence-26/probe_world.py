"""Independent read-only probe of the live CARLA world (second client, :2000).

Prints one JSON line. It never ticks the world, never writes settings and never
loads a map: it only reads what the product's session has produced, so "the
session is still alive" is judged from the simulator rather than from HTTP.

The frame number has to come from `wait_for_tick`: a client that did not tick
the world itself keeps `get_snapshot()` at frame 0, which would fake "no ticks".
`wait_for_tick` blocks until the *other* client's tick arrives and returns None
if none does, so a stalled session is visibly stalled instead of silently 0.
"""
from __future__ import annotations

import json
import sys

import carla

FIELDS = [
    "cloudiness", "precipitation", "precipitation_deposits", "wind_intensity",
    "sun_azimuth_angle", "sun_altitude_angle", "fog_density", "fog_distance",
    "fog_falloff", "wetness", "scattering_intensity", "mie_scattering_scale",
    "rayleigh_scattering_scale", "dust_storm",
]


def main() -> int:
    res = {}
    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(15.0)
    world = client.get_world()
    res["map"] = world.get_map().name

    snap = world.wait_for_tick(15.0)
    if snap is None:
        res["frame"] = -1
        res["elapsed_s"] = None
        res["tick_error"] = "wait_for_tick timed out (no tick arrived)"
    else:
        res["frame"] = snap.frame
        res["elapsed_s"] = snap.timestamp.elapsed_seconds
        res["tick_error"] = None

    actors = world.get_actors()
    vehicles = list(actors.filter("vehicle.*"))
    res["vehicles"] = [{"id": a.id, "type": a.type_id,
                        "role": a.attributes.get("role_name"),
                        "loc": [round(v, 3) for v in
                                (a.get_transform().location.x,
                                 a.get_transform().location.y,
                                 a.get_transform().location.z)]}
                       for a in vehicles]
    res["cameras"] = [{"id": a.id, "type": a.type_id} for a in
                      actors.filter("sensor.camera.*")]
    res["walkers"] = len(list(actors.filter("walker.pedestrian.*")))

    try:
        spec = world.get_spectator().get_transform()
        res["spectator"] = {"loc": [round(spec.location.x, 2),
                                    round(spec.location.y, 2),
                                    round(spec.location.z, 2)],
                            "pitch": round(spec.rotation.pitch, 2),
                            "yaw": round(spec.rotation.yaw, 2)}
    except Exception as exc:  # noqa: BLE001
        res["spectator"] = {"error": repr(exc)}

    wp = world.get_weather()
    res["weather"] = {k: getattr(wp, k) for k in FIELDS}

    st = world.get_settings()
    res["settings"] = {
        "synchronous_mode": st.synchronous_mode,
        "fixed_delta_seconds": st.fixed_delta_seconds,
        "max_substeps": st.max_substeps,
        "max_substep_delta_time": st.max_substep_delta_time,
        "substepping": st.substepping,
        "no_rendering_mode": st.no_rendering_mode,
    }
    print(json.dumps(res, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
