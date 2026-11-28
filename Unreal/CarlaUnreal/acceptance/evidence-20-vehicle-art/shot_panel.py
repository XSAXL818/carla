"""Capture the panel window with PrintWindow(hwnd, hdc, 3).

PW_CLIENTONLY (flag 3) is what works on UE's D3D swapchain; flag 2 returns a
black client area (see Docs/LOW-QUALITY-LAUNCH.md).

    python shot_panel.py --out shot.png [--pid 29896]
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import time

from PIL import Image

PW_CLIENTONLY = 0x3
user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32

WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)


def windows_for_pid(pid: int):
    found = []

    def cb(hwnd, _lparam):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            length = user32.GetWindowTextLengthW(hwnd)
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hwnd, buf, length + 1)
            found.append((hwnd, buf.value))
        return True

    user32.EnumWindows(WNDENUMPROC(cb), 0)
    return found


def client_rect(hwnd):
    rect = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    return rect.right - rect.left, rect.bottom - rect.top


def capture(hwnd, width, height):
    hdc_window = user32.GetDC(hwnd)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_window)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_window, width, height)
    gdi32.SelectObject(hdc_mem, hbmp)
    ok = user32.PrintWindow(hwnd, hdc_mem, PW_CLIENTONLY)

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD),
                    ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG),
                    ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]

    bi = BITMAPINFOHEADER()
    bi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bi.biWidth = width
    bi.biHeight = -height      # top-down
    bi.biPlanes = 1
    bi.biBitCount = 32
    bi.biCompression = 0

    buf = ctypes.create_string_buffer(width * height * 4)
    gdi32.GetDIBits(hdc_mem, hbmp, 0, height, buf, ctypes.byref(bi), 0)
    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(hwnd, hdc_window)

    image = Image.frombuffer("RGBA", (width, height), buf, "raw", "BGRA", 0, 1)
    return ok, image.convert("RGB")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, default=None)
    ap.add_argument("--out", default="panel.png")
    args = ap.parse_args(argv)

    pids = [args.pid] if args.pid else []
    if not pids:
        import subprocess
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq UnrealEditor.exe", "/FO", "CSV"],
                             capture_output=True, text=True).stdout
        for line in out.splitlines()[1:]:
            parts = [p.strip('"') for p in line.split('","')]
            if len(parts) > 1 and parts[1].isdigit():
                pids.append(int(parts[1]))
    print("candidate pids:", pids)

    for pid in pids:
        for hwnd, title in windows_for_pid(pid):
            w, h = client_rect(hwnd)
            if w < 400 or h < 300:
                continue
            ok, image = capture(hwnd, w, h)
            print(f"pid {pid} hwnd {hwnd} '{title}' {w}x{h} PrintWindow={ok}")
            image.save(args.out)
            print("saved", args.out)
            return 0
    print("no suitable window")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
