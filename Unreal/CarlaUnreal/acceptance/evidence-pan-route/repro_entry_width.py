"""Offline reproduction of the "enter the world -> huge band, then thin" defect.

This is an OFFLINE reproduction, not a rendered observation.  It executes the
product's own code paths -- ``Session._route_camera_position``,
``Session._route_thickness``, ``Session.follow_camera`` and ``Session._ego_pose``
-- bound to a lightweight stand-in object, so the thickness numbers are the real
ones.  Two things are modelled instead of executed, both read from the code:

  * the panel camera transition: ``FPreviewCameraRig::EnterFollow(0.9f)`` eases
    from the overview pose to the chase pose over 900 ms with EaseInOutCubic
    (PreviewCameraRig.h documents the 0.9 s push);
  * the line lifetime: every ``world.debug.draw_line`` call uses
    ``ROUTE_DRAW_LIFE_S`` seconds, so lines drawn for the overview camera are
    still on screen after the camera has dropped into the chase pose.

The point of the reproduction is that the *drawn* thickness during the preview
phase (calibrated for 676 m) and the *actual* camera distance during the chase
phase (about 20 m) come from the real functions; only their timing overlap is
modelled.  Run with the editor closed:

    python repro_entry_width.py --flush none          # current (buggy) behaviour
    python repro_entry_width.py --flush mode-change    # behaviour after the fix

``--flush none`` models today's loop (old lines age out after 3 s).
``--flush mode-change`` models the fix: the loop flushes the old lines on the
tick the view strategy changes, so the two calibrations never coexist.
"""
from __future__ import annotations

import argparse
import math
import sys
import types

BACKEND = (r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform"
           r"\Platform\backend")
sys.path.insert(0, BACKEND)

import carla  # noqa: E402  (the client library imports without a server)
from app import session_runner as sr  # noqa: E402

FOCAL_PX = sr.ROUTE_VIEWPORT_W_PX / 2.0   # FOV 90 deg horizontal -> f = W/2
LIFE_S = sr.ROUTE_DRAW_LIFE_S
DRAW_EVERY_S = sr.ROUTE_DRAW_EVERY_S
EASE_S = 0.9                               # FPreviewCameraRig::EnterFollow(0.9f)
TICK_S = 1.0 / 20.0                        # fixed_delta_seconds default 0.05


# --------------------------------------------------------------------------- #
# stand-in object that carries only what the real methods touch
# --------------------------------------------------------------------------- #
class _FakeControl:
    throttle = brake = steer = 0.0
    hand_brake = False
    gear = 1


class _FakeEgo:
    def __init__(self, x, y, z, yaw):
        self._tf = carla.Transform(carla.Location(x=x, y=y, z=z),
                                   carla.Rotation(pitch=0.0, yaw=yaw, roll=0.0))

    def get_transform(self):
        return self._tf

    def get_velocity(self):
        return carla.Vector3D(0.0, 0.0, 0.0)

    def get_control(self):
        return _FakeControl()


class _S:
    pass


def make_session(state, preview_camera, ego_xyz=(0.0, 0.0, 0.3), yaw=0.0):
    s = _S()
    s.state = state
    s.preview_camera = preview_camera
    s.ego = None if ego_xyz is None else _FakeEgo(*ego_xyz, yaw=yaw)
    for name in ("_route_camera_position", "_route_thickness",
                 "_route_view_is_follow", "follow_camera", "_ego_pose"):
        setattr(s, name, types.MethodType(getattr(sr.Session, name), s))
    return s


def ease_in_out_cubic(a):
    a = min(1.0, max(0.0, a))
    return 4 * a * a * a if a < 0.5 else 1 - ((-2 * a + 2) ** 3) / 2


def loc(d):
    return carla.Location(x=d["x"] / 100.0, y=d["y"] / 100.0, z=d["z"] / 100.0)


