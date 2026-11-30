"""T4 - statement 3 (a boolean is not a number) plus the valid-value regressions.

Every accepted write is verified against the live world through a second
read-only client, never against the backend's own echo.
"""
from __future__ import annotations

import os
import sys

import carla

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t4_values.log"
TOL = 1e-3
FIELDS = A.WEATHER_FIELDS


def cur():
    code, parsed, _raw, _dt = A.http("GET", "/sessions/current", timeout=30.0)
    return parsed if isinstance(parsed, dict) else {}


def sid() -> str:
    return cur().get("id") or ""


def live(tag: str):
    pr = A.probe(tag, LOG)
    return pr["weather"] if pr else None


def diff_want(got: dict, want: dict) -> str:
    out = []
    for k in FIELDS:
        if got is None or k not in got or k not in want:
            out.append(f"{k}: missing")
            continue
        if abs(float(got[k]) - float(want[k])) > TOL:
            out.append(f"{k}: want {want[k]} got {got[k]}")
    return "; ".join(out)


def want_of(obj) -> dict:
    return {k: float(getattr(obj, k)) for k in FIELDS}


def baseline() -> dict:
    return want_of(carla.WeatherParameters.ClearNoon)


def main() -> int:
    A.log(LOG, f"=== T4 values ({A.BASE}) ===")
    s = sid()
    A.verdict(LOG, "a session exists to write weather into", bool(s),
              "non-empty session id", s)
    if not s:
        A.done("t4_values.py")
        return 1
    base = baseline()
    A.log(LOG, f"[t4] ClearNoon reference: cloudiness={base['cloudiness']} "
               f"sun_altitude_angle={base['sun_altitude_angle']}")

    # 1) live readback matches ClearNoon before we touch anything
    got = live("t4_before")
    d = diff_want(got, base) if got else "no probe"
    A.verdict(LOG, "live world starts at the ClearNoon baseline", d == "",
              "all 14 fields == ClearNoon", d or "equal")

    # 2) booleans are not numbers
    for key, value, label in [
        ("cloudiness", True, "true"),
        ("cloudiness", False, "false"),
        ("wind_intensity", True, "true"),
        ("fog_density", True, "true"),
        ("dust_storm", True, "true"),
    ]:
        body = {"preset": "custom", "custom": {key: value}}
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather", body)
        detail = parsed.get("detail") if isinstance(parsed, dict) else raw
        A.verdict(LOG, f"boolean {label} rejected for weather.custom.{key}",
                  code == 400, "HTTP 400 naming the field and the type",
                  f"HTTP {code} in {dt:.0f} ms, detail={detail!r}")
        A.verdict(LOG, f"rejection message for {key}={label} names field + boolean",
                  isinstance(detail, str) and key in detail and "布尔" in detail,
                  f"detail contains {key!r} and '布尔'", repr(detail))

    got = live("t4_after_bools")
    d = diff_want(got, base) if got else "no probe"
    A.verdict(LOG, "rejected booleans left the live weather untouched", d == "",
              "all 14 fields == ClearNoon", d or "equal")

    # 3) valid numbers still work, and land in the world
    for key, value in [("cloudiness", 37), ("cloudiness", 0), ("cloudiness", 100),
                       ("sun_altitude_angle", -45), ("sun_altitude_angle", 90)]:
        body = {"preset": "custom", "custom": {key: value}}
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather", body)
        A.verdict(LOG, f"valid {key}={value} accepted", code == 200, "HTTP 200",
                  f"HTTP {code}, {raw[:200]}")
        got = live(f"t4_num_{key}_{value}")
        A.verdict(LOG, f"valid {key}={value} reached the live world",
                  got is not None and abs(float(got[key]) - value) <= TOL,
                  f"live {key} == {value}",
                  f"live {key} == {got[key] if got else 'no probe'}")

    body = {"preset": "custom", "custom": {"cloudiness": 50, "precipitation": 30,
                                           "wind_intensity": 20,
                                           "sun_altitude_angle": 45, "fog_density": 10}}
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather", body)
    A.verdict(LOG, "multi-field valid custom accepted", code == 200, "HTTP 200",
              f"HTTP {code}, {raw[:200]}")
    got = live("t4_multi")
    want = {"cloudiness": 50, "precipitation": 30, "wind_intensity": 20,
            "sun_altitude_angle": 45, "fog_density": 10}
    d = "; ".join(f"{k}: want {v} got {got[k]}" for k, v in want.items()
                  if got is None or abs(float(got[k]) - v) > TOL)
    A.verdict(LOG, "multi-field custom reached the live world", d == "",
              "all five fields match", d or "all five match")
    others = {k: base[k] for k in FIELDS if k not in want}
    d2 = "; ".join(f"{k}: want {v} got {got[k]}" for k, v in others.items()
                   if got is None or abs(float(got[k]) - v) > TOL)
    A.verdict(LOG, "a partial custom keeps the ClearNoon value for fields not given",
              d2 == "", "the other 9 fields == ClearNoon", d2 or "all 9 match")

    # 4) out-of-range boundaries, and the message pinning field + range
    for key, value, lo, hi in [("cloudiness", 101, 0, 100),
                               ("cloudiness", -1, 0, 100),
                               ("sun_altitude_angle", -91, -90, 90),
                               ("sun_altitude_angle", 91, -90, 90)]:
        body = {"preset": "custom", "custom": {key: value}}
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather", body)
        detail = parsed.get("detail") if isinstance(parsed, dict) else raw
        ok = (code == 400 and isinstance(detail, str) and key in detail
              and str(lo) in detail and str(hi) in detail and str(value) in detail)
        A.verdict(LOG, f"{key}={value} rejected with field+range+value in the message",
                  ok, f"400, detail contains {key!r}, {lo}, {hi}, {value}",
                  f"HTTP {code}, detail={detail!r}")

    # 5) what "leaving it blank" means on a live session.
    #    Session.set_weather documents `custom=None` as "keep the block already
    #    stored", so an absent key must NOT reset the weather; an explicit empty
    #    object must. Both are asserted as documented rather than assumed equal.
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather",
                                   {"preset": "custom"})
    A.verdict(LOG, "custom absent accepted", code == 200, "HTTP 200",
              f"HTTP {code}, {raw[:200]}")
    got = live("t4_custom_absent")
    want_kept = {"cloudiness": 50, "precipitation": 30, "wind_intensity": 20,
                 "sun_altitude_angle": 45, "fog_density": 10}
    d = "; ".join(f"{k}: want {v} got {got[k]}" for k, v in want_kept.items()
                  if got is None or abs(float(got[k]) - v) > TOL)
    A.verdict(LOG, "custom absent keeps the stored custom block (partial update, not a reset)",
              d == "", "the five fields of the previous write stay in the world",
              d or "unchanged")

    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather",
                                   {"preset": "custom", "custom": {}})
    A.verdict(LOG, "custom empty object accepted", code == 200, "HTTP 200",
              f"HTTP {code}, {raw[:200]}")
    got = live("t4_custom_empty")
    d = diff_want(got, base) if got else "no probe"
    A.verdict(LOG, "custom empty object falls back to the ClearNoon baseline", d == "",
              "all 14 fields == ClearNoon", d or "equal")

    # 6) the six built-in presets, compared field by field with CARLA itself
    presets = ["ClearNoon", "CloudyNoon", "WetNoon", "HardRainNoon",
               "ClearSunset", "MidRainyNight"]
    for name in presets:
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather",
                                       {"preset": name})
        A.verdict(LOG, f"preset {name} accepted", code == 200, "HTTP 200",
                  f"HTTP {code}, {raw[:160]}")
        got = live(f"t4_preset_{name}")
        d = diff_want(got, want_of(getattr(carla.WeatherParameters, name))) if got else "no probe"
        A.verdict(LOG, f"preset {name} matches carla.WeatherParameters.{name} in the world",
                  d == "", "all 14 fields equal", d or "equal")

    # 7) restoring the baseline, then prove the session is still healthy
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{s}/weather",
                                   {"preset": "ClearNoon"})
    st = cur()
    tick0 = st.get("tick") or 0
    A.log(LOG, f"[t4] after all writes: state={st.get('state')} tick={tick0} "
               f"error={st.get('error')!r}")
    import time
    time.sleep(2.0)
    st = cur()
    A.verdict(LOG, "valid weather writes did not disturb the running session",
              st.get("state") == "running" and not st.get("error")
              and (st.get("tick") or 0) > tick0,
              "state=running, tick advancing",
              f"state={st.get('state')} tick={tick0}->{st.get('tick')} "
              f"error={st.get('error')!r}")

    # 8) unknown session id is a clean 400, not a 500
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/does-not-exist/weather",
                                   {"preset": "ClearNoon"})
    A.verdict(LOG, "weather on an unknown session id is a clean error",
              code in (400, 404), "400/404", f"HTTP {code}, {raw[:160]}")

    A.done("t4_values.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
