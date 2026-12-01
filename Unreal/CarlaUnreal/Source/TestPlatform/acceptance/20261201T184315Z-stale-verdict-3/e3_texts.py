"""E3: the three degrade outcomes must be worded differently.

Runs the production `_degrade_rate` (session_runner.Session) on the same bare
session the unit tests use, and prints the event detail it produces in each of
the three cases: a run that is cut down to the fallback rate, a run already at
or below it (min() kept it), and a run whose world settings could not be
re-applied.
"""
import json
import sys

BACKEND = r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend"
sys.path.insert(0, BACKEND)
sys.path.insert(0, BACKEND + r"\tests")

from app import session_runner  # noqa: E402
from test_tick_rate_fallback import (  # noqa: E402
    DEGRADE_AFTER_OVERRUNS, RUN_FALLBACK_HZ, _bare_session)

out = {"run_fallback_hz": RUN_FALLBACK_HZ,
       "degrade_after_overruns": DEGRADE_AFTER_OVERRUNS,
       "cases": []}


def case(name, hz, hz_to_apply, kind="run_fallback", prefix="运行 tick 连续 6 次超出预算，",
         world=None):
    session = _bare_session("running", hz)
    if world is not None:
        session.world = world
    before = list(session.events)
    session._degrade_rate(kind, prefix, hz_to_apply, apply_world=True)
    new = session.events[len(before):]
    out["cases"].append({
        "name": name,
        "target_hz_before": hz,
        "applied_hz": hz_to_apply,
        "events": new,
        "target_hz_after": session._target_hz,
    })


class _BrokenWorld:
    settings = None
    debug = None

    def get_settings(self):
        raise RuntimeError("world settings refused (fake)")


case("faster run cut to the fallback rate", 30.0, min(30.0, RUN_FALLBACK_HZ))
case("slower run kept at its own rate", 10.0, min(10.0, RUN_FALLBACK_HZ))
case("re-apply failed", 50.0, min(50.0, RUN_FALLBACK_HZ), world=_BrokenWorld())

details = []
for c in out["cases"]:
    for e in c["events"]:
        details.append((c["name"], e["kind"], e["detail"]))
out["details"] = [{"case": n, "kind": k, "detail": d} for n, k, d in details]
out["distinct_details"] = len({d for _, _, d in details}) == len(details)

print(json.dumps(out, indent=2, ensure_ascii=False))
with open(sys.argv[1] if len(sys.argv) > 1 else "e3_texts.json", "w", encoding="utf-8") as fh:
    json.dump(out, fh, indent=2, ensure_ascii=False)

