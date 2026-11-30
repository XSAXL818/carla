"""T5 - synchronous-mode substepping still satisfies CARLA's two constraints
over the panel's whole allowed rate range, and no substep warning appears.

Panel range: run.fixed_delta_seconds 0.01-0.5  ->  2-100 Hz (GET /config/schema).
"""
from __future__ import annotations

import math
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t5_substeps.log"
F32 = np.float32
PHYSICS_SUBSTEP_S = 0.01
MAX_SUBSTEPS = 16


def replicate(delta: float):
    """session_runner.py:697-712, in the same order."""
    substeps = max(1, min(MAX_SUBSTEPS, int(math.ceil(delta / PHYSICS_SUBSTEP_S))))
    substep_dt = (delta / substeps) * 1.05
    while substep_dt * substeps < delta:
        substep_dt *= 1.05
    return substeps, substep_dt


def check_rate(hz: float) -> tuple[bool, str]:
    delta = 1.0 / max(0.1, hz)
    substeps, substep_dt = replicate(delta)
    # CARLA stores both as 32-bit floats; judge the constraints on what the
    # engine actually holds, not on the double the backend computed.
    d32, dt32 = float(F32(delta)), float(F32(substep_dt))
    prod = dt32 * substeps
    ok = (1 <= substeps <= MAX_SUBSTEPS) and d32 <= prod
    margin = prod - d32
    return ok, f"{hz:g} Hz delta={d32:.6f} substeps={substeps} dt={dt32:.6f} " \
               f"product={prod:.6f} margin={margin:.6f}"


def cur():
    code, parsed, _raw, _dt = A.http("GET", "/sessions/current", timeout=30.0)
    return parsed if isinstance(parsed, dict) else {}


def get_schema():
    code, parsed, _raw, _dt = A.http("GET", "/config/schema", timeout=30.0)
    return parsed if isinstance(parsed, dict) else {}


def run_rate_variant(hz: float, delta: float) -> dict | None:
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/preview_map",
                                   {"map": "Town10HD",
                                    "run": {"sync_mode": True,
                                            "fixed_delta_seconds": delta}})
    A.verdict(LOG, f"{delta} s ({hz:g} Hz): preview_map accepted", code == 200,
              "HTTP 200", f"HTTP {code}, state={(parsed or {}).get('state')}")
    st = A.wait_state(LOG, ("preview", "error"), timeout_s=180.0)
    A.verdict(LOG, f"{delta} s: preview reached with no error",
              st.get("state") == "preview" and not st.get("error"),
              "state=preview error=None",
              f"state={st.get('state')} error={st.get('error')!r}")
    sid = st.get("id")
    pr_preview = A.probe(f"t5_{hz:g}hz_preview", LOG)
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/start")
    A.verdict(LOG, f"{delta} s: start accepted", code == 200, "HTTP 200",
              f"HTTP {code}, {raw[:160]}")
    st = A.wait_state(LOG, ("running", "error"), timeout_s=90.0)
    A.verdict(LOG, f"{delta} s: running", st.get("state") == "running",
              "state=running",
              f"state={st.get('state')} error={st.get('error')!r} "
              f"fixed_delta={st.get('fixed_delta')}")
    time.sleep(2.5)
    pr = A.probe(f"t5_{hz:g}hz_run", LOG)
    if not pr:
        return None
    s = pr["settings"]
    d32 = float(F32(s["fixed_delta_seconds"] or 0.0))
    prod = float(s["max_substep_delta_time"] or 0.0) * int(s["max_substeps"] or 0)
    ok = 1 <= int(s["max_substeps"] or 0) <= MAX_SUBSTEPS and d32 <= prod
    A.verdict(LOG, f"{delta} s: live world settings satisfy both substep constraints",
              ok, "1<=max_substeps<=16 and fixed_delta<=max_substep_dt*max_substeps",
              f"sync={s['synchronous_mode']} fixed_delta={d32:.6f} "
              f"max_substeps={s['max_substeps']} "
              f"max_substep_delta_time={s['max_substep_delta_time']:.6f} "
              f"product={prod:.6f}")
    if pr_preview:
        ps = pr_preview["settings"]
        A.verdict(LOG, f"{delta} s: preview phase used 30 Hz with legal substeps",
                  abs((ps["fixed_delta_seconds"] or 0) - 0.0333333333) < 1e-4,
                  "preview fixed_delta ~0.033333",
                  f"preview fixed_delta={ps['fixed_delta_seconds']} "
                  f"substeps={ps['max_substeps']} dt={ps['max_substep_delta_time']}")
    return pr


