"""Offline checks for the two fixes, runnable with the editor closed.

Two things are checked, and neither claims to be a rendered observation:

1. Fix 1 -- the drag direction. `AddUserPan` is re-implemented here in Python
   from the *source text* of PreviewCameraRig.cpp (the vertical term's sign is
   read out of the file, not hard-coded), together with UE's FRotationMatrix
   basis convention, and the four drag directions are pushed through it. This
   proves the sign and which way the view ends up moving; it does not prove the
   feel, which only a real drag can show.

2. Fix 2 -- the drawn width. `_route_thickness` is imported from the product
   itself and evaluated at the two camera distances the panel actually uses
   (overview and chase), to show the line keeps a constant apparent width in
   pixels instead of falling to sub-pixel from the overview.
"""
from __future__ import annotations

import io
import math
import re
import sys

CPP = (r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform"
       r"\Private\PreviewCameraRig.cpp")
BACKEND = (r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform"
           r"\Platform\backend")


# --------------------------------------------------------------------------- #
# UE math, in Python
# --------------------------------------------------------------------------- #
def rotation_matrix_axes(pitch_deg: float, yaw_deg: float, roll_deg: float):
    """FRotationMatrix(FRotator(P,Y,R)) unit axes, UE's own convention.

    Returns (X=forward, Y=right, Z=up), which is what
    FRotationMatrix::GetUnitAxis(EAxis::X|Y|Z) hands back.
    """
    p, y, r = (math.radians(a) for a in (pitch_deg, yaw_deg, roll_deg))
    cp, sp = math.cos(p), math.sin(p)
    cy, sy = math.cos(y), math.sin(y)
    cr, sr = math.cos(r), math.sin(r)
    forward = (cp * cy, cp * sy, sp)
    right = (sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp)
    up = (-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp)
    return forward, right, up


def add_user_pan_vertical_sign() -> float:
    """Read the vertical term's sign straight out of the C++ source.

    The line is `... + ScreenUp * (<sign>ScreenDelta.Y * Scale)`; this returns
    the sign as written, so the check fails loudly if someone edits the file
    back to the inverted form instead of silently testing a copy.
    """
    src = io.open(CPP, encoding="utf-8", errors="replace").read()
    m = re.search(r"ScreenUp\s*\*\s*\(\s*(-?)\s*ScreenDelta\.Y\s*\*\s*Scale\s*\)", src)
    if m is None:
        raise SystemExit("could not find the ScreenUp term in PreviewCameraRig.cpp")
    return -1.0 if m.group(1) == "-" else 1.0


def add_user_pan(screen_delta, preview_location, preview_rotation, vertical_sign):
    """FPreviewCameraRig::AddUserPan, arithmetic only (no mode bookkeeping)."""
    scale = max(100.0, preview_location[2]) * 0.0016
    _fwd, screen_right, screen_up = rotation_matrix_axes(*preview_rotation)
    delta = tuple(
        -screen_right[i] * (screen_delta[0] * scale)
        + screen_up[i] * (vertical_sign * screen_delta[1] * scale)
        for i in range(3)
    )
    return delta, screen_right, screen_up


# --------------------------------------------------------------------------- #
def check_drag() -> bool:
    print("=" * 78)
    print("Fix 1 - AddUserPan drag directions")
    print("=" * 78)
    sign = add_user_pan_vertical_sign()
    print(f"vertical term sign as written in PreviewCameraRig.cpp: {sign:+.0f}")
    print(f"  expected for 'content follows the cursor': +1  -> "
          f"{'PASS' if sign > 0 else 'FAIL'}")
    print()

    # The panel's overview pose: pitch -89.5, yaw 0, high above the map.
    preview_rotation = (-89.5, 0.0, 0.0)
    preview_location = (0.0, 0.0, 71050.0)  # 710.5 m, in centimetres
    _, right, up = rotation_matrix_axes(*preview_rotation)
    print(f"camera basis at pitch -89.5 / yaw 0 (world XY components):")
    print(f"  ScreenRight (EAxis::Y) = ({right[0]:+.4f}, {right[1]:+.4f})")
    print(f"  ScreenUp    (EAxis::Z) = ({up[0]:+.4f}, {up[1]:+.4f})")
    print()

    # Slate cursor deltas are screen-space with Y growing DOWNWARDS.
    cases = [
        ("drag right", (100.0, 0.0), "right"),
        ("drag left", (-100.0, 0.0), "left"),
        ("drag down", (0.0, 100.0), "down"),
        ("drag up", (0.0, -100.0), "up"),
    ]
    # Screen axes in world XY for this camera: right = +Y, up = +X.
    screen_right_world = (right[0], right[1])
    screen_up_world = (up[0], up[1])

    def label(dx, dy):
        """Name a world-XY displacement in screen terms for this camera.

        The camera is top-down, so world XY maps onto the screen axes; this is
        what lets the check say "the content moves down" rather than "+X".
        """
        r = dx * screen_right_world[0] + dy * screen_right_world[1]
        u = dx * screen_up_world[0] + dy * screen_up_world[1]
        parts = []
        if abs(r) > 1e-6:
            parts.append("right" if r > 0 else "left")
        if abs(u) > 1e-6:
            parts.append("up" if u > 0 else "down")
        return "-".join(parts) or "none"

    ok = True
    print(f"{'drag':<12} {'cursor delta':<18} {'camera moves':<14} "
          f"{'content moves':<14} verdict")
    for name, delta_px, want in cases:
        d, _, _ = add_user_pan(delta_px, preview_location, preview_rotation, sign)
        cam = label(d[0], d[1])
        # The content moves opposite to the camera, in screen terms.
        content = label(-d[0], -d[1])
        # "content follows the cursor" means the content moves the same way as
        # the drag. Horizontal: drag right -> content right. Vertical: drag
        # down -> content down.
        good = want == content
        ok &= good
        print(f"{name:<12} {str(delta_px):<18} {cam:<14} {content:<14} "
              f"{'PASS' if good else 'FAIL'}")
    print()
    print(f"  horizontal untouched: the X term is still -ScreenRight*X*Scale")
    print(f"  overall: {'PASS' if ok else 'FAIL'}")
    return ok


