import sys, json
import carla
c = carla.Client('127.0.0.1', 2000)
c.set_timeout(20.0)
w = c.get_world()
we = w.get_weather()
keys = ["sun_altitude_angle","sun_azimuth_angle","cloudiness","precipitation",
        "precipitation_deposits","wetness","fog_density","wind_intensity","dust_storm",
        "fog_distance","fog_falloff","scattering_intensity","mie_scattering_scale",
        "rayleigh_scattering_scale"]
print("map:", w.get_map().name)
print(json.dumps({k: getattr(we, k) for k in keys}, indent=2))