def scan_logs() -> None:
    patterns = ["max_substep", "is greater than", "not valid", "not guaranteed",
                "Be very careful", "Substep", "apply_settings", "ApplySettings"]
    for name in ("editor-accept26.log", "backend.out.log", "backend.err.log"):
        path = os.path.join(A.EVD, name)
        if not os.path.exists(path):
            A.note(LOG, f"log scan for {name}", "file missing")
            continue
        hits = {p: 0 for p in patterns}
        lines = 0
        with open(path, "r", encoding="utf-8", errors="replace") as fh:
            for line in fh:
                lines += 1
                for p in patterns:
                    if p in line:
                        hits[p] += 1
        A.log(LOG, f"[logs] {name}: {lines} lines, hits={hits}")
        substep_hits = sum(hits[p] for p in
                           ("max_substep", "is greater than", "not valid",
                            "not guaranteed", "Be very careful", "Substep"))
        A.verdict(LOG, f"{name}: zero substep warnings",
                  substep_hits == 0, "0 hits",
                  f"{substep_hits} hits (split: {hits})")


def main() -> int:
    A.log(LOG, f"=== T5 substepping ({A.BASE}) ===")
    schema = get_schema()
    fds = (schema.get("properties", {}).get("run", {})
                 .get("properties", {}).get("fixed_delta_seconds", {}))
    A.log(LOG, f"[schema] run.fixed_delta_seconds = {fds}")
    lo = float(fds.get("minimum", 0.01))
    hi = float(fds.get("maximum", 0.5))
    A.verdict(LOG, "panel range is 0.01-0.5 s (2-100 Hz)", (lo, hi) == (0.01, 0.5),
              "minimum=0.01 maximum=0.5", f"minimum={lo} maximum={hi}")

    # --- static sweep over the whole allowed range -------------------------
    rates = []
    r = 2.0
    while r <= 100.0001:
        rates.append(round(r, 4))
        r += 0.05
    rates += [2.0, 5.0, 20.0, 30.0, 100.0]
    bad = []
    min_margin = 1e9
    min_margin_hz = 0.0
    for hz in rates:
        ok, line = check_rate(hz)
        if not ok:
            bad.append(line)
        margin = float(line.split("margin=")[1])
        if margin < min_margin:
            min_margin, min_margin_hz = margin, hz
    A.log(LOG, f"[static] rates={len(rates)} violations={len(bad)} "
               f"min margin={min_margin:.6f} s at {min_margin_hz:g} Hz")
    A.verdict(LOG, "float32 emulation of _set_settings: zero violations over 2-100 Hz",
              not bad, "no (hz, substeps, dt) violating either constraint",
              f"{len(bad)} violations" + (f", first: {bad[0]}" if bad else ""))
    for hz in (2.0, 5.0, 20.0, 30.0, 100.0):
        A.log(LOG, "[static] " + check_rate(hz)[1])

    # --- live settings of the session T2/T3/T4 left running ----------------
    st = cur()
    A.log(LOG, f"[live] session={st.get('id')} state={st.get('state')} "
               f"fixed_delta(reported)={st.get('fixed_delta')}")
    pr = A.probe("t5_baseline", LOG)
    if pr:
        s = pr["settings"]
        d32 = float(F32(s["fixed_delta_seconds"] or 0.0))
        prod = float(s["max_substep_delta_time"] or 0.0) * int(s["max_substeps"] or 0)
        A.verdict(LOG, "live 20 Hz session satisfies both substep constraints",
                  1 <= int(s["max_substeps"] or 0) <= 16 and d32 <= prod,
                  "1<=max_substeps<=16 and fixed_delta<=dt*substeps",
                  f"fixed_delta={d32:.6f} max_substeps={s['max_substeps']} "
                  f"dt={s['max_substep_delta_time']:.6f} product={prod:.6f}")

    # --- live variants at the range ends ----------------------------------
    for delta in (0.01, 0.2, 0.5):
        run_rate_variant(1.0 / delta, delta)

    scan_logs()
    A.done("t5_substeps.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
