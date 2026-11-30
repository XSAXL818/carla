"""T1 - cold path: does every weather-writing / session-creating endpoint reject
an illegal weather block at request time (no 200-then-error), with no side effect?

Runs against a fresh backend with NO session yet.
"""
from __future__ import annotations

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t1_cold_invalid.log"


def sessions_now() -> tuple[int, object]:
    code, parsed, _raw, _dt = A.http("GET", "/sessions", timeout=30.0)
    if code != 200 or not isinstance(parsed, dict):
        return -1, None
    return len(parsed.get("sessions", [])), parsed.get("current")


CASES = [
    ("custom.cloudiness=500", {"map": "Town10HD",
                               "weather": {"preset": "custom",
                                           "custom": {"cloudiness": 500}}}),
    ("custom.cloudiness=true", {"map": "Town10HD",
                                "weather": {"preset": "custom",
                                            "custom": {"cloudiness": True}}}),
    ("custom.cloudiness=\"abc\"", {"map": "Town10HD",
                                   "weather": {"preset": "custom",
                                               "custom": {"cloudiness": "abc"}}}),
    ("custom unknown field cw", {"map": "Town10HD",
                                 "weather": {"preset": "custom",
                                             "custom": {"cw": 1}}}),
    ("custom.sun_altitude_angle=-400", {"map": "Town10HD",
                                        "weather": {"preset": "custom",
                                                    "custom": {"sun_altitude_angle": -400}}}),
    ("custom not an object", {"map": "Town10HD",
                              "weather": {"preset": "custom", "custom": "nope"}}),
    ("unknown preset NotAPreset", {"map": "Town10HD",
                                   "weather": {"preset": "NotAPreset"}}),
    ("preset is int 5", {"map": "Town10HD", "weather": {"preset": 5}}),
    ("weather block is not an object", {"map": "Town10HD", "weather": "ClearNoon"}),
    ("missing map field", {"weather": {"preset": "custom",
                                       "custom": {"cloudiness": 500}}}),
]

RAW_CASES = [
    ("custom.cloudiness=NaN", '{"map":"Town10HD","weather":{"preset":"custom",'
                              '"custom":{"cloudiness":NaN}}}'),
    ("custom.cloudiness=Infinity", '{"map":"Town10HD","weather":{"preset":"custom",'
                                   '"custom":{"cloudiness":Infinity}}}'),
]


def main() -> int:
    A.log(LOG, f"=== T1 cold-path rejection ({A.BASE}) ===")
    n0, cur0 = sessions_now()
    A.log(LOG, f"[cold] baseline sessions={n0} current={cur0}")
    A.verdict(LOG, "cold baseline has no session", n0 == 0,
              "0 sessions, current None", f"{n0} sessions, current={cur0}")

    for endpoint in ("/sessions", "/sessions/preview_map"):
        for label, body in CASES:
            nb, curb = sessions_now()
            code, parsed, raw, dt = A.call(LOG, "POST", endpoint, body)
            # 422 is FastAPI's own body-level rejection (missing map): also
            # "no success and no side effect", accepted as a rejection.
            ok = code in (400, 422)
            detail = parsed.get("detail") if isinstance(parsed, dict) else raw
            A.verdict(LOG, f"{endpoint} rejects {label}",
                      ok, "HTTP 400/422 and a detail message",
                      f"HTTP {code} in {dt:.0f} ms, detail={detail!r}")
            n, cur = sessions_now()
            A.verdict(LOG, f"{endpoint} {label}: no session created / switched",
                      n == nb and cur == curb, f"sessions={nb} current={curb}",
                      f"sessions={n} current={cur}")

    for label, raw_body in RAW_CASES:
        for endpoint in ("/sessions", "/sessions/preview_map"):
            nb, curb = sessions_now()
            code, parsed, raw, dt = A.call(LOG, "POST", endpoint, raw_body=raw_body)
            detail = parsed.get("detail") if isinstance(parsed, dict) else raw
            A.verdict(LOG, f"{endpoint} rejects non-finite {label}",
                      code in (400, 422), "HTTP 400/422",
                      f"HTTP {code} in {dt:.0f} ms, detail={detail!r}")
            n, cur = sessions_now()
            A.verdict(LOG, f"{endpoint} {label}: no session created / switched",
                      n == nb and cur == curb, f"sessions={nb} current={curb}",
                      f"sessions={n} current={cur}")

    n1, cur1 = sessions_now()
    A.log(LOG, f"[cold] final sessions={n1} current={cur1}")
    A.verdict(LOG, "cold rejections left zero sessions behind",
              n1 == 0 and cur1 is None, "0 sessions, current None",
              f"{n1} sessions, current={cur1}")

    # The advertised contract, for the report: which fields/bounds the API
    # itself publishes (the UI builds its inputs from this).
    code, parsed, _raw, _dt = A.http("GET", "/weather", timeout=30.0)
    with open(os.path.join(A.EVD, "catalog_weather.json"), "w", encoding="utf-8") as fh:
        json.dump(parsed, fh, ensure_ascii=False, indent=1)
    presets = [p.get("id") for p in (parsed or {}).get("presets", [])] \
        if isinstance(parsed, dict) else parsed
    A.log(LOG, f"[catalog] GET /weather presets={presets}")
    custom = (parsed or {}).get("custom") or {} if isinstance(parsed, dict) else {}
    keys = [(k.get("key"), k.get("min"), k.get("max")) for k in custom.get("params", [])]
    A.log(LOG, f"[catalog] GET /weather custom.id={custom.get('id')} keys={keys}")

    code, parsed, _raw, _dt = A.http("GET", "/config/schema", timeout=30.0)
    with open(os.path.join(A.EVD, "catalog_schema.json"), "w", encoding="utf-8") as fh:
        json.dump(parsed, fh, ensure_ascii=False, indent=1)
    run = (parsed or {}).get("properties", {}).get("run", {}).get("properties", {}) \
        if isinstance(parsed, dict) else {}
    A.log(LOG, f"[catalog] schema run.fixed_delta_seconds="
               f"{run.get('fixed_delta_seconds')}")
    A.log(LOG, f"[catalog] schema top-level required={(parsed or {}).get('required')}")
    A.done("t1_cold_invalid.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
