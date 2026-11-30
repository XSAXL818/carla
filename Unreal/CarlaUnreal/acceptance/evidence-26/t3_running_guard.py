"""T3 - statements 1 + 2 on a LIVE world.

Statement 1: an illegal weather value must be refused the moment it is
submitted, never "200 then error a second later".
Statement 2: that refusal must not cost the operator the session they are using.

"Still alive" is judged from the simulator itself (a second read-only client):
the frame counter keeps advancing, the very same vehicle actors (ego + traffic)
are still spawned, the ego is still where the product says it is, the spectator
camera the panel renders through is still there, and the world's weather was not
half-applied.

Note: the platform spawns no camera *sensors*; `status.cameras` are spectator
poses (the panel's views). So the camera evidence here is the spectator
transform, read with `world.get_spectator()`, plus the ego pose cross-check.
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t3_running_guard.log"
TOL = 1e-3

BAD = {"preset": "custom", "custom": {"cloudiness": 500}}
PARTIAL_BAD = {"preset": "custom", "custom": {"cloudiness": 37, "precipitation": 500}}


def cur():
    code, parsed, _raw, _dt = A.http("GET", "/sessions/current", timeout=30.0)
    return parsed if isinstance(parsed, dict) else {}


def sessions_count():
    code, parsed, _raw, _dt = A.http("GET", "/sessions", timeout=30.0)
    if isinstance(parsed, dict):
        return len(parsed.get("sessions", [])), parsed.get("current")
    return -1, None


def same_weather(a: dict, b: dict) -> str:
    diffs = [f"{k}: {a['weather'][k]} -> {b['weather'][k]}" for k in A.WEATHER_FIELDS
             if abs(float(a["weather"][k]) - float(b["weather"][k])) > TOL]
    return ", ".join(diffs)


def ego_near(pr: dict, st: dict):
    """The vehicle the product calls ego: nearest one to the ego pose it reports."""
    ego = st.get("ego") or {}
    veh = pr.get("vehicles") or []
    if not veh or "x" not in ego:
        return None, 1e9
    best = min(veh, key=lambda v: (v["loc"][0] - ego["x"]) ** 2
               + (v["loc"][1] - ego["y"]) ** 2)
    dist = ((best["loc"][0] - ego["x"]) ** 2
            + (best["loc"][1] - ego["y"]) ** 2) ** 0.5
    return best, dist


def alive_check(tag: str, sid: str, base_status: dict, base_probe: dict,
                what: str) -> dict | None:
    """After 2 s, prove from the simulator that the same session is still running."""
    time.sleep(2.0)
    st = cur()
    pr = A.probe(tag, LOG)
    tick_ok = (st.get("tick") or 0) > (base_status.get("tick") or 0)
    A.verdict(LOG, f"{what}: session survived (same id, still running, no error)",
              st.get("id") == sid and st.get("state") == "running" and not st.get("error"),
              f"id={sid} state=running error=None",
              f"id={st.get('id')} state={st.get('state')} error={st.get('error')!r}")
    A.verdict(LOG, f"{what}: tick still advancing 2 s later", tick_ok,
              f"tick > {base_status.get('tick')}", f"tick={st.get('tick')}")
    if pr is None:
        A.note(LOG, f"{what}: independent world probe",
               "probe failed - aliveness not proven from the simulator")
        return None
    A.verdict(LOG, f"{what}: CA frame advanced 2 s later",
              pr["frame"] > base_probe["frame"], f"frame > {base_probe['frame']}",
              f"frame={pr['frame']} (tick_error={pr.get('tick_error')})")
    base_ids = [v["id"] for v in base_probe["vehicles"]]
    now_ids = [v["id"] for v in pr["vehicles"]]
    A.verdict(LOG, f"{what}: same vehicle actors still spawned (ego + traffic)",
              now_ids == base_ids and len(now_ids) >= 1,
              f"vehicle ids {base_ids}", f"vehicle ids {now_ids}")
    ego, dist = ego_near(pr, st)
    A.verdict(LOG, f"{what}: ego still where the product reports it",
              ego is not None and dist <= 30.0,
              "a vehicle within 30 m of status.ego",
              f"nearest vehicle to status.ego: "
              f"{None if ego is None else (ego['id'], ego['type'], ego['loc'])} at "
              f"{dist:.1f} m")
    A.verdict(LOG, f"{what}: session still on the requested map",
              "Town10HD" in (pr.get("map") or ""), "map contains Town10HD",
              f"map={pr.get('map')}")
    spec0 = base_probe.get("spectator") or {}
    spec1 = pr.get("spectator") or {}
    spec_ok = bool(spec1) and "error" not in spec1 and all(
        k in spec1 for k in ("loc", "pitch", "yaw"))
    A.verdict(LOG, f"{what}: camera (spectator the panel renders through) still present",
              spec_ok, "spectator transform readable",
              f"spectator={spec1}")
    if spec_ok and (spec0.get("loc") != spec1.get("loc")
                    or spec0.get("yaw") != spec1.get("yaw")):
        A.verdict(LOG, f"{what}: camera still driven by the session (pose changed)", True,
                  "spectator pose differs from the baseline",
                  f"{spec0} -> {spec1}")
    elif spec_ok:
        A.note(LOG, f"{what}: camera motion",
               f"spectator pose unchanged over 2 s ({spec1}) - presence proven, "
               "motion not (ego may be stationary)")
    diff = same_weather(base_probe, pr)
    A.verdict(LOG, f"{what}: weather untouched by the rejected write", diff == "",
              "all 14 fields unchanged", diff or "unchanged")
    return pr


def main() -> int:
    A.log(LOG, f"=== T3 live-world guard ({A.BASE}) ===")
    st0 = cur()
    sid = st0.get("id")
    A.log(LOG, f"[t3] baseline id={sid} state={st0.get('state')} tick={st0.get('tick')} "
               f"sim_time={st0.get('sim_time')} ego={st0.get('ego')} "
               f"cameras={st0.get('cameras')}")
    A.verdict(LOG, "baseline session is running before the illegal writes",
              st0.get("state") == "running" and bool(sid),
              "state=running with an id", f"state={st0.get('state')} id={sid}")
    base_probe = A.probe("t3_base", LOG)
    if base_probe is None:
        A.note(LOG, "independent baseline probe", "probe failed - cannot judge aliveness")
        A.done("t3_running_guard.py")
        return 1
    base_status = st0

    # --- A. illegal value on the live session's own weather endpoint --------
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/weather", BAD)
    A.verdict(LOG, "A: POST /sessions/{id}/weather custom.cloudiness=500 rejected at once",
              code == 400, "HTTP 400 with a field/range detail",
              f"HTTP {code} in {dt:.0f} ms, detail={parsed.get('detail') if isinstance(parsed, dict) else raw!r}")
    base_probe = alive_check("t3_after_weather_bad", sid, base_status, base_probe,
                             "A(weather 500)")

    # --- B. atomicity: a good field must not be applied before a bad one ----
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/weather", PARTIAL_BAD)
    A.verdict(LOG, "B: mixed valid+invalid custom rejected",
              code == 400, "HTTP 400",
              f"HTTP {code}, detail={parsed.get('detail') if isinstance(parsed, dict) else raw!r}")
    pr = A.probe("t3_after_partial", LOG)
    if pr:
        diff = same_weather(base_probe, pr)
        A.verdict(LOG, "B: rejected mixed write applied nothing (no partial apply)",
                  diff == "", "cloudiness stays at baseline",
                  diff or f"cloudiness={pr['weather']['cloudiness']}")

    # --- C. unknown preset on a live session --------------------------------
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/weather",
                                   {"preset": "NotAPreset"})
    A.verdict(LOG, "C: unknown preset on live session rejected",
              code == 400, "HTTP 400", f"HTTP {code}, {raw[:200]}")
    base_probe = alive_check("t3_after_unknown_preset", sid, base_status, base_probe,
                             "C(unknown preset)")

    # --- D. statement 2's exact scenario: bad weather while clicking 进场 ----
    n0, cur0 = sessions_count()
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/preview_map",
                                   {"map": "Town10HD", "weather": BAD})
    A.verdict(LOG, "D: preview_map with cloudiness=500 rejected", code == 400,
              "HTTP 400", f"HTTP {code} in {dt:.0f} ms, "
                          f"detail={parsed.get('detail') if isinstance(parsed, dict) else raw!r}")
    n1, cur1 = sessions_count()
    A.verdict(LOG, "D: rejected preview_map did not create/destroy a session",
              n1 == n0 and cur1 == cur0, f"sessions={n0} current={cur0}",
              f"sessions={n1} current={cur1}")
    base_probe = alive_check("t3_after_preview_bad", sid, base_status, base_probe,
                             "D(preview_map 500)")

    # --- E. POST /sessions with a bad weather block while running -----------
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions",
                                   {"map": "Town10HD", "weather": BAD})
    A.verdict(LOG, "E: POST /sessions with cloudiness=500 rejected", code == 400,
              "HTTP 400", f"HTTP {code} in {dt:.0f} ms, {raw[:200]}")
    n2, cur2 = sessions_count()
    A.verdict(LOG, "E: rejected create left the running session as current",
              n2 == n0 and cur2 == sid, f"sessions={n0} current={sid}",
              f"sessions={n2} current={cur2}")

    # --- F. a bad map is a separate (out-of-scope) defect, see t6 ----------
    # `NotAMap` is NOT rejected at create time (validate_new_session_config only
    # checks the EXCLUDED_MAPS deny-list), so it would destroy the running
    # session here. That is measured on its own in t6_map_defect.py, after this
    # session has served the weather statements.

    # --- G. repeat the illegal write: still rejected, still alive -----------
    for i in range(2):
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/weather", BAD)
        A.verdict(LOG, f"G{i}: repeated illegal write still rejected", code == 400,
                  "HTTP 400", f"HTTP {code}, {raw[:160]}")
        time.sleep(1.2)
        st = cur()
        A.verdict(LOG, f"G{i}: state is not 'error' one second later",
                  st.get("state") == "running" and not st.get("error"),
                  "state=running, error=None",
                  f"state={st.get('state')} error={st.get('error')!r} tick={st.get('tick')}")
        A.verdict(LOG, f"G{i}: tick advanced over that second",
                  (st.get("tick") or 0) > (base_status.get("tick") or 0),
                  f"tick > {base_status.get('tick')}", f"tick={st.get('tick')}")

    A.done("t3_running_guard.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
