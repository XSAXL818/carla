# Route overlay evidence

Editor pid 29896, 1600x900 / ScreenPercentage 50, Town10HD, session
`20261129-041511-328d64`, panel hidden with `TestPlatform.Panel 0` so the map
is not covered by the config cards (with the panel up, the map is a ~150 px strip
and the `loop` ring falls behind the car-card panel -- first attempt, discarded).

Captures are `PrintWindow(hwnd, hdc, 3)` = PW_CLIENTONLY|PW_RENDERFULLCONTENT.

## What was asked vs. what was found

**Only one route was ever drawn.** `_route_points` is a single list rebuilt by
`_cache_route_points()` from the single `self._plan`, which is built from the
single selected preset (`_build_plan` <- `_resolve_route` <-
`config['route']['preset_id']`). The draw loop iterates
`zip(self._route_points, self._route_points[1:])` and nothing else, and no
other `debug.*` call exists anywhere in the backend. So "only the selected
route" was already structurally true; the defect was purely visibility.

The old parameters were: thickness `0.25`, colour `(255, 180, 84)` orange,
lifetime `5.0` s, redrawn every `2.0` s, drawn at road-surface z.

## Why 0.25 m was invisible

`FDebugShapeDrawer` -> `ULineBatchComponent::DrawLine` ->
`FBatchedElements::AddLine`: the non-zero-thickness branch builds a quad from
the line geometry and never sets `bScreenSpace`, so **thickness is a
world-space width**. Apparent width is therefore `f_px * T / d`, and it
collapses with distance:

| distance | 0.25 m (old) | 8.5 m constant | 8 px target |
|---|---|---|---|
| 21.6 m (chase) | 7.4 px | 252 px | 8.9 px |
| 676 m (overview) | **0.24 px** | 8.0 px | 8.0 px |

0.24 px is the whole story: drawn, and sampling between the pixels.

## Chosen parameters

| constant | value | why |
|---|---|---|
| `ROUTE_LINE_PIXELS` | 8.0 | constant apparent width; ~a lane marking on screen |
| thickness | per segment, `2*P*d/W` | recomputed from the segment's distance to the camera |
| clamps | 0.30 – 30.0 m | lower: a ribbon when on top of the line; upper: covers the 3x zoom-out (2131 m) where 8 px needs 26.6 m |
| `ROUTE_LIFT_M` | 1.5 | `SDPG_World`: clears the road mesh and the ego |
| `ROUTE_COLOR_RGB` | (255, 40, 210) | magenta: far from grey asphalt, white/yellow road paint, and the panel's teal (0.133, 0.827, 0.653) |
| `ROUTE_DRAW_LIFE_S` | 3.0 | survives two missed refreshes incl. the 0.5 Hz degraded preview |
| `ROUTE_DRAW_EVERY_S` | 1.0 | 1 s at 3 Hz preview; 2 s when degraded |
| camera pose | `preview_camera` / `follow_camera()` | **not** `get_spectator()`: measured, it returns Transform(0,0,0) while the real view is 676 m up |

## Measured

`count_overlay_pixels.py` counts magenta-family pixels (predicate verified
offline to catch the line down to 30 % alpha over asphalt, and to reject the old
orange):

| frame | magenta px | % of frame |
|---|---|---|
| `route-loop.png` | 6349 | 0.441 |
| `route-cross.png` | 9969 | 0.692 |
| `route-on.png` | 9944 | 0.691 |
| `route-off.png` | **0** | 0.000 |
| `route-on-again.png` | 10008 | 0.695 |

The two presets are genuinely different routes, not the same line relabelled:
plan 263 pts / 541.8 m (`loop`, 24 preset waypoints) vs 407 pts / 842.3 m
(`cross`, 48 preset waypoints); mask IoU 0.112, loop-only 4699 px,
cross-only 8319 px. Stroke width measured from horizontal runs: median 10-15 px.

**The hide/show toggle still works**: 9944 -> 0 -> 10008 px.

## Caveat on "obvious"

The counts above are from the overview camera with the panel hidden. That is the
view where the old line was invisible, so it is the right view to prove the fix.
Whether 8 px reads as "obvious enough" to the user is a judgement this evidence
does not make -- it shows a thick, continuous, high-contrast line where there was
a sub-pixel one.
