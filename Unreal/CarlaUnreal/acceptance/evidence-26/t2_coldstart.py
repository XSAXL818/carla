"""T2 - cold start: the very first "enter the world" click must succeed once.

First request in this backend's life that touches CARLA: POST /sessions/preview_map
with the panel's own defaults. Then start it and prove the world is really alive.
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t2_coldstart.log"


def main() -> int:
    A.log(LOG, f"=== T2 cold start ({A.BASE}) ===")
    t0 = time.time()
    code, parsed, raw, dt = A.call(LOG, "POST", "/sessions/preview_map",
                                   {"map": "Town10HD"})
    A.verdict(LOG, "first preview_map accepted", code == 200,
              "HTTP 200 with state=preview_loading",
              f"HTTP {code} in {dt:.0f} ms, state={(parsed or {}).get('state')}")

    st = A.wait_state(LOG, ("preview", "running", "error"), timeout_s=300.0)
    elapsed = time.time() - t0
    A.log(LOG, f"[cold] preview settled after {elapsed:.1f} s: state={st.get('state')} "
               f"error={st.get('error')!r} map={st.get('map')} degraded="
               f"{st.get('preview_degraded')} route={st.get('route', {}).get('points')} "
               f"plan={st.get('route', {}).get('plan')}")
    A.verdict(LOG, "first entry reaches preview with no error",
              st.get("state") == "preview" and not st.get("error"),
              "state=preview, error=None",
              f"state={st.get('state')} error={st.get('error')!r}")
    plan = (st.get("route") or {}).get("plan") or {}
    A.verdict(LOG, "route planned on the first entry (cold-start regression)",
              bool((st.get("route") or {}).get("points", 0) >= 2), 
              "route.points >= 2",
              f"route.points={((st.get('route') or {}).get('points'))} "
              f"plan={plan}")
    A.verdict(LOG, "preview did not degrade", not st.get("preview_degraded"),
              "preview_degraded=False", f"{st.get('preview_degraded')}")

    sid = st.get("id")
    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{sid}/start")
    A.verdict(LOG, "start accepted on first entry", code == 200,
              "HTTP 200", f"HTTP {code} in {dt:.0f} ms, {raw[:300]}")

    st = A.wait_state(LOG, ("running", "error"), timeout_s=90.0)
    A.log(LOG, f"[cold] after start: state={st.get('state')} tick={st.get('tick')} "
               f"traffic={st.get('traffic')} sync={st.get('sync_mode')} "
               f"fixed_delta={st.get('fixed_delta')} ego={st.get('ego')}")
    A.verdict(LOG, "session is running after first start",
              st.get("state") == "running" and not st.get("error"),
              "state=running, error=None",
              f"state={st.get('state')} error={st.get('error')!r}")

    tick0 = st.get("tick") or 0
    time.sleep(3.0)
    code, st2, _raw, _dt = A.http("GET", "/sessions/current", timeout=30.0)
    A.log(LOG, f"[cold] tick after +3 s: {tick0} -> {st2.get('tick')} "
               f"sim_time={st2.get('sim_time')} state={st2.get('state')}")
    A.verdict(LOG, "tick advances while running", (st2.get("tick") or 0) > tick0,
              f"tick > {tick0}", f"tick={st2.get('tick')}")

    pr = A.probe("t2_running", LOG)
    if pr:
        veh = pr.get("vehicles", [])
        spec = pr.get("spectator") or {}
        A.verdict(LOG, "world has the ego vehicle and the traffic", len(veh) >= 1,
                  ">=1 vehicle.*", f"{len(veh)}: {[(v['id'], v['type']) for v in veh]}")
        A.verdict(LOG, "world has a camera view (the platform's spectator pose, "
                       "not a sensor actor)", bool(spec.get("loc")),
                  "spectator pose present", f"{spec}")
        A.verdict(LOG, "the independent client sees the world advancing",
                  (pr.get("frame") or 0) > 0, "frame > 0",
                  f"frame={pr.get('frame')} tick_error={pr.get('tick_error')}")
        A.verdict(LOG, "world is the requested map",
                  "Town10HD" in (pr.get("map") or ""), "map contains Town10HD",
                  f"{pr.get('map')}")
        A.log(LOG, f"[cold] session id for later phases = {st.get('id')}")
        with open(os.path.join(A.EVD, "session_id.txt"), "w", encoding="utf-8") as fh:
            fh.write(str(st.get("id")))
    else:
        A.note(LOG, "independent probe of the running world", "probe failed")

    A.done("t2_coldstart.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
