"""T7 - the third weather write path on a session that has no world yet.

`POST /sessions/{id}/weather` must reject an illegal body even when the session
is in `created` state (no world, nothing to apply), because that is precisely the
"reject before touching anything" promise of statement 1. Session.set_weather
documents this; here it is measured.
"""
from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t7_created_state.log"


def main() -> int:
    A.log(LOG, f"=== T7 weather write on a created (worldless) session ({A.BASE}) ===")
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions", {"map": "Town10HD"})
    sid = (parsed or {}).get("id")
    A.verdict(LOG, "a session can be created without previewing",
              code == 200 and (parsed or {}).get("state") == "created",
              "HTTP 200, state=created", f"HTTP {code}, state={(parsed or {}).get('state')} id={sid}")

    bad = [
        ("custom.cloudiness=500", {"preset": "custom", "custom": {"cloudiness": 500}}),
        ("custom.cloudiness=true", {"preset": "custom", "custom": {"cloudiness": True}}),
        ("preset=NotAPreset", {"preset": "NotAPreset"}),
    ]
    for label, body in bad:
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/weather", body)
        detail = (parsed or {}).get("detail") if isinstance(parsed, dict) else None
        A.verdict(LOG, f"created-state /weather rejects {label}",
                  code == 400 and bool(detail),
                  "HTTP 400 with a detail", f"HTTP {code} in {dt:.0f} ms, detail={detail!r}")

    code, parsed, raw, dt = A.call(LOG, "GET", f"/sessions/{sid}")
    A.verdict(LOG, "the rejected writes left the created session untouched",
              code == 200 and (parsed or {}).get("state") == "created"
              and not (parsed or {}).get("error"),
              "state=created, error=None",
              f"state={(parsed or {}).get('state')} error={(parsed or {}).get('error')!r}")

    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/destroy")
    A.log(LOG, f"[t7] cleanup destroy {sid} -> HTTP {code} state={(parsed or {}).get('state')}")
    A.done("t7_created_state.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
