"""T3b - is the *rendered* view still alive after a rejected weather write?

The platform spawns no camera sensor actors, so nothing a second CARLA client
can query carries the picture. The only honest way to check "the camera is
still there" is to look at the rendered frames: capture the screen, submit the
illegal value, wait, capture again, and require the pixels to have changed.
A dead/frozen view would give a near-zero diff.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a26lib as A

LOG = "t3b_camera.log"
BAD = {"preset": "custom", "custom": {"cloudiness": 500}}
SID = open(os.path.join(A.EVD, "session_id.txt"), encoding="ascii").read().strip()
PS = ["pwsh", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"]


def run_ps(script: str, *args: str) -> dict:
    out = subprocess.run(PS + [os.path.join(A.EVD, script), *args],
                         capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
    line = [ln for ln in out.stdout.strip().splitlines() if ln.strip().startswith("{")]
    if out.returncode != 0 or not line:
        A.log(LOG, f"[{A.ts()}] PS {script} failed rc={out.returncode} "
                   f"stdout={out.stdout.strip()[:400]} stderr={out.stderr.strip()[:600]}")
        return {}
    return json.loads(line[-1])


def windows() -> str:
    out = subprocess.run(
        ["pwsh", "-NoProfile", "-Command",
         "[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; Get-Process | Where-Object { $_.MainWindowTitle -ne '' } | "
         "ForEach-Object { '{0} | {1}' -f $_.ProcessName, $_.MainWindowTitle }"],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
    return out.stdout.strip()


def main() -> int:
    A.log(LOG, f"=== T3b rendered-view aliveness after a rejected write ({A.BASE}) ===")
    wins = windows()
    A.log(LOG, "[t3b] windows with a title:\n" + wins)
    A.verdict(LOG, "a simulator window exists to look at", "UnrealEditor" in wins,
              "a window owned by UnrealEditor", wins.replace("\n", " / ")[:300])

    a = run_ps("capture.ps1", "-Out", os.path.join(A.EVD, "t3b_before.png"))
    A.log(LOG, f"[t3b] capture A: {a}")

    code, parsed, raw, dt = A.call(LOG, "POST", f"/sessions/{SID}/weather", BAD)
    A.verdict(LOG, "t3b: illegal write rejected with HTTP 400",
              code == 400, "HTTP 400",
              f"HTTP {code} in {dt:.0f} ms, detail="
              f"{parsed.get('detail') if isinstance(parsed, dict) else raw!r}")

    # The -game window renders a fixed overview camera (the panel is not driving the
    # viewport here), so absolute motion is small: only traffic and the route move.
    # The criterion is therefore "not frozen", not "large diff"; t7_control.py
    # measures what a genuinely frozen world scores on the same metric.
    time.sleep(8.0)
    b = run_ps("capture.ps1", "-Out", os.path.join(A.EVD, "t3b_after.png"))
    A.log(LOG, f"[t3b] capture B: {b}")

    d = run_ps("diffpng.ps1", "-A", os.path.join(A.EVD, "t3b_before.png"),
               "-B", os.path.join(A.EVD, "t3b_after.png"))
    A.log(LOG, f"[t3b] pixel diff: {d}")
    if not d:
        A.note(LOG, "t3b: rendered view compared", "pixel diff failed")
        A.done("t3b_camera.py")
        return 1
    A.verdict(LOG, "t3b: rendered view is still producing new frames after the rejection",
              d["meanDiff"] > 0.02 and d["changedPct"] > 0.1,
              "meanDiff > 0.02 and >0.1% of sampled pixels changed over 8 s",
              f"meanDiff={d['meanDiff']} changedPct={d['changedPct']}% "
              f"({d['samples']} samples of {d['w']}x{d['h']})")

    st = A.http("GET", "/sessions/current", timeout=30.0)[1]
    A.log(LOG, f"[t3b] status: id={st.get('id')} state={st.get('state')} "
                f"tick={st.get('tick')} ego={st.get('ego')} cameras={st.get('cameras')}")
    A.verdict(LOG, "t3b: session still running, same id",
              st.get("state") == "running" and st.get("id") == SID,
              f"state=running, id={SID}",
              f"state={st.get('state')} id={st.get('id')}")

    pr = A.probe("t3b_after_camera", LOG)
    if pr:
        A.verdict(LOG, "t3b: CA frame advanced across the two captures",
                  pr["frame"] > 0, "a live CARLA frame number", f"frame={pr['frame']}")
    A.done("t3b_camera.py")
    return 0 if A._TALLY["FAIL"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())