def lerp_pose(a, b, t):
    return {k: a[k] + (b[k] - a[k]) * t for k in ("x", "y", "z", "pitch", "yaw")}


def dist(p, a, b):
    mx, my, mz = (a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2
    return math.sqrt((mx - p.x) ** 2 + (my - p.y) ** 2 + (mz - p.z) ** 2)


def apparent_px(thickness_m, d_m):
    return thickness_m * FOCAL_PX / d_m


# --------------------------------------------------------------------------- #
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--flush", choices=("none", "mode-change"), default="none")
    ap.add_argument("--behind", action="store_true",
                    help="also probe route points behind the ego (mid-run)")
    args = ap.parse_args()

    # Measured Town10HD overview from the pan-route evidence: the camera sits
    # max(60, span*2.2) = 676 m up, pitch -89.5 deg.  The x/y do not matter for
    # a distance calculation; keep the ego under it for a clean number.
    preview = {"x": 0.0, "y": 0.0, "z": 676_00.0, "pitch": -89.5, "yaw": 0.0, "roll": 0.0}

    # Route: a straight lane along +x at road z (0), lifted by ROUTE_LIFT_M for
    # drawing.  The ego starts at plan[0] (x=0) when entering.
    def route_seg(s):
        z = 0.0 + sr.ROUTE_LIFT_M
        return carla.Location(x=s - 1.0, y=0.0, z=z), carla.Location(x=s + 1.0, y=0.0, z=z)

    probes = [0.0, 6.0, 12.0, 24.0, 48.0, 96.0, 150.0, 300.0]
    if args.behind:
        probes = [-24.0, -12.0] + probes

    ego_xyz = (0.0, 0.0, 0.0)
    s_preview = make_session("preview", preview, ego_xyz=ego_xyz)
    s_running = make_session("running", preview, ego_xyz=ego_xyz)

    cam_preview = s_preview._route_camera_position()
    cam_follow = s_running._route_camera_position()
    follow_dict = s_running.follow_camera()

    print("=" * 100)
    print(f"OFFLINE REPRODUCTION   flush={args.flush}   behind={args.behind}")
    print("=" * 100)
    print(f"ROUTE_LINE_PIXELS={sr.ROUTE_LINE_PIXELS}  "
          f"ROUTE_FOLLOW_WIDTH_M={getattr(sr, 'ROUTE_FOLLOW_WIDTH_M', '<n/a>')}  "
          f"MAX_LINE_PX={getattr(sr, 'ROUTE_MAX_LINE_PIXELS', '<n/a>')}  "
          f"LIFE_S={LIFE_S}  DRAW_EVERY_S={DRAW_EVERY_S}")
    print(f"EASE_S={EASE_S} (FPreviewCameraRig::EnterFollow)  FOCAL_PX={FOCAL_PX:.0f}")
    print(f"preview_camera (m)  = ({cam_preview.x:.1f}, {cam_preview.y:.1f}, {cam_preview.z:.1f})")
    print(f"follow_camera  (m)  = ({cam_follow.x:.1f}, {cam_follow.y:.1f}, {cam_follow.z:.1f})")
    print(f"follow_camera is None? {cam_follow is None}   "
          f"ego available? {s_running.ego is not None}")
    d_ego = math.hypot(12.0, 18.0)
    print(f"chase distance to ego = sqrt(12^2+18^2) = {d_ego:.3f} m")
    print()

    # The thickness the backend assigns in each phase, for a segment at the ego.
    a, b = route_seg(0.0)
    t_prev = s_preview._route_thickness(cam_preview, a, b)
    t_foll = s_running._route_thickness(cam_follow, a, b)
    # The fallback the report suspected (ego not ready).  Real code path:
    t_prev_none = s_preview._route_thickness(None, a, b)
    t_foll_none = s_running._route_thickness(None, a, b)
    print("thickness actually drawn, per phase (segment at the ego):")
    print(f"  preview (camera at {cam_preview.z:.0f} m): {t_prev:.3f} m   "
          f"fallback if camera None: {t_prev_none:.3f} m")
    print(f"  running (camera at {d_ego:.1f} m):  {t_foll:.3f} m   "
          f"fallback if camera None: {t_foll_none:.3f} m")
    print()

    # ---- timeline -----------------------------------------------------------
    # t < 0: preview.  t = 0: state flips to running and the panel starts the
    # 0.9 s ease from the overview to the chase pose.  Draws happen every
    # DRAW_EVERY_S with the phase's own thickness; each lives LIFE_S seconds.
    # With --flush mode-change the first tick after t=0 flushes every old line.
    def actual_camera(t):
        if t < 0:
            return cam_preview
        alpha = ease_in_out_cubic(t / EASE_S)
        p = lerp_pose(preview, follow_dict, alpha)
        return loc(p)

    draw_times = [-2.0, -1.0, 0.0, 1.0, 2.0, 3.0, 4.0]
    alive = []  # list of (drawn_at, phase, thickness, probe_s)
    for dt in draw_times:
        phase = "preview" if dt < 0 else "running"
        sess = s_preview if phase == "preview" else s_running
        cam_at_draw = cam_preview if phase == "preview" else cam_follow
        for s in probes:
            a, b = route_seg(s)
            th = sess._route_thickness(cam_at_draw, a, b)
            alive.append((dt, phase, th, s))

    def lines_still_alive(t):
        out = []
        for (dt, phase, th, s) in alive:
            if dt <= t + 1e-9 and t < dt + LIFE_S:
                # flush on mode change: the tick after t=0 wipes everything that
                # was drawn while the view strategy was still "preview"
                if args.flush == "mode-change" and dt < 0 and t >= TICK_S:
                    continue
                out.append((dt, phase, th, s))
        return out

    print("=" * 100)
    print("WHAT IS ON SCREEN OVER TIME  (max apparent width over all alive lines)")
    print("=" * 100)
    hdr = (f"{'t(s)':>5} {'state':>8} {'backend cam':>11} {'follow None':>11} "
           f"{'this-draw thick':>15} {'this-draw px':>12} {'alive max px':>12} "
           f"{'alive max src':>22}")
    print(hdr)
    times = [-0.5, 0.0, 0.05, 0.2, 0.45, 0.9, 1.0, 1.5, 2.0, 2.95, 3.05, 3.5, 4.0]
    rows = []
    for t in times:
        state = "preview" if t < 0 else "running"
        sess = s_preview if t < 0 else s_running
        cam_backend = sess._route_camera_position()
        foll_none = sess.follow_camera() is None
        # the line the loop draws at/just before this instant, nearest probe
        this_th = sess._route_thickness(cam_backend, *route_seg(0.0))
        this_px = apparent_px(this_th, dist(cam_backend, *route_seg(0.0)))
        # what is actually visible: all alive lines at the real camera pose
        cam_now = actual_camera(t)
        best_px, best_src = 0.0, "-"
        for (dt, phase, th, s) in lines_still_alive(t):
            d = dist(cam_now, *route_seg(s))
            px = apparent_px(th, d)
            if px > best_px:
                best_px = px
                best_src = f"{phase}@{dt:+.0f}s s={s:+.0f}"
        rows.append((t, state, cam_backend, foll_none, this_th, this_px, best_px, best_src))
        print(f"{t:5.2f} {state:>8} {'overview' if t < 0 else 'follow':>11} "
              f"{str(foll_none):>11} {this_th:13.3f} m {this_px:10.1f}px "
              f"{best_px:10.1f}px {best_src:>22}")
    print()

    worst = max(rows, key=lambda r: r[6])
    print(f"WORST apparent width on screen: {worst[6]:.1f} px at t={worst[0]:.2f}s "
          f"({worst[7]})")
    limit = 12.0
    print(f"hard limit: {limit:.0f} px   ->   "
          f"{'PASS' if worst[6] <= limit else 'FAIL'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
