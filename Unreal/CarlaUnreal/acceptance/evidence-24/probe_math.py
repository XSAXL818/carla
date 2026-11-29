"""Acceptance-24 probe: substep math over the allowed rate range + weather unit check.

Read-only: imports the running backend's own modules, changes nothing.
"""
from __future__ import annotations

import math
import struct
import sys
from pathlib import Path

BACKEND = Path(r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend")
sys.path.insert(0, str(BACKEND))

import importlib  # noqa: E402

sr = importlib.import_module("app.session_runner")

PHYSICS_SUBSTEP_S = sr.PHYSICS_SUBSTEP_S
MAX_SUBSTEPS = sr.MAX_SUBSTEPS


def f32(x: float) -> float:
    return struct.unpack("f", struct.pack("f", x))[0]


def settings_for(hz: float):
    """Exactly the arithmetic of SessionRunner._set_settings (lines 561-576)."""
    delta = 1.0 / max(0.1, hz)
    substeps = max(1, min(MAX_SUBSTEPS, int(math.ceil(delta / PHYSICS_SUBSTEP_S))))
    substep_dt = (delta / substeps) * 1.05
    while substep_dt * substeps < delta:
        substep_dt *= 1.05
    return delta, substeps, substep_dt


print("=== table: rates a panel could ask for (delta = 1/hz) ===")
print(f"{'hz':>6} {'delta':>10} {'substeps':>9} {'substep_dt':>12} "
      f"{'n=delta/dt':>11} {'dt*steps':>12}")
for hz in (1, 2, 5, 10, 15, 20, 30, 40, 50, 60, 75, 100):
    delta, substeps, dt = settings_for(hz)
    print(f"{hz:>6} {delta:>10.6f} {substeps:>9} {dt:>12.8f} "
          f"{delta / dt:>11.6f} {dt * substeps:>12.8f}")

print()
print("=== sweep 1..100 Hz, step 0.05 (2001 rates) ===")
bad = []
worst = (1e9, None)
for i in range(0, 1981):
    hz = 1.0 + i * 0.05
    delta, substeps, dt = settings_for(hz)
    # Client-side check (LibCarla Simulator.cpp:287-299), double precision as sent.
    n = delta / dt
    ok_range = 1 <= substeps <= 16
    ok_prod = not (n > float(substeps))
    # Engine (UPhysicsSettings::MaxSubstepDeltaTime is float32; the substep count
    # is clamped by MaxSubsteps, so only the product matters there).
    ok_f32 = not (f32(delta) > f32(dt) * float(substeps) * 1e-6 + f32(dt) * substeps)
    margin = dt * substeps - delta
    if margin < worst[0]:
        worst = (margin, hz)
    if not (ok_range and ok_prod and ok_f32):
        bad.append((hz, delta, substeps, dt, n, ok_range, ok_prod, ok_f32))
print(f"rates checked: 1981, violations: {len(bad)}")
print(f"smallest slack (dt*steps - delta): {worst[0]:.9f} s at hz={worst[1]:.2f}")
if bad:
    print("VIOLATIONS:", bad[:10])

print()
print("=== weather unit check (_custom_weather) ===")
runner = sr.Session.__new__(sr.Session)
carla = sr._carla()

cases = [
    ("empty (custom=None)", None),
    ("empty dict", {}),
    ("one field", {"cloudiness": 42.0}),
    ("unknown field", {"cloudines": 0.5}),
    ("non-numeric", {"cloudiness": "abc"}),
    ("nan", {"cloudiness": float("nan")}),
    ("inf", {"cloudiness": float("inf")}),
    ("null", {"cloudiness": None}),
    ("not a dict", ["cloudiness"]),
]
for label, value in cases:
    try:
        w = runner._custom_weather(value)
        print(f"{label:<22} -> OK  cloudiness={w.cloudiness} sun_alt={w.sun_altitude_angle} "
              f"fog_density={w.fog_density} fog_distance={w.fog_distance} "
              f"precip={w.precipitation} wind={w.wind_intensity}")
    except Exception as exc:  # noqa: BLE001
        print(f"{label:<22} -> {type(exc).__name__}: {exc}")

base = carla.WeatherParameters.ClearNoon
got = runner._custom_weather({})
diffs = {f: (getattr(got, f), getattr(base, f)) for f in sorted(sr._WEATHER_FIELDS)
         if abs(float(getattr(got, f)) - float(getattr(base, f))) > 1e-6}
print("empty-dict weather equals ClearNoon on all fields:", not diffs, diffs)

print()
print("advertised custom schema keys:", sorted(k["key"] for k in
      importlib.import_module("app.catalog").WEATHER_CUSTOM_KEYS))
print("validator accepted fields   :", sorted(sr._WEATHER_FIELDS))
print("schema keys not accepted    :", sorted(
    {k["key"] for k in importlib.import_module("app.catalog").WEATHER_CUSTOM_KEYS} - sr._WEATHER_FIELDS))