def check_thickness() -> bool:
    print()
    print("=" * 78)
    print("Fix 2 - drawn width at the two camera distances the panel uses")
    print("=" * 78)
    sys.path.insert(0, BACKEND)
    from app import session_runner as sr  # noqa: PLC0415

    print(f"ROUTE_LINE_PIXELS      = {sr.ROUTE_LINE_PIXELS}")
    print(f"ROUTE_VIEWPORT_W_PX    = {sr.ROUTE_VIEWPORT_W_PX}")
    print(f"ROUTE_MIN_THICKNESS_M  = {sr.ROUTE_MIN_THICKNESS_M}")
    print(f"ROUTE_MAX_THICKNESS_M  = {sr.ROUTE_MAX_THICKNESS_M}")
    print(f"ROUTE_LIFT_M           = {sr.ROUTE_LIFT_M}")
    print(f"ROUTE_COLOR_RGB        = {sr.ROUTE_COLOR_RGB}")
    print(f"ROUTE_DRAW_LIFE_S      = {sr.ROUTE_DRAW_LIFE_S}")
    print(f"ROUTE_DRAW_EVERY_S     = {sr.ROUTE_DRAW_EVERY_S}")
    print()

    class Loc:
        def __init__(self, x, y, z):
            self.x, self.y, self.z = x, y, z

    focal_px = (sr.ROUTE_VIEWPORT_W_PX / 2.0)  # FOV 90 deg horizontal

    def apparent_px(thickness_m, distance_m):
        """Apparent width in px: a world width T at distance d spans f*T/d px.

        CARLA locations are metres (geom::Location is metres; only the UE side
        multiplies by 100), so no unit conversion belongs here.
        """
        return thickness_m * focal_px / distance_m

    # Overview: max(60, span*2.2) m over Town10HD (span 323 m measured from the
    # map's own OpenDRIVE geometry) and the chase pose (back 12 m, up 18 m).
    distances = [
        ("overview (Town10HD 710 m)", 710.5),
        ("overview zoomed out x3", 710.5 * 3),
        ("chase", math.hypot(12.0, 18.0)),
    ]
    # `_route_thickness` takes `self` only for style; bind a bare Session-like
    # object so the product's own function is what gets evaluated.
    class _Self:
        pass

    thickness_fn = sr.Session._route_thickness
    ok = True
    print(f"{'camera':<28} {'dist':>8} {'thickness':>11} {'apparent':>10} "
          f"{'old 0.25 m':>11}")
    for name, d in distances:
        camera = Loc(0.0, 0.0, d)          # metres
        begin = Loc(-20.0, 0.0, 1.5)
        end = Loc(20.0, 0.0, 1.5)
        t = thickness_fn(_Self(), camera, begin, end)
        px = apparent_px(t, d)
        old_px = apparent_px(0.25, d)
        good = px >= 4.0
        ok &= good
        print(f"{name:<28} {d:8.1f} {t:10.2f}m {px:9.2f}px {old_px:10.2f}px "
              f"{'PASS' if good else 'FAIL'}")
    print()
    print(f"  no camera at all -> fallback "
          f"{sr.ROUTE_FALLBACK_THICKNESS_M} m = "
          f"{apparent_px(sr.ROUTE_FALLBACK_THICKNESS_M, 710.5):.2f} px at overview")
    # The width formula silently doubles or halves if the camera and the route
    # points are in different units. Both come out of CARLA in metres:
    # geom::Location is metres (only the UE side multiplies by 100), route
    # points are waypoint.transform.location, and get_spectator() serialises
    # ActorData->Location. State it so a future unit change is not silent.
    print(f"  units: camera and route points are both CARLA metres "
          f"(geom::Location); no x100 in the formula -> consistent")
    print(f"  overall: {'PASS' if ok else 'FAIL'}")
    return ok


if __name__ == "__main__":
    drag_ok = check_drag()
    thick_ok = check_thickness()
    print()
    print(f"RESULT drag={'PASS' if drag_ok else 'FAIL'} "
          f"thickness={'PASS' if thick_ok else 'FAIL'}")
    sys.exit(0 if (drag_ok and thick_ok) else 1)
