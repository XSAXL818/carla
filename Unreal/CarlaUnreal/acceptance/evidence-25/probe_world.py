"""Read-only probe: world settings + weather as the CARLA server actually holds them.

Usage: python probe_world.py [port]
Never mutates the world.
"""
import json
import sys

import carla


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 2000
    client = carla.Client("127.0.0.1", port)
    client.set_timeout(30.0)
    world = client.get_world()
    s = world.get_settings()
    w = world.get_weather()
    weather = {}
    for key in ("cloudiness", "precipitation", "precipitation_deposits",
                "wind_intensity", "sun_azimuth_angle", "sun_altitude_angle",
                "fog_density", "fog_distance", "fog_falloff", "wetness",
                "scattering_intensity", "mie_scattering_scale",
                "rayleigh_scattering_scale", "dust_storm"):
        try:
            weather[key] = getattr(w, key)
        except Exception as exc:  # noqa: BLE001
            weather[key] = f"<err {exc}>"
    out = {
        "map": world.get_map().name,
        "settings": {
            "synchronous_mode": s.synchronous_mode,
            "fixed_delta_seconds": s.fixed_delta_seconds,
            "max_substeps": s.max_substeps,
            "max_substep_delta_time": s.max_substep_delta_time,
            "substepping": getattr(s, "substepping", None),
            "no_rendering_mode": s.no_rendering_mode,
        },
        "delta_le_substep_product": (
            None if s.fixed_delta_seconds is None else
            float(s.fixed_delta_seconds) <= float(s.max_substep_delta_time) * int(s.max_substeps)
        ),
        "weather": weather,
    }
    print(json.dumps(out, ensure_ascii=False))


if __name__ == "__main__":
    main()
