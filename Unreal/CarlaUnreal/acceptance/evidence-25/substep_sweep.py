"""Independent re-computation of the substep arithmetic in session_runner._set_settings.

Mirror of session_runner.py:567-588 (PHYSICS_SUBSTEP_S = 0.01, MAX_SUBSTEPS = 16),
with the values cast to float32 the way the RPC/settings struct stores them, then
checked against the two constraints the client warns about
(LibCarla/source/carla/client/detail/Simulator.cpp:289-298):
  1 <= max_substeps <= 16
  fixed_delta_seconds <= max_substep_delta_time * max_substeps
"""
import math

import numpy as np

PHYSICS_SUBSTEP_S = 0.01
MAX_SUBSTEPS = 16


def settings_for(hz):
    delta = 1.0 / max(0.1, hz)
    substeps = max(1, min(MAX_SUBSTEPS, int(math.ceil(delta / PHYSICS_SUBSTEP_S))))
    substep_dt = (delta / substeps) * 1.05
    while substep_dt * substeps < delta:
        substep_dt *= 1.05
    # what the server actually ends up holding: float32 fields
    d32 = float(np.float32(delta))
    dt32 = float(np.float32(substep_dt))
    return delta, substeps, substep_dt, d32, dt32


def main():
    rates = []
    hz = 2.0
    while hz <= 100.0 + 1e-9:
        rates.append(round(hz, 4))
        hz += 0.05
    rates += [0.5, 30.0, 1.0, 20.0, 5.0]  # PREVIEW_FALLBACK_HZ, PREVIEW_HZ, and spot values
    bad_product = []
    bad_count = []
    min_margin = None
    worst = None
    for hz in rates:
        delta, substeps, dt, d32, dt32 = settings_for(hz)
        product = dt32 * substeps
        margin = product - d32
        if min_margin is None or margin < min_margin:
            min_margin, worst = margin, (hz, d32, dt32, substeps, product)
        if not (d32 <= product + 0.0):
            bad_product.append((hz, d32, dt32, substeps, product))
        if not (1 <= substeps <= MAX_SUBSTEPS):
            bad_count.append((hz, substeps))
    print(f"rates checked: {len(rates)} (2..100 Hz step 0.05, plus 0.5/1/5/20/30 Hz)")
    print(f"violations of delta <= dt*substeps : {len(bad_product)}  {bad_product[:5]}")
    print(f"violations of 1 <= substeps <= 16  : {len(bad_count)}  {bad_count[:5]}")
    print(f"smallest margin dt*steps-delta     : {min_margin:.9f}  at hz/dt/steps/product = {worst}")
    for label, hz in (("2Hz", 2.0), ("5Hz", 5.0), ("20Hz(panel)", 20.0),
                      ("30Hz(preview)", 30.0), ("100Hz", 100.0),
                      ("fallback 0.5Hz", 0.5)):
        delta, substeps, dt, d32, dt32 = settings_for(hz)
        print(f"{label:14s} hz={hz:7.3f} delta={d32:.6f} substeps={substeps:3d} "
              f"dt={dt32:.6f} product={dt32 * substeps:.6f} ok={d32 <= dt32 * substeps}")


if __name__ == "__main__":
    main()
