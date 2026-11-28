"""Measure the drag direction by tracking the route line's centroid.

Why the route line and not image correlation: the map's building facades repeat
on a regular grid, so phase correlation on a map patch locks onto a wrong period
and reports physically impossible shifts (a 40 px drag came back as dx=+600). The
magenta overlay is a single, non-repeating feature: its centroid is a direct
readout of where the camera is looking, so tracking it is robust where generic
correlation is not.

The panel must stay visible, because the drag is handled by a widget inside it
(`SViewportCatcher`), so the overlay is only visible in the narrow map strip --
which is enough, since the centroid only has to move by a few pixels.

Expected magnitude: `AddUserPan` uses
    Scale = max(100, PreviewLocation.Z[cm]) * 0.0016 = 108 cm per screen px
at the 676 m overview, so a 60 px drag moves the camera ~65 m, i.e. ~77 px of
image shift at f = 800 px over a 676 m height.

Usage: python drag_centroid_test.py <editor_pid> <outdir>
"""
from __future__ import annotations

import ctypes
import os
import sys
import time

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(
    r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance", "evidence-19"))
import shot  # noqa: E402

user32 = ctypes.windll.user32
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004

CATCHER_X = 700
CATCHER_Y = 230
DRAG_PX = 60


def magenta_centroid(path):
    a = np.asarray(Image.open(path).convert("RGB")).astype(int)
    r, g, b = a[:, :, 0], a[:, :, 1], a[:, :, 2]
    m = (r > 70) & (b > 70) & ((r - g) > 40) & ((b - g) > 40)
    n = int(m.sum())
    if n == 0:
        return None, 0
    ys, xs = np.where(m)
    return (float(xs.mean()), float(ys.mean())), n


def client_origin(hwnd):
    class POINT(ctypes.Structure):
        _fields_ = [("x", ctypes.c_long), ("y", ctypes.c_long)]

    pt = POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    return pt.x, pt.y


def move(x, y):
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.02)


def double_click_reset(hwnd):
    ox, oy = client_origin(hwnd)
    move(ox + CATCHER_X, oy + CATCHER_Y)
    time.sleep(0.2)
    for _ in range(2):
        user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
        user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
        time.sleep(0.06)
    time.sleep(1.8)


def drag(hwnd, dx, dy, steps=24):
    ox, oy = client_origin(hwnd)
    x0, y0 = ox + CATCHER_X, oy + CATCHER_Y
    move(x0, y0)
    time.sleep(0.3)
    user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
    time.sleep(0.12)
    for i in range(1, steps + 1):
        move(x0 + dx * i / steps, y0 + dy * i / steps)
    time.sleep(0.2)
    user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
    time.sleep(1.8)


def grab(pid, path):
    hwnd, _t = shot.find_window(pid, None)
    shot.capture(hwnd, path)
    return hwnd


def main() -> int:
    pid = int(sys.argv[1])
    outdir = sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    cases = [
        ("down", 0, DRAG_PX, "dy", +1),
        ("up", 0, -DRAG_PX, "dy", -1),
        ("right", DRAG_PX, 0, "dx", +1),
        ("left", -DRAG_PX, 0, "dx", -1),
    ]
    rows = []
    for name, ddx, ddy, axis, sign in cases:
        hwnd, _ = shot.find_window(pid, None)
        double_click_reset(hwnd)
        before = os.path.join(outdir, f"cent-{name}-before.png")
        after = os.path.join(outdir, f"cent-{name}-after.png")
        grab(pid, before)
        hwnd, _ = shot.find_window(pid, None)
        drag(hwnd, ddx, ddy)
        grab(pid, after)
        cb, nb = magenta_centroid(before)
        ca, na = magenta_centroid(after)
        if cb is None or ca is None:
            print(f"{name:<6} overlay not visible in "
                  f"{'before' if cb is None else 'after'} (n={nb}/{na}) -- skip")
            rows.append((name, ddx, ddy, axis, sign, None, None, False))
            continue
        sx, sy = ca[0] - cb[0], ca[1] - cb[1]
        measured = sx if axis == "dx" else sy
        ok = (measured * sign) > 15
        rows.append((name, ddx, ddy, axis, sign, round(sx, 1), round(sy, 1), ok))
        print(f"{name:<6} drag {ddx:+4d},{ddy:+4d} -> centroid moved "
              f"dx={sx:+7.1f} dy={sy:+7.1f}  (px counts {nb}->{na})  "
              f"{'PASS' if ok else 'FAIL'}", flush=True)

    print()
    for axis in ("dy", "dx"):
        sel = [r for r in rows if r[3] == axis and r[5] is not None]
        if not sel:
            print(f"{axis}: no measurement")
            continue
        good = sum(1 for r in sel if r[7])
        print(f"{axis}: {good}/{len(sel)} correct")
    vert = [r for r in rows if r[3] == "dy" and r[5] is not None]
    vert_ok = bool(vert) and all(r[7] for r in vert)
    print(f"vertical axis (the fixed one): {'PASS' if vert_ok else 'FAIL'}")
    return 0 if vert_ok else 1


if __name__ == "__main__":
    sys.exit(main())
