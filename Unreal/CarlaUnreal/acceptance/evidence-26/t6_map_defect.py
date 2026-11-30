"""T6 - the map field still shows the symptom the weather field no longer has.

Out-of-scope for the three statements (they are about weather values), measured
anyway because "illegal input must be refused on click" is the stated principle:
`validate_new_session_config` only checks the EXCLUDED_MAPS deny-list, so any
other unknown map name is accepted with HTTP 200 and only fails later, and
`preview_map` destroys the operator's running session on the way there.

Run LAST: it deliberately destroys whatever session is live.
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t6_map_defect.log"


def cur():
    code, parsed, _raw, _dt = A.http("GET", "/sessions/current", timeout=30.0)
    return parsed if isinstance(parsed, dict) else {}


def main() -> int:
    A.log(LOG, f"=== T6 map-field behaviour ({A.BASE}) ===")
    st0 = cur()
    sid = st0.get("id")
    base = A.probe("t6_base", LOG)
    A.verdict(LOG, "a running session exists to be destroyed by the bad map",
              st0.get("state") == "running" and bool(sid),
              "state=running", f"state={st0.get('state')} id={sid}")

    # 1) preview_map with an unknown map: does it refuse at click time?
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/preview_map",
                                   {"map": "NotAMap"})
    A.log(LOG, f"[t6] DEFECT-EVIDENCE preview_map(NotAMap) -> HTTP {code} "
               f"state={(parsed or {}).get('state')} error={(parsed or {}).get('error')!r}")
    A.verdict(LOG, "DEFECT: preview_map(unknown map) is refused on click",
              code == 400, "HTTP 400", f"HTTP {code} in {dt:.0f} ms")

    st = A.wait_state(LOG, ("preview", "running", "error"), timeout_s=60.0)
    A.log(LOG, f"[t6] DEFECT-EVIDENCE settled as: state={st.get('state')} "
               f"error={st.get('error')!r} id={st.get('id')}")
    A.verdict(LOG, "DEFECT: unknown map error arrives only after a 200",
              st.get("state") == "error", "state=error (the deferred error)",
              f"state={st.get('state')} error={st.get('error')!r}")

    # 2) the operator's session that was running before the click
    code, parsed, _raw, _dt = A.http("GET", f"/sessions/{sid}", timeout=30.0)
    A.log(LOG, f"[t6] DEFECT-EVIDENCE old session {sid} after the click: "
               f"state={(parsed or {}).get('state')} error={(parsed or {}).get('error')!r}")
    A.verdict(LOG, "DEFECT: the previously running session survived the bad map",
              (parsed or {}).get("state") == "running",
              "state=running", f"HTTP {code} state={(parsed or {}).get('state')}")
    after = A.probe("t6_after_badmap", LOG)
    if base and after:
        before_ids = [v["id"] for v in base.get("vehicles", [])]
        after_ids = [v["id"] for v in after.get("vehicles", [])]
        A.log(LOG, f"[t6] DEFECT-EVIDENCE vehicles before={before_ids} after={after_ids} "
                   f"spectator_before={base.get('spectator')} spectator_after={after.get('spectator')}")
        gone = not any(i in after_ids for i in before_ids)
        A.verdict(LOG, "DEFECT: the operator's actors were torn down by the bad map",
                  gone, "none of the previous vehicle ids remain in the world",
                  f"before={before_ids} after={after_ids} "
                  f"sync={after['settings']['synchronous_mode']}")

    # 3) POST /sessions with an unknown map: 200 with a session that will die
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions",
                                   {"map": "NotAMap", "weather": {"preset": "ClearNoon"}})
    A.log(LOG, f"[t6] DEFECT-EVIDENCE POST /sessions(NotAMap) -> HTTP {code} "
               f"id={(parsed or {}).get('id')} state={(parsed or {}).get('state')} "
               f"error={(parsed or {}).get('error')!r}")
    A.verdict(LOG, "DEFECT: POST /sessions(unknown map) is refused on click",
              code == 400, "HTTP 400",
              f"HTTP {code} in {dt:.0f} ms, state={(parsed or {}).get('state')}")

    # 4) control: an excluded map IS refused on click
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/preview_map",
                                   {"map": "Town12"})
    A.verdict(LOG, "control: excluded map Town12 is refused on click",
              code == 400, "HTTP 400",
              f"HTTP {code}, detail={(parsed or {}).get('detail') if isinstance(parsed, dict) else raw!r}")

    # 5) cleanup: destroy the bogus session T6 left current
    st = cur()
    if st.get("id"):
        code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{st.get('id')}/destroy")
        A.log(LOG, f"[t6] cleanup destroy {st.get('id')} -> HTTP {code} "
                   f"state={(parsed or {}).get('state')}")

    A.done("t6_map_defect.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
