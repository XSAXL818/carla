# Verification toolchain — running registry

One row per reusable checker. **Check a row exists before writing a new script.**

| checker | verifies | run | added | last-ok |
|---|---|---|---|---|
| `capture-window.ps1` | Real-window screenshot of a `-game` / editor **client area** via `PrintWindow(PW_CLIENTONLY=3)`. Prints `CAPTURE path=… size=WxH printwindow=… foreground=…`. `PW_RENDERFULLCONTENT(2)` returns a black client area on this D3D swapchain, so 3 is mandatory. The window is moved to 0,0 and raised first (a window on a negative-coordinate monitor captures black). | `pwsh -NoProfile -File tools/verify/capture-window.ps1 -TargetPid <pid> -Out <png>` | 2026-12-04 | 2026-12-05 |
| `ui-input.ps1` | Real mouse hover→press and keystrokes into a `-game` window. **Must be run with `powershell.exe` (Windows PowerShell 5.1), not `pwsh` 7** — under 7 the `Add-Type` P/Invoke silently no-ops (Docs/UE-PLAYBOOK.md, 2026-12-01). Slate needs `hover → dwell → press`, a bare click is swallowed. Coordinates are **screen** pixels; for a `PrintWindow(PW_CLIENTONLY)` capture add the client origin from `GetClientRect`/`ClientToScreen` (on this machine +8,+31), otherwise the click lands on a different control. | `powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/verify/ui-input.ps1 -TargetPid <pid> -Action click -X 715 -Y 178` | 2026-12-04 | 2026-12-05 |
| `measure-band-px.ps1` | Width of the drawn route band in a capture, as a vertical run of "blue exceeds red" pixels at given columns. Prints one line per (x, threshold) with the y span and px count, so a clipped reading and a feathered reading are both visible. | `pwsh -NoProfile -File tools/verify/measure-band-px.ps1 -Image <png> -X "820,860" -Y0 180 -Y1 260` | 2026-12-04 | 2026-12-05 |

## Notes / failures worth keeping

- `measure-band-px.ps1` originally declared `-X` as `[int[]]`; `Start-Process`-style argument
  passing turns `820,860` into one string and the binding silently produced `820` only, so the
  python side raised `IndexError: image index out of range` for every column. It now takes `-X`
  as a **string** and forwards it verbatim. A checker that fails must say why — the IndexError
  was the clue, not a silent FAIL.
- Nothing in this registry needs the editor to be in PIE; all three read the real client area or
  the real log.
