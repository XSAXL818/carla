"""Capture the route overlay for two presets on one already-loaded map.

Two constraints shape this script:

1. **B5** (Docs/BUGS-PENDING.md): a second `load_world` in one editor process
   can hang. So the session is created ONCE (the editor is already showing
   Town10HD, and `preview()` skips `load_world` when the world name already
   matches), and the second preset is reached by `POST /route {preset_id}` --
   the same call the panel's preset chips make. No second map load.

2. The overlay is drawn by the backend's tick loop, so the script waits on the
   backend's own `route.points` changing and on `route.draw_error` staying null,
   instead of sleeping a guessed interval.

Capture is `PrintWindow(hwnd, hdc, 3)` (PW_CLIENTONLY|PW_RENDERFULLCONTENT);
flag 2 alone returns an all-black client area for this engine's swapchain
(Docs/LOW-QUALITY-LAUNCH.md). `shot.py` from evidence-19 is reused.

Usage: python capture_presets.py <editor_pid> <outdir>
"""
from __future__ import annotations

import http.client
import json
import os
import sys
import time

sys.path.insert(0, os.path.join(
    r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance", "evidence-19"))
import shot  # noqa: E402

API_HOST, API_PORT = "127.0.0.1", 8765
MAP_ID = "Town10HD"
PRESETS = ["loop", "cross"]


def api(method, path, body=None, timeout=180.0):
    conn = http.client.HTTPConnection(API_HOST, API_PORT, timeout=timeout)
    try:
        payload = json.dumps(body).encode() if body is not None else None
        headers = {"Content-Type": "application/json"} if payload else {}
        conn.request(method, path, body=payload, headers=headers)
        resp = conn.getresponse()
        raw = resp.read().decode()
        if resp.status >= 400:
            raise RuntimeError(f"{method} {path} -> {resp.status}: {raw[:400]}")
        return json.loads(raw) if raw else {}
    finally:
        conn.close()


def current():
    return api("GET", "/sessions/current")


def wait_preview(timeout=600.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        st = current()
        if st.get("state") == "preview":
            return st
        if st.get("state") == "error":
            raise SystemExit(f"session error: {st.get('error')}")
        time.sleep(2.0)
    raise SystemExit(f"never reached preview (last {st.get('state')})")


def wait_drawn(points, timeout=90.0):
    """Wait until the overlay for `points` points is reported drawn."""
    t0 = time.time()
    route = {}
    while time.time() - t0 < timeout:
        route = current().get("route", {})
        if (route.get("visible") and route.get("points") == points
                and not route.get("draw_error")):
            time.sleep(3.5)  # one more refresh so it is definitely on screen
            return current()
        time.sleep(1.0)
    raise SystemExit(f"overlay never drew {points} points (last {route})")


def snap(pid, outdir, tag):
    path = os.path.join(outdir, f"{tag}.png")
    hwnd, _t = shot.find_window(pid, None)
    shot.capture(hwnd, path)
    return path


def main() -> int:
    pid = int(sys.argv[1])
    outdir = sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    summary = {}

    st = current()
    print(f"current session: id={st.get('id')} state={st.get('state')} "
          f"map={st.get('map')}", flush=True)
    if not st.get("id") or st.get("state") not in ("preview", "running"):
        raise SystemExit("expected an existing preview session; refusing to create "
                         "one and risk a second load_world (B5)")
    sid = st["id"]

    for preset in PRESETS:
        print(f"\n=== preset {preset} ===", flush=True)
        # Same call the panel's preset chip makes.
        api("POST", f"/sessions/{sid}/route", {"preset_id": preset}, timeout=180)
        st = wait_preview()
        route = st["route"]
        points = route["points"]
        plan = route["plan"]
        print(f"  plan: {plan['points']} pts / {plan['length_m']} m, "
              f"preset waypoints {plan['preset_waypoints']}, "
              f"unresolved {plan['unresolved_waypoints']}", flush=True)
        st = wait_drawn(points)
        path = snap(pid, outdir, f"route-{preset}")
        summary[preset] = {
            "session": sid,
            "points": points,
            "plan": plan,
            "visible": st["route"]["visible"],
            "draw_error": st["route"].get("draw_error"),
            "preview_camera": st.get("cameras", {}).get("preview"),
            "screenshot": path,
        }
        print(f"  captured {path}", flush=True)

    # Hide / show on the last preset: evidence the toggle still works.
    print("\n=== hide / show ===", flush=True)
    last = summary[PRESETS[-1]]["points"]
    api("POST", f"/sessions/{sid}/route", {"visible": False}, timeout=60)
    st = current()
    print(f"  after hide: visible={st['route']['visible']}", flush=True)
    time.sleep(6.0)  # outlive the 3 s line lifetime
    summary["hidden"] = {"visible": st["route"]["visible"],
                         "screenshot": snap(pid, outdir, "route-hidden")}
    api("POST", f"/sessions/{sid}/route", {"visible": True}, timeout=60)
    st = wait_drawn(last)
    summary["shown_again"] = {"visible": st["route"]["visible"],
                              "screenshot": snap(pid, outdir, "route-shown-again")}
    print(f"  after show: visible={st['route']['visible']}", flush=True)

    with open(os.path.join(outdir, "capture-summary.json"), "w", encoding="utf-8") as fh:
        json.dump(summary, fh, ensure_ascii=False, indent=1)
    print("\n" + json.dumps(summary, ensure_ascii=False, indent=1), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
