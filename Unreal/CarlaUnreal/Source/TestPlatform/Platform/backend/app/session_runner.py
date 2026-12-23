"""Session runtime: preview state, run loop, metrics, recorder, export.

Ownership rules (docs/architecture.md §1):
  * the backend is the only ``carla.Client`` that ticks the world;
  * preview keeps the world alive at a low tick rate with traffic parked, so
    selecting a map feels immediate and "entering" the world loads nothing;
  * if the machine cannot keep up with the preview tick, the runner falls back
    to a static world instead of stalling the editor.

Everything CARLA touching is imported lazily so this module loads with the
simulator closed and the API stays usable.
"""
from __future__ import annotations

import csv
import json
import math
import os
import random
import socket
import struct
import threading
import time
import traceback
import uuid
from collections import deque
from pathlib import Path
from typing import Any

from . import carla_bridge, catalog, paths

PREVIEW_HZ = 30.0         # preview tick while configuring (was 3 Hz: visibly choppy;
                          # the shipping build sustains 64 Hz, and the overrun watchdog
                          # below reports a host that cannot keep up, so a high
                          # default cannot wedge the editor)
# The preview used to fall back to a 0.5 Hz floor when its ticks could not keep
# the budget. That floor is gone, and the reason is the point of the change: in
# synchronous mode the client's tick rate IS the editor's frame rate -- the
# simulator parks its game thread between client ticks -- so every second the
# backend spends asleep is a second the editor does not draw. Pacing the
# preview down did not protect the editor, it froze it. See
# _report_preview_shortfall.
RUN_FALLBACK_HZ = 20.0    # used when a *running* tick cannot keep its budget.
                          # A run also re-applies world settings at this rate, so
                          # `fixed_delta` -- and everything that prints it -- says
                          # 20 Hz instead of the 30 Hz it was posted with.
# How many consecutive overrun ticks (each slower than OVERRUN_BUDGET_FACTOR
# times its budget) a phase must show before it is slowed down. Preview and a
# run are counted separately: they run at different rates, and one being slow is
# no evidence about the other (see _note_tick_overrun).
DEGRADE_AFTER_OVERRUNS = 5
OVERRUN_BUDGET_FACTOR = 2.5
# ---- measured tick throughput (not the pacing target) ----------------------
# `tick_hz` used to be `round(self._target_hz, 3)` -- the rate the loop *aims*
# at. On a host that could not keep up, the panel therefore announced
# "同步模式 · 20 Hz" while an independent carla client saw 5.4 Hz on the same
# session whose health chip honestly said "5.4 fps". The status now also reports
# what really happened: the timestamps of the last MEASURE_TICK_HZ_WINDOW_S
# seconds of ticks, so a frequency can be counted instead of assumed.
MEASURE_TICK_HZ_WINDOW_S = 2.0
# Below this many stamps there is nothing to divide by yet.
MEASURE_TICK_HZ_MIN_SAMPLES = 3
# A span shorter than this is jitter, not a rate (3 stamps 5 ms apart would
# otherwise read as 400 Hz).
MEASURE_TICK_HZ_MIN_SPAN_S = 0.2
# Steps the clock with this delta when the simulator will not say what the tick
# advanced (its fixed delta is gone: synchronous mode was lost). The loop keeps
# running and the loss is recorded in the session status and events; it is not a
# reason to end the session.
DEFAULT_FIXED_DELTA = 1.0 / 20.0
_STOPPED = {"stopped", "finished", "error", "created"}

# Route overlay: drawn as one line per segment (this CARLA build's DebugHelper
# has no draw_polyline), refreshed long before its lifetime runs out.
#
# The apparent width is pinned to a constant number of *screen* pixels, not a
# world-space width. FDebugShapeDrawer -> ULineBatchComponent::DrawLine builds
# the quad from the line's own geometry, so a fixed world width shrinks on
# screen as the camera pulls away: 0.35 m at the 676 m overview was sub-pixel
# (2 px, mostly anti-aliasing), while a width thick enough to see there was a
# slab in the chase view. Instead every segment is sized from its distance to
# the camera:
#
#     thickness_m = P * distance_m / ROUTE_FOCAL_PX
#
# where P is the per-view screen target, so the projected width stays constant
# no matter how high or how far the camera sits -- pulling back does not thin
# the line and pushing in does not fatten it. That is the behaviour the operator
# asked for ("屏幕上永远一样粗").
#
# ROUTE_FOCAL_PX is *measured*, not derived from the nominal FOV. On a
# 1280x720 capture at the panel's 90 deg FOV, a 0.35 m line ~21.6 m from the
# chase camera renders as 26 cyan pixels per scanline (the loop shows as two
# ~13 px ribbons on that row); that is 26 * 21.6 / 0.35 = 1604 px. The nominal
# 90 deg FOV would claim 640 px, which under-sizes every distant segment by
# ~2.5x and is exactly why the 676 m overview came out sub-pixel before. The
# measured value is what makes the overview land on the same 26 px; the
# calibration and the three-height screenshots are in C:\Temp\route-width-px.
#
# Why two targets. The width an operator measures as "cyan pixels per scanline"
# is the per-strand width times the number of route strands that scanline
# crosses. The chase view sees the loop as two strands (~2/row); the top-down
# overview crosses both sides of the loop plus its return, ~3.3 strands/row.
# One per-strand target therefore cannot read 26 px on that metric in both
# views: 13 px/strand is 26/row in chase but ~57/row in overview, and 8 px/strand
# would be 26/row in overview but only 16/row in chase. Both targets below yield
# ~26 cyan px per scanline in their own view (measured at 676/300/100 m and in
# the chase view), and each keeps the per-strand width constant as the camera
# zooms -- which is the operator's actual test ("拉远线不变细、拉近线不变粗").
ROUTE_LINE_PIXELS = 26.0            # chase/follow target (0.35 m at 21.6 m)
# The map overview keeps the same calibration, not the same pixel target: at
# 676 m a lane is ~4 px wide, so a 12 px target drew a 5 m ribbon that measured
# 144 % of a lane and read as a solid band. 4.0 px is ~1.7 m of world width,
# which lands at ~2 px on screen -- about half a lane, i.e. unmistakably a
# centre line, and still continuous at this zoom.
ROUTE_OVERVIEW_LINE_PIXELS = 4.0    # map overview target (~1/2 lane at 676 m)
ROUTE_FOCAL_PX = 1604.6
# Clamps: a segment a couple of metres from the chase camera would otherwise ask
# for a sub-centimetre width and vanish, and a camera past the max user zoom
# would ask for an absurd world width. At UserZoom's 3x ceiling over Town10HD
# (~2028 m) the formula asks for ~33 m, so 60 m is finite headroom that still
# covers a larger map; 0.05 m only binds within ~3 m of the camera, where the
# line is below the frame anyway.
ROUTE_MIN_THICKNESS_M = 0.05
ROUTE_MAX_THICKNESS_M = 60.0
# View height assumed only when the computed pose cannot be read at all, so a
# width is always computable and never falls back to a metre-scale constant.
# 676 m is Town10HD's measured overview height (the default preview span); 20 m
# is the chase rig's offset sqrt(12^2 + 18^2) = 21.6 m, rounded.
ROUTE_DEFAULT_OVERVIEW_HEIGHT_M = 676.0
ROUTE_DEFAULT_FOLLOW_HEIGHT_M = 20.0
# States in which the panel renders the chase/follow camera. Mirrors
# TestPlatformModule::HandleSessionState, which treats `stopping` as still in a
# run and keeps the camera on the ego. Used to pick the camera pose above and to
# flush the previous view's lines when the view switches (their world width was
# calibrated for a camera two orders of magnitude away).
_FOLLOW_STATES = ("running", "stopping")
# States in which the tick loop is running, so it -- not an HTTP thread -- is the
# one that must recompute the overview pose when the panel reports a new free
# rectangle. Preview runs asynchronously without a tick loop so UE renders at
# native frame rate while configuring; only `running` owns a tick loop.
_LIVE_STATES_WITH_TICK = ("running",)
# FDebugShapeDrawer draws with SDPG_World, so a line laid on the road surface is
# depth-tested away by the road mesh and by the ego. Lifting it clears both.
ROUTE_LIFT_M = 0.10
# Cyan, picked against the scene rather than for taste: the asphalt is grey, the
# road paint is white and yellow (which the old orange (255, 180, 84) sat right
# next to), and the panel's accent is teal (0.133, 0.827, 0.651). Cyan keeps the
# blue/green channels (this build's debug-line path draws on those) clearly above
# red, so it stays distinct from grey, white paint and the teal accent, and it
# reads as a deliberate overlay rather than road paint.
ROUTE_COLOR_RGB = (0, 235, 255)
# The refresh is what keeps the line on screen; the lifetime only has to outlast
# a stalled tick. It is kept to a few times the refresh interval on purpose:
# every refresh adds a fresh copy of all ~260 segments to the world's line
# batcher and they only leave it when they expire, so a long lifetime would keep
# ~10 overlapping copies alive for no visual gain. 3 s survives two missed
# refreshes, including a preview whose host is slower than the requested rate
# (the refresh interval is counted in ticks, so a slow host refreshes slower
# too, but never in fewer ticks than the lifetime).
ROUTE_DRAW_LIFE_S = 3.0
ROUTE_DRAW_EVERY_S = 1.0

# ---- runtime-tunable route width -------------------------------------------
# The three constants above stay the *defaults* and the calibration of record;
# an operator can override the width while the simulator is running (the panel
# tool `tools/route_width_tuner.py` and GET/POST /route/width). The override
# lives in one process-wide dict, never in the constants: the tests pin
# ROUTE_LINE_PIXELS == 26.0 / ROUTE_OVERVIEW_LINE_PIXELS == 4.0 /
# ROUTE_FOCAL_PX == 1604.6, and a resolved width must not be baked into them.
#
# mode "pixels"     -- the calibrated behaviour: thickness = px * distance /
#                      ROUTE_FOCAL_PX, i.e. a constant *screen* width in each
#                      view (see the comment block above).
# mode "lane_ratio" -- thickness = lane_width * lane_ratio, independent of the
#                      camera distance: a fraction of the driving lane, so the
#                      line keeps the same physical width wherever it is viewed
#                      from (the opposite trade-off, for comparing against lane
#                      markings rather than against pixels).
_ROUTE_WIDTH = {
    # Default is lane_ratio: the same physical width in both views. The pixel
    # modes were the calibration aid, and they cannot satisfy "overview and chase
    # look the same" -- 4 px at 676 m is 4.2 m of road, 26 px at 18 m is 0.88 m,
    # so no pixel pair gives one ground width. 0.43 * 3.5 m = 1.5 m, which is
    # what both views now use.
    "mode": "lane_ratio",
    "follow_px": 26.0,
    "overview_px": 4.0,
    "lane_ratio": 0.28,        # only used when mode == "lane_ratio"
    # World width of the *racing line* renderer, in metres. It is a separate
    # field on purpose: the fields above describe the hint band's on-screen
    # width (a pixel target, or a fraction of the lane), while a racing line is
    # a physical band painted on the road, so it is specified in metres and
    # rendered at that width wherever the camera is.
    "racing_width_m": 3.5,
    # What decides the racing line's width. This is a field of its own, not the
    # shared `mode` above, and the default is the world size:
    #
    #  * "racing_width" -- the band's width is `racing_width_m` metres, full stop.
    #    This is the product rule: the user asked for a 3.5 m line, so the number
    #    they set is the number on the ground, whatever the lane width is.
    #  * "lane_ratio"   -- ratio * lane width, the same formula as the hint band.
    #    Only when an operator asks for it explicitly; a lane-relative band is a
    #    different product decision, not the default.
    #
    # Before this field existed the racing renderer read the shared `mode`, whose
    # default is lane_ratio -- so `racing_width_m` was inert at the shipped
    # default and the line was 0.98 m instead of 3.5 m.
    "racing_width_mode": "racing_width",
    # Screen-space floor for the racing band in the map overview, in pixels
    # ([0, 40]). The config screen looks at the route from 676 m, where a 3.5 m
    # band is ~5 px wide and the material's feathered edges leave a ~2 px bright
    # core: "no route on the map". The module lifts the band to at least this
    # many pixels whenever the camera is more than 150 m from the road, and
    # leaves the band at exactly racing_width_m in the chase view. 0 disables the
    # floor everywhere. Round 12 shipped 6, which measured back as a 4 px core --
    # still a hairline in the panel's map area, hence 10.
    "racing_overview_floor_px": 10.0,
    # Which of the renderers paints the route.
    # "mesh"   -- the panel's own geometry (ARouteHintActor: a translucent, unlit
    #            band on the road that the module draws from /plan.json). It is
    #            the default because it is the nicer of the two and it is the
    #            only one that can eat the part already driven.
    # "racing" -- ARacingLineActor: the T-008 material (/Game/PathLine), a
    #            continuous ribbon whose UV.x is arc length over the whole route
    #            (0..1), with flowing chevrons and a lead glow ahead of the ego.
    # "debug"  -- the original world.debug.draw_line overlay, kept exactly as it
    #            was so the two can be compared side by side and so a run can
    #            fall back to it without a rebuild. It does not do the "pacman"
    #            cut: debug lines are painted per segment with a lifetime, and
    #            clearing them per tick would blink the whole route.
    "renderer": "mesh",
    # Colour of the route, "#RRGGBB". A field of its own so that changing the
    # colour can never be confused with changing the width (the width fields
    # above keep their exact meaning), and so both renderers share one colour:
    # the mesh reads it as the band tint, the debug overlay as the line colour.
    "color": "#00EBFF",
    # Material asset path for the band ("/Game/..." or "/Engine/..."), empty
    # for the built-in default. A field of its own so the look can be swapped
    # while a run is live (see /route/width), which is how the band was tuned
    # against opaque and translucent materials in one session.
    "material": "",
}
_ROUTE_WIDTH_LOCK = threading.Lock()
_ROUTE_WIDTH_MODES = ("pixels", "lane_ratio")
# Width source of the racing renderer. "racing_width" = racing_width_m is the
# authority (default); "lane_ratio" = lane_width * lane_ratio, opt-in only.
_ROUTE_WIDTH_RACING_MODES = ("racing_width", "lane_ratio")
# Three renderers: the hint mesh, the racing line (T-008 material), the debug
# overlay. The panel's chip cycles them in this order and the API validates
# against this tuple, so the two cannot drift apart.
_ROUTE_RENDERERS = ("mesh", "racing", "debug")
# Distance from the chase camera to the ego's route (12 m back, 18 m up); the
# /route/width `derived` block uses it to say what the current setting looks
# like from the follow view. New constant, no existing value changes.
ROUTE_FOLLOW_DISTANCE_M = 21.6
# CARLA's default lane width, used when no waypoint lane width is available
# (session not loaded yet, or a plan whose waypoints do not expose it).
ROUTE_FALLBACK_LANE_WIDTH_M = 3.5

# ---- overview framing: the panel's free rectangle --------------------------
# The map overview used to be framed from the *screen*: centred on the whole road
# network's bounding box at max(60, span*2.2), pitch -89.5, yaw 0. On the
# configuration screen that centre is behind opaque cards -- round 13 measured
# the drawn band at x[805..900] y[430..585] on a 1920x1019 capture whose vehicle
# card starts at y=392, so every pixel of it was covered, while the same frame
# with the panel hidden (overview-676m-nopanel.png) showed the complete cyan
# loop, arrows and all. Draw-only was never the problem; framing was.
#
# The panel is the only party that knows where its opaque cards are, so it
# reports the one rectangle it owns that is *not* covered and the camera frames
# the route inside it (STestPlatformUI::ReportViewRect -> POST /route/view_rect).
# Fields are normalized 0..1, origin top-left.
_ROUTE_VIEW_RECT_LOCK = threading.Lock()
# None = the panel has never reported (or was told "no rect"): the old
# whole-network framing stays in force, so a panel that cannot measure is never
# worse off than before.
_ROUTE_VIEW_RECT: dict | None = None
# Viewport the rect was measured in, in pixels, when the panel sent it. The fit
# is a pixel computation (a normalized width alone does not say how many pixels
# it is), so this is what makes the two agree; absent -> ROUTE_OVERVIEW_VIEWPORT.
_ROUTE_VIEW_RECT_VIEWPORT: tuple | None = None
# Margin kept inside the reported rect, as a fraction of its own size. The fit
# must not touch the border: the band has width, the border is where the card
# begins, and a 5 px band drawn exactly on the edge reads as clipped. 0.12 rather
# than 0.08 because the fit solves for the route's *centreline* extent: at 1280
# the drawn band is ~16 px wide, so half of it (~8 px) hangs outside the box the
# margin was computed for and the bottom arc got clipped by the legend row.
ROUTE_VIEW_RECT_MARGIN = 0.12
# No closer than this, whatever the route's size: below ~60 m the view stops
# being a map overview (a 40 m route would fill the frame with asphalt).
ROUTE_OVERVIEW_MIN_HEIGHT_M = 60.0
# Focal length of the *overview* camera, in pixels: half the viewport width.
# ROUTE_FOCAL_PX above (1604.6) is measured in the CHASE view and is the
# calibration of record for the hint band; the top-down camera has a different
# one. FTestPlatformModule::EnsureCamera sets FOVAngle 90 with
# bConstrainAspectRatio false, and the module's own RouteHintFocalPx() is
# viewport width * 0.5, so a 1920 px capture is 960 px. Using the chase focal
# here is what made `racing_drawn_overview_m` read 4.213 m for a band the module
# logs as 715 cm wide -- a 0.6x under-report of a *correct* render.
ROUTE_OVERVIEW_VIEWPORT_W = 1920.0
# Camera pitch for the overview, degrees. Was -89.5 (as near to straight down as
# the rig tolerates: a perfectly degenerate top-down basis makes the yaw axis
# ambiguous), which reads as a flat map with no perspective cue -- the operator's
# note was "向下一点，感觉有点离地面太远了". Tilting to -75 gives the ground plane
# a visible convergence (the near edge of the route is magnified, the far edge
# compressed) without turning the overview into a chase view; the height is
# still solved from the free rect by _fit_overview_camera, so lowering the pitch
# does not lower the camera into a clipped route. See the constant's history:
# the headroom the tilt frees up is real (the fit stops saturating the short
# axis), and -75 is the value checked in the 1920 and 1280 captures.
ROUTE_OVERVIEW_PITCH_DEG = -75.0


def _bounds_from_xy(points) -> tuple | None:
    """``(xmin, ymin, xmax, ymax)`` in metres from Locations or (x, y) pairs.

    Accepts either so the projection helpers below stay pure: the unit tests
    drive them with tuples (no ``carla`` import, no engine), the session drives
    them with ``carla.Location``. Unusable entries are skipped rather than
    raising -- a width or a camera hint must never break the tick loop.
    """
    xs: list = []
    ys: list = []
    for point in points or []:
        try:
            if isinstance(point, (tuple, list)):
                x, y = float(point[0]), float(point[1])
            else:
                x, y = float(point.x), float(point.y)
        except (TypeError, ValueError, AttributeError, IndexError):
            continue
        xs.append(x)
        ys.append(y)
    if not xs or not ys:
        return None
    return (min(xs), min(ys), max(xs), max(ys))


def _overview_focal_px(viewport_w=None) -> float:
    """Focal length of the overview camera, in pixels (see the constant)."""
    try:
        width = float(viewport_w) if viewport_w else ROUTE_OVERVIEW_VIEWPORT_W
    except (TypeError, ValueError):
        width = ROUTE_OVERVIEW_VIEWPORT_W
    return max(1.0, width * 0.5)


def _overview_viewport(viewport=None) -> tuple:
    """``(width, height)`` in pixels, defaulting to a 1920x1080 capture.

    The height only decides where "screen middle" is vertically, so the default
    aspect is enough when the panel did not send one; the panel always does.
    """
    if viewport and len(viewport) >= 2:
        try:
            w, h = float(viewport[0]), float(viewport[1])
            if w > 0.0 and h > 0.0:
                return (w, h)
        except (TypeError, ValueError):
            pass
    return (ROUTE_OVERVIEW_VIEWPORT_W, ROUTE_OVERVIEW_VIEWPORT_W * 9.0 / 16.0)


def _project_overview_point(offset_x, offset_y, cam_height, pitch_deg,
                            camera_origin_x, camera_origin_y,
                            viewport, focal_px) -> tuple:
    """Where one world point lands on screen, in pixels.

    The camera is the top-down preview rig: yaw 0, pitch ROUTE_OVERVIEW_PITCH_DEG,
    so *screen right* is +world Y and *screen up* is +world X (UE basis for a
    rotation about Y alone), and a point's depth is the component along the view
    axis rather than a constant height. That last point is what makes the fit
    still correct after the pitch was tilted from -89.5 to -75: the tilt is a
    rotation about Y, so the two axes above and the whole (depth, up) algebra
    hold unchanged, and only the numbers move. Skipping the tilt would be an
    0.4 % depth error at -89.5 and, more importantly, a ~2.6 m sideways shift of
    the frame centre at 300 m -- enough to push a narrow route into the card --
    so it is modelled exactly rather than approximated as straight down.

    ``offset_x``/``offset_y`` are the point's world position minus the camera's,
    all in metres (the unit the fit works in); the result is pixels.
    """
    vw, vh = viewport
    pitch = math.radians(pitch_deg)
    axis_x = math.cos(pitch)     # forward component along +X
    axis_z = -math.sin(pitch)    # forward component along -Z  (≈1, straight down)
    depth = axis_x * offset_x + axis_z * cam_height
    if depth <= 1e-6:
        depth = 1e-6
    up = axis_z * offset_x - axis_x * cam_height
    screen_x = vw * 0.5 + focal_px * offset_y / depth
    screen_y = vh * 0.5 - focal_px * up / depth
    return (screen_x, screen_y)


def _fit_overview_camera(bounds, rect, viewport=None) -> dict:
    """Camera pose that puts ``bounds`` inside ``rect``, centred, 8 % margin.

    ``bounds`` is ``(xmin, ymin, xmax, ymax)`` in metres (world x/y), ``rect`` is
    ``{"x","y","w","h"}`` normalized 0..1 with origin top-left. The returned
    pose is the same shape ``_compute_preview_camera`` has always produced:
    world centimetres plus pitch/yaw/roll, so nothing downstream changes.

    Two steps, both closed form:

    1. *Height* -- the route must fit BOTH ways, so the camera goes as far away
       as the tighter of the two axes demands (farther = smaller, never clipped):
       ``H >= f * extent_x / usable_height_px`` and
       ``H >= f * extent_y / usable_width_px``. Note the axis swap: screen up is
       +world X, screen right is +world Y (see _project_overview_point).
    2. *Offset* -- the route's centre must land on the *rect's* centre, not the
       screen's. Solving the tilted projection for the camera position that does
       that is the explicit two-unknown system below.

    The tilt makes the projected extent very slightly non-linear in H, so the
    result is then checked against the rect's corners-of-the-route and the height
    is raised until they are inside (bounded iterations; each one only ever
    pulls the camera back, so it cannot oscillate).
    """
    vw, vh = _overview_viewport(viewport)
    focal = _overview_focal_px(vw)
    xmin, ymin, xmax, ymax = bounds
    cx = (xmin + xmax) * 0.5
    cy = (ymin + ymax) * 0.5
    extent_x = max(0.0, xmax - xmin)   # screen *vertical* extent
    extent_y = max(0.0, ymax - ymin)   # screen *horizontal* extent

    rx = float(rect.get("x", 0.0))
    ry = float(rect.get("y", 0.0))
    rw = float(rect.get("w", 1.0))
    rh = float(rect.get("h", 1.0))
    usable_w = max(0.0, rw * (1.0 - ROUTE_VIEW_RECT_MARGIN) * vw)
    usable_h = max(0.0, rh * (1.0 - ROUTE_VIEW_RECT_MARGIN) * vh)

    height = ROUTE_OVERVIEW_MIN_HEIGHT_M
    if usable_w > 0.0 and extent_y > 0.0:
        height = max(height, focal * extent_y / usable_w)
    if usable_h > 0.0 and extent_x > 0.0:
        height = max(height, focal * extent_x / usable_h)

    # Rect centre in pixels, as an offset from the viewport centre. Screen y
    # grows downwards, so a rect above the middle has a negative dy.
    offset_px_x = ((rx + rw * 0.5) - 0.5) * vw
    offset_px_y = ((ry + rh * 0.5) - 0.5) * vh

    pitch = math.radians(ROUTE_OVERVIEW_PITCH_DEG)
    axis_x = math.cos(pitch)
    axis_z = -math.sin(pitch)

    def solve(use_height: float) -> tuple:
        """Camera (x, y) in metres putting the bounds centre on the rect centre.

        From the two projection equations
            screen_x = vw/2 + f * dy  / depth
            screen_y = vh/2 - f * up  / depth
        with depth = axis_x*dx + axis_z*H and up = axis_z*dx - axis_x*H, set them
        equal to the rect centre and eliminate dy, which leaves one equation in
        dx; dy follows from depth.
        """
        denominator = axis_z + offset_px_y * axis_x / focal
        if abs(denominator) < 1e-9:
            denominator = 1e-9
        dx = use_height * (axis_x - offset_px_y * axis_z / focal) / denominator
        depth = axis_x * dx + axis_z * use_height
        if depth <= 1e-6:
            depth = 1e-6
        dy = offset_px_x * depth / focal
        return (cx - dx, cy - dy)

    cam_x, cam_y = solve(height)

    # Corner check: the tilt shifts the projection by a fraction of a percent,
    # which the 8 % margin already absorbs -- but the *guarantee* the acceptance
    # asks for ("the route projects inside the rect") should not rest on a
    # judgement about how big "a fraction" is. Pull back until it is literally
    # true.
    for _ in range(6):
        worst = 1.0
        for corner_x in (xmin, xmax):
            for corner_y in (ymin, ymax):
                px, py = _project_overview_point(
                    corner_x - cam_x, corner_y - cam_y, height,
                    ROUTE_OVERVIEW_PITCH_DEG, cam_x, cam_y, (vw, vh), focal)
                half_w = usable_w * 0.5
                half_h = usable_h * 0.5
                centre_px_x = vw * 0.5 + offset_px_x
                centre_px_y = vh * 0.5 + offset_px_y
                if half_w > 0.0:
                    worst = max(worst, abs(px - centre_px_x) / half_w)
                if half_h > 0.0:
                    worst = max(worst, abs(py - centre_px_y) / half_h)
        if worst <= 1.0:
            break
        height *= worst * 1.02
        cam_x, cam_y = solve(height)

    return {
        "x": cam_x * 100.0,
        "y": cam_y * 100.0,
        "z": height * 100.0,
        "pitch": ROUTE_OVERVIEW_PITCH_DEG,
        "yaw": 0.0,
        "roll": 0.0,
    }


def _project_bounds_to_pixels(bounds, camera, viewport=None) -> dict | None:
    """Screen-space bbox of ``bounds`` under ``camera`` (the fit's own model).

    Used by the unit tests (assert the route lands inside the rect) and by the
    session's diagnostic log, so "the number in the log" and "the pixels in the
    capture" are the same computation and a screenshot can be checked against it
    instead of against an opinion.
    """
    if not bounds or not camera:
        return None
    vw, vh = _overview_viewport(viewport)
    focal = _overview_focal_px(vw)
    cam_x = float(camera.get("x", 0.0)) / 100.0
    cam_y = float(camera.get("y", 0.0)) / 100.0
    cam_h = float(camera.get("z", 0.0)) / 100.0
    pitch = float(camera.get("pitch", ROUTE_OVERVIEW_PITCH_DEG))
    xmin, ymin, xmax, ymax = bounds
    xs: list = []
    ys: list = []
    for corner_x in (xmin, xmax):
        for corner_y in (ymin, ymax):
            px, py = _project_overview_point(
                corner_x - cam_x, corner_y - cam_y, cam_h, pitch,
                cam_x, cam_y, (vw, vh), focal)
            xs.append(px)
            ys.append(py)
    return {
        "x0": min(xs), "y0": min(ys), "x1": max(xs), "y1": max(ys),
        "width_px": max(xs) - min(xs), "height_px": max(ys) - min(ys),
        "centre_x": (min(xs) + max(xs)) * 0.5,
        "centre_y": (min(ys) + max(ys)) * 0.5,
        "viewport_w": vw, "viewport_h": vh,
        "height_m": cam_h,
        "focal_px": focal,
    }


def _route_view_rect_snapshot() -> dict | None:
    """The panel's reported free rectangle, or None when it never reported one.

    A copy for the same reason as ``_route_width_snapshot``: an HTTP thread
    writes it while the tick thread and the load worker read it.
    """
    with _ROUTE_VIEW_RECT_LOCK:
        return dict(_ROUTE_VIEW_RECT) if _ROUTE_VIEW_RECT is not None else None


def _route_view_rect_viewport_snapshot() -> tuple | None:
    with _ROUTE_VIEW_RECT_LOCK:
        return _ROUTE_VIEW_RECT_VIEWPORT


def _route_view_rect_update(rect, viewport=None) -> dict | None:
    """Store (or clear) the reported rectangle and return what is stored now.

    ``rect=None`` clears it -- the backend then falls back to the whole-network
    framing, which is exactly the pre-existing behaviour (see
    _compute_preview_camera). Validation of numbers is the API's job; this only
    keeps the write atomic and copies the values.
    """
    global _ROUTE_VIEW_RECT, _ROUTE_VIEW_RECT_VIEWPORT
    with _ROUTE_VIEW_RECT_LOCK:
        if rect is None:
            _ROUTE_VIEW_RECT = None
            _ROUTE_VIEW_RECT_VIEWPORT = None
            return None
        _ROUTE_VIEW_RECT = {
            "x": float(rect["x"]),
            "y": float(rect["y"]),
            "w": float(rect["w"]),
            "h": float(rect["h"]),
        }
        _ROUTE_VIEW_RECT_VIEWPORT = _overview_viewport(viewport) if viewport else None
        return dict(_ROUTE_VIEW_RECT)


def _route_colour_rgb(text) -> tuple:
    """``"#RRGGBB"`` -> ``(r, g, b)``, falling back to the original cyan.

    The colour is a separate field from the width, and both renderers read it:
    the mesh as its band tint, this overlay as the line colour. Anything
    unparseable keeps the colour the debug line has always had, so a bad value
    can never blank the route out.
    """
    raw = str(text or "").strip().lstrip("#")
    if len(raw) != 6:
        return ROUTE_COLOR_RGB
    try:
        return (int(raw[0:2], 16), int(raw[2:4], 16), int(raw[4:6], 16))
    except ValueError:
        return ROUTE_COLOR_RGB


def _route_width_snapshot() -> dict:
    """The live width config as a copy.

    A copy, not the dict itself: the tick thread reads it every 20 Hz while an
    HTTP thread writes it, and a half-applied read (new mode, old pixel target)
    would draw one frame with a configuration that never existed.
    """
    with _ROUTE_WIDTH_LOCK:
        return dict(_ROUTE_WIDTH)


def _route_width_update(patch: dict) -> dict:
    """Apply the fields present in ``patch`` and return the new snapshot.

    Validation is the caller's job (the API reports a Chinese 400 per field);
    this only keeps the read-modify-write under one lock so two concurrent
    POSTs cannot lose each other's field.
    """
    with _ROUTE_WIDTH_LOCK:
        for key in ("mode", "follow_px", "overview_px", "lane_ratio", "racing_width_m",
                    "racing_width_mode", "racing_overview_floor_px", "renderer",
                    "color", "material"):
            if key in patch:
                _ROUTE_WIDTH[key] = patch[key]
        return dict(_ROUTE_WIDTH)


def _route_thickness_for(distance_m: float, *, follow: bool,
                         lane_width_m: float | None = None,
                         config: dict | None = None) -> float:
    """World-space thickness for one segment, from an explicit config.

    Pure (no CARLA, no Session), so the API's `derived` block and the drawing
    loop compute the width with the *same* formula instead of two copies that
    can drift apart. ``lane_width_m`` is the lane width the segment sits on;
    only ``mode == "lane_ratio"`` reads it, and it falls back to CARLA's default
    lane width when the caller has none.
    """
    cfg = _route_width_snapshot() if config is None else dict(config)
    if cfg.get("mode") == "lane_ratio":
        lane = lane_width_m
        if lane is None:
            lane = ROUTE_FALLBACK_LANE_WIDTH_M
        thickness = float(lane) * float(cfg.get("lane_ratio", 0.10))
    else:
        pixels = float(cfg.get("follow_px", ROUTE_LINE_PIXELS) if follow
                       else cfg.get("overview_px", ROUTE_OVERVIEW_LINE_PIXELS))
        thickness = pixels * float(distance_m) / ROUTE_FOCAL_PX
    return min(ROUTE_MAX_THICKNESS_M, max(ROUTE_MIN_THICKNESS_M, thickness))


# "Home" radius for the stall detector: the agent stops a few metres short of
# the destination waypoint, so a stop inside this radius is an arrival.
ARRIVAL_RADIUS_M = 12.0
# How long the car has to stand still at the destination before the run ends by
# itself. Simulation seconds, not wall clock: a synchronous run's clock is what
# the run is measured in, and it is the same clock `max_duration_s` uses.
# Three seconds is enough to distinguish "arrived" from "stopped at a light on
# the last few metres" (the planner's queue is empty in both cases) without
# making the operator wait after the car has clearly finished.
ARRIVAL_STOP_S = 3.0
# Background traffic: keep the ego's spawn clear and spread the cars out.
TRAFFIC_EGO_CLEARANCE_M = 25.0
TRAFFIC_MIN_GAP_M = 25.0
# Plan building: step used to walk a lane, and the lookahead over which the turn
# at a waypoint is measured (both metres). TURN_THRESHOLD_DEG is the agent
# library's own threshold (local_planner._compute_connection), so the RoadOption
# values mean what BasicAgent/BehaviorAgent already expect.
PLAN_SAMPLING_M = 2.0
PLAN_TURN_LOOKAHEAD_M = 10.0
TURN_THRESHOLD_DEG = 35.0
# Upper bound on how long route planning waits for a freshly loaded map to
# finish building its waypoint/topology data (see _wait_for_map_ready). The map
# normally settles in a few seconds; 30 s is a hard ceiling so a genuinely
# broken map fails visibly instead of hanging the preview.
MAP_READY_TIMEOUT_S = 30.0
MAP_READY_POLL_S = 0.2

# ---- client timeouts: steady state vs. a world load ---------------------- #
# Every CARLA call made by this backend shares one ``carla.Client``, and its
# timeout is a property of that client, not of the call. The steady-state value
# (the tick loop, a status read) is 30 s.
CLIENT_TIMEOUT_S = 30.0
# A world load needs much more. Measured on this machine (acceptance R2,
# 2026-12-04): ``LogLoad: Took 41.5 s to LoadMap(Town10HD_Opt.umap)`` in a cold
# editor process, and the simulator keeps the episode busy for tens of seconds
# after ``load_world`` returns -- the lights update, the Traffic Manager reset
# and the first ``apply_settings`` all wait on a server thread that is still
# finishing the map. With a flat 30 s, those waits expired and the session was
# declared ``state=error`` on a load that would have completed a moment later
# (2 of 4 preview_map attempts). So: one configurable timeout, default 120 s,
# held for the whole load *and settle* window and restored to 30 s afterwards.
MAP_LOAD_TIMEOUT_S = 120.0
MAP_LOAD_TIMEOUT_ENV = "TESTPLATFORM_MAP_LOAD_TIMEOUT_S"
# Bounds for the override: below 30 s would re-break a warm load, above 15 min
# stops being a timeout and becomes a hang nobody notices.
MAP_LOAD_TIMEOUT_RANGE = (30.0, 900.0)


def map_load_timeout_s() -> float:
    """The load/settle client timeout, seconds. Default 120, env-overridable.

    The override exists because the right number is a property of the machine
    (spinning disk vs NVMe, cold DDC vs warm): an operator whose first load takes
    90 s can raise it without a rebuild, and one on fast storage can tighten it.
    An unparseable or out-of-range value falls back to the default instead of
    raising -- a typo in an environment variable must not take the backend down.
    """
    raw = os.environ.get(MAP_LOAD_TIMEOUT_ENV, "")
    try:
        value = float(str(raw).strip())
    except (TypeError, ValueError):
        return MAP_LOAD_TIMEOUT_S
    if not math.isfinite(value):
        return MAP_LOAD_TIMEOUT_S
    low, high = MAP_LOAD_TIMEOUT_RANGE
    return min(max(value, low), high)



# What the shared client's timeout is *currently* set to. Probes that borrow the
# client for one cheap call set their own short timeout and used to restore a
# hard-coded 30 s, which could shorten an in-flight load's window back to 30 s
# mid-load (that is where the `time-out of 1500ms` lights updates came from).
# They restore this value instead, so the load's window survives them.
_CLIENT_TIMEOUT_NOW = CLIENT_TIMEOUT_S
_CLIENT_TIMEOUT_LOCK = threading.Lock()


def _set_client_timeout(client, seconds: float) -> None:
    """Set one client's timeout and remember it for the probing code."""
    global _CLIENT_TIMEOUT_NOW
    client.set_timeout(seconds)
    with _CLIENT_TIMEOUT_LOCK:
        _CLIENT_TIMEOUT_NOW = seconds


def _restore_client_timeout(client) -> None:
    """Undo a probe's short timeout without shortening an active load."""
    with _CLIENT_TIMEOUT_LOCK:
        seconds = _CLIENT_TIMEOUT_NOW
    client.set_timeout(seconds)

# start() briefly runs the world asynchronously so the spawn requests it issues
# (walkers, recorder) complete on a server tick, then re-applies synchronous
# mode at the run's rate (see start()). The tick loop runs throughout, so it can
# observe the intermediate asynchronous state and would report a "lost sync" that
# was really our own settings swap. A loss is only real if the simulator stays
# out of sync past this window; within it the observation is treated as the
# transient swap and not reported. (The first /start status sample used to be a
# false sync_lost=true from exactly this race.)
SYNC_CONFIRM_GRACE_S = 0.75

# CARLA's synchronous mode requires
#   fixed_delta_seconds <= max_substep_delta_time * max_substeps
# or the engine logs "fixed_delta_seconds is greater than max_substep_delta_time
# * max_substeps" and stops guaranteeing the requested physics resolution. The
# engine defaults are 0.01 s * 10 = 0.1 s, which the panel's 5 Hz (delta 0.2 s)
# and slower rates exceed.
#
# There is a second, independent limit: max_substeps must be in [1, 16] (the
# engine warns "the number of substeps is not valid ... range [1-16]"). So the
# count cannot simply grow to cover a slower rate -- the substep *size* has to
# grow once 16 steps are reached. MAX_SUBSTEPS is that hard ceiling.
PHYSICS_SUBSTEP_S = 0.01
MAX_SUBSTEPS = 16

# The scalar fields of carla.WeatherParameters, i.e. everything a custom weather
# block may set. The class also exposes preset names (ClearNoon, ...) as
# attributes; a plain hasattr() check would accept those keys and silently attach
# a junk instance attribute instead of reporting the typo.
_WEATHER_FIELDS = frozenset({
    "cloudiness", "precipitation", "precipitation_deposits", "wind_intensity",
    "sun_azimuth_angle", "sun_altitude_angle", "fog_density", "fog_distance",
    "fog_falloff", "wetness", "scattering_intensity", "mie_scattering_scale",
    "rayleigh_scattering_scale", "dust_storm",
})

# Inclusive bounds the catalogue already publishes to the panel, keyed by field
# name: this is the single source of truth, so a slider range and the backend
# check cannot drift apart. Only nine of the fourteen fields above appear here;
# a field without a published bound is merely required to be a finite number.
_WEATHER_BOUNDS: dict[str, tuple[Any, Any]] = {
    entry["key"]: (entry.get("min"), entry.get("max"))
    for entry in catalog.WEATHER_CUSTOM_KEYS
}


def _carla():
    import carla  # noqa: PLC0415  (lazy on purpose)

    return carla


# One CARLA client for the whole backend process, borrowed by every session.
#
# D1's leak was that a destroyed session kept its own ``carla.Client`` (and thus
# its Episode -> snapshot-stream thread -> LightManager) alive forever in
# SessionManager's records. The direct fix -- a fresh client per session, dropped
# on destroy -- removes that leak but destabilises LibCarla: after ~17
# create/preview/start/stop/destroy cycles the next ``load_world()`` segfaults the
# backend process (reproduced twice on a clean simulator: connection reset at ~18 s
# into the load, no Python traceback, no WER dump, simulator stays up). So instead
# the "refcount client" way: a single shared client, created once and reused, so
# there is no per-session client to leak AND no destroy-then-load_world churn. A
# session only borrows it (``self.client = _acquire_client()``) and drops its
# reference on release; the singleton lives for the process. All sessions share the
# one server episode anyway, so this is the natural ownership.
#
# The singleton must not be immortal, though: killing the editor leaves the
# stored client holding a socket that belongs to a dead process, and because
# every session borrows it, every later preview_map waited out the 300 s
# load_world timeout (a brand-new client connected to the restarted editor in
# ~3 s). It is therefore a cache with a liveness check -- see
# _client_still_connected -- and a rebuild that is rate-limited so a crashing
# editor cannot make every request pay for a reconnect.
_shared_client = None
_shared_client_lock = threading.Lock()

# Longest a liveness probe may block. The pybind11 binding does not release the
# GIL, so this number is also the longest /health and the tick loop freeze while
# a probe runs; 2 s is enough for a RPC to a live editor and far below the 30 s
# client timeout that used to hide the dead connection.
_CLIENT_PROBE_TIMEOUT_S = 2.0
# At most one replacement per this many seconds. An editor restarted in a loop
# gets a clear "try again" error instead of a reconnect storm.
_CLIENT_REBUILD_MIN_INTERVAL_S = 5.0
_last_client_rebuild = 0.0

# What the last shared-client probe saw, and which client it saw it on. /health
# reports this (D3): the question "can this backend still read the world" is
# answered by the client the sessions actually use, not by a throwaway one that
# would succeed while the shared client is wedged.
#
# Two separate facts are recorded, because they fail at different times and
# conflating them is how /health lied in the D3 report:
#   * ``handshake_ok`` -- port + ``get_server_version()`` on the cached client.
#     Cheap and safe to run repeatedly, but it keeps answering on a client whose
#     streams are stuck (that is exactly the D3 state).
#   * ``world_ok`` -- one real world query (version validation + Listen + tick)
#     run on a *newly built* client. It cannot be repeated on an established
#     client: ``get_world()`` returns a cached proxy, and poking an established
#     client with a call that can block froze the whole backend during
#     verification (see ``_client_still_connected``).
_SHARED_PROBE_TTL_S = 5.0
_shared_probe_lock = threading.Lock()
_shared_probe: dict = {
    "generation": -1,      # which _shared_client this result belongs to
    "handshake_ok": None,  # True / False / None (never probed)
    "world_ok": None,      # True / False / None (never validated)
    "error": None,
    "duration_s": None,
    "checked_at": 0.0,     # time.time()
}
# Bumped whenever the cached client is replaced or dropped, so a result from the
# previous client can never be read as evidence about the current one.
_shared_client_generation = 0
_shared_probe_refreshing = False
# When the in-flight probe started (0.0 = none). A world query that does not
# come back within the probe's own timeout is the D3 symptom seen from /health:
# the client is frozen, no error was raised, and nothing else would ever notice.
_shared_probe_started_at = 0.0
_SHARED_PROBE_STUCK_S = _CLIENT_PROBE_TIMEOUT_S + 1.0
# A CARLA call that timed out this recently is reason enough to replace the
# cached client: rebuilds are cheap, a 300 s load on a dead socket is not.
_STALE_CLIENT_TIMEOUT_WINDOW_S = 120.0
# Process-wide re-entrant lock serializing all LibCarla C++ RPC calls on the
# shared carla.Client. LibCarla's rpclib client is not thread-safe for
# concurrent set_timeout()/get_world()/try_spawn_actor() from parallel FastAPI
# worker threads and the background /health probe thread.
_carla_rpc_lock = threading.RLock()


def _replace_shared_client(client) -> None:
    """Install (or drop, with ``None``) the cached client and invalidate probes."""
    global _shared_client, _shared_client_generation
    _shared_client = client
    _shared_client_generation += 1


def _record_shared_probe(ok: bool, error=None, duration: float | None = None) -> None:
    """Record a handshake probe of the cached client (never a world verdict)."""
    with _shared_probe_lock:
        _shared_probe.update(
            generation=_shared_client_generation,
            handshake_ok=bool(ok),
            error=None if ok else (str(error)[:300] if error is not None else None),
            duration_s=None if duration is None else round(duration, 3),
            checked_at=time.time(),
        )


def _record_shared_world(ok: bool, error=None, duration: float | None = None) -> None:
    """Record a real world query, run on a client that was just built."""
    with _shared_probe_lock:
        _shared_probe.update(
            generation=_shared_client_generation,
            handshake_ok=True if ok else _shared_probe.get("handshake_ok"),
            world_ok=bool(ok),
            error=None if ok else (str(error)[:300] if error is not None else None),
            duration_s=None if duration is None else round(duration, 3),
            checked_at=time.time(),
        )



def _shared_probe_snapshot() -> dict:
    with _shared_probe_lock:
        return dict(_shared_probe)


def shared_client_health() -> dict:
    """What /health reports about the client the sessions borrow.

    Never blocks on a CARLA call: when the cached answer is older than
    ``_SHARED_PROBE_TTL_S`` (or belongs to a previous client) one probe is
    started in the background and the caller gets the current knowledge, marked
    ``fresh: false``. That keeps /health under the panel's patience while still
    turning red on the D3 wedge instead of repeating "connected" forever.
    """
    global _shared_probe_refreshing
    client = _shared_client
    probe = _shared_probe_snapshot()
    same_client = probe["generation"] == _shared_client_generation
    now = time.time()
    age = None if not probe["checked_at"] else round(now - probe["checked_at"], 2)
    fresh = bool(
        client is not None
        and same_client
        and probe["world_ok"] is not None
        and (now - probe["checked_at"]) < _SHARED_PROBE_TTL_S
    )
    if client is not None and not fresh:
        with _shared_probe_lock:
            start = not _shared_probe_refreshing
            if start:
                _shared_probe_refreshing = True
        if start:
            threading.Thread(target=_refresh_shared_probe, name="carla-shared-probe",
                             daemon=True).start()
    world_ok = probe["world_ok"] if same_client else None
    handshake_ok = probe["handshake_ok"] if same_client else None
    with _shared_probe_lock:
        inflight_s = (round(now - _shared_probe_started_at, 2)
                      if _shared_probe_refreshing and _shared_probe_started_at else None)
    stuck = bool(inflight_s is not None and inflight_s > _SHARED_PROBE_STUCK_S)
    error = probe["error"] if same_client else None
    if stuck:
        # No result and the query is past its own timeout: the client is wedged.
        # Report that instead of the last green answer, which is what made D3's
        # /health actively misleading.
        handshake_ok = False
        world_ok = False
        error = f"世界查询超过 {_SHARED_PROBE_STUCK_S:.0f} 秒仍未返回，客户端可能卡死"
    # Evidence beats a green memory: a CARLA call that timed out after the last
    # validated world query means the borrowed client's "ok" is stale. (Live run
    # #3 reported usable=true through a suspension because a cached
    # get_server_version() still answered.)
    evidence = carla_bridge.rpc_evidence(_STALE_CLIENT_TIMEOUT_WINDOW_S)
    timeout_age = evidence["timeout_age"]
    timed_out_and_unrecovered = bool(timeout_age is not None
                                     and not evidence["success_after_timeout"])
    if timed_out_and_unrecovered and not stuck:
        world_ok = False
        # Keep a probe's own error text when there is one: it says what CARLA
        # actually reported, which the timeout age cannot.
        if not error:
            error = f"{timeout_age:.0f} 秒前有 CARLA 调用超时，客户端可能已卡死"
    if handshake_ok is False and world_ok is None:
        # A client that cannot even complete the handshake has no usable world.
        world_ok = False
    return {
        "present": client is not None,
        "handshake_ok": handshake_ok,
        "world_ok": world_ok,
        "fresh": fresh,
        "probing": inflight_s is not None,
        "inflight_s": inflight_s,
        "generation": _shared_client_generation,
        "seconds_since_check": age,
        "duration_s": probe["duration_s"] if same_client else None,
        "error": error,
        # "usable" is the /health verdict for the borrowed client: False as soon
        # as either fact is known bad (D3: green health while every preview timed
        # out), True only once a real world query succeeded, None while unknown.
        "usable": (False if (world_ok is False or handshake_ok is False)
                   else (True if world_ok is True else None)),
    }


def _refresh_shared_probe() -> None:
    """Probe the borrowed client once, in the background (never on /health)."""
    global _shared_probe_refreshing, _shared_probe_started_at
    acquired = False
    try:
        client = _shared_client
        if client is None:
            return
        # Check TCP port before taking _carla_rpc_lock: a closed-port connect
        # takes ~1-2s on Windows and never touches the C++ carla.Client.
        if not carla_bridge.port_open():
            if _shared_client is client:
                _record_shared_probe(False, "端口未监听")
            return
        if _shared_client is not client:
            return
        # Never poke the shared carla.Client while another request (set_ego,
        # set_weather, preview, etc.) is actively using it: concurrent C++
        # set_timeout() + get_world() on the same rpclib client crashes Python.
        acquired = _carla_rpc_lock.acquire(blocking=False)
        if not acquired:
            return
        with _shared_probe_lock:
            _shared_probe_started_at = time.time()
        _client_still_connected(client)
    except Exception:  # noqa: BLE001 - a probe must never kill its thread's owner
        pass
    finally:
        if acquired:
            _carla_rpc_lock.release()
        with _shared_probe_lock:
            _shared_probe_refreshing = False
            _shared_probe_started_at = 0.0


def acquire_client_after_reset():  # pragma: no cover - thin test seam
    """Drop the cached client (used by tests and by an explicit reconnect)."""
    with _shared_client_lock:
        _replace_shared_client(None)


class WorldLoadLease:
    """Proof that one request owns the world-load slot of this process."""

    __slots__ = ("token", "map_id", "label", "started_at")

    def __init__(self, map_id: str, label: str) -> None:
        self.token = uuid.uuid4().hex[:12]
        self.map_id = map_id
        self.label = label
        self.started_at = time.monotonic()

    @property
    def elapsed_s(self) -> float:
        return time.monotonic() - self.started_at

    def __repr__(self) -> str:  # pragma: no cover - debugging aid
        return f"WorldLoadLease({self.map_id}, {self.elapsed_s:.1f}s)"


class WorldLoadGate:
    """Serialises ``load_world`` across the whole backend (D1).

    There is one editor, and ``load_world`` blocks it for tens of seconds while
    the Python interpreter inside the editor is frozen. Two requests in that
    window used to fight: the second one destroyed the session of the first
    *while its worker thread sat inside* ``load_world``, then its own load timed
    out after 30.4 s and left ``state=error`` -- or, when the destroy landed
    between two steps, the world name never got resolved and a bare catalogue id
    reached the engine ("Map 'Town01' not found").

    The gate is a *reservation*, not a queue, because the panel has no state to
    show a queued load in: a second request for a different map is refused with
    a readable "loading X, please wait" (409) that the panel already prints, and
    a second request for the *same* map answers with the in-flight session
    instead of starting a rival load. Both are better than a 30 s timeout that
    looks like a broken simulator.
    """

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._lease: WorldLoadLease | None = None

    def reserve(self, map_id: str, label: str = "") -> WorldLoadLease | None:
        with self._lock:
            if self._lease is not None:
                return None
            lease = WorldLoadLease(map_id, label)
            self._lease = lease
            return lease

    def release(self, lease: WorldLoadLease | None) -> None:
        if lease is None:
            return
        with self._lock:
            current = self._lease
            if current is not None and current.token == lease.token:
                self._lease = None

    def holder(self) -> dict | None:
        with self._lock:
            lease = self._lease
        if lease is None:
            return None
        return {
            "map": lease.map_id,
            "label": lease.label,
            "seconds": round(lease.elapsed_s, 1),
        }

    def busy_message(self, requested_map: str) -> str:
        holder = self.holder()
        if holder is None:
            return "正在加载地图，请稍候"
        seconds = holder["seconds"]
        if holder["map"] == requested_map:
            return (f"地图 {holder['map']} 正在加载（已 {seconds:.0f} 秒），"
                    "加载完成后会自动进入预览")
        return (f"正在加载地图 {holder['map']}（已 {seconds:.0f} 秒），"
                "请稍候再切换地图")

    def reset(self) -> None:  # pragma: no cover - test seam
        with self._lock:
            self._lease = None


# One editor, one load at a time. Imported by sessions_api to reserve before it
# destroys anything and released by the worker that actually loads.
world_load_gate = WorldLoadGate()


def _client_still_connected(client) -> bool:
    """Does ``client`` still answer a *handshake* on the RPC port?

    The socket is asked first: a closed port means the editor process is gone
    and costs no CARLA call at all. That alone is not enough -- the editor may
    already have been restarted, so the port is open again while this client's
    socket still points at the dead process.

    This is deliberately the cheap half of liveness (port + version handshake,
    ~2 s worst case) and it is NOT trusted to detect the D3 wedge, because it
    cannot: the handshake kept answering while every ``load_world`` timed out
    (126 s / 30 s / 47 s in a row). ``client.get_world()`` cannot see it either
    -- once a client has an episode, ``cc::Client::GetWorld`` ->
    ``Simulator::GetCurrentEpisode`` -> ``GetReadyCurrentEpisode`` returns the
    cached proxy without touching the network (LibCarla/source/carla/client/
    Client.h:124, detail/Simulator.cpp:145-159).

    So the wedge is detected by *evidence it leaves behind* rather than by
    poking a client that may hang: see ``_client_rebuild_reason`` (a recent
    timeout, the /health world probe) and ``_validate_client_world`` (a real
    world query, run only on a client that was just built and therefore has no
    episode yet). Poking an existing client with a call that can block is what
    froze the whole backend during verification -- a CARLA call holds the GIL
    for its entire timeout, so a probe that misjudges must never sit in the
    request path of a client that may already be wedged.
    """
    if not carla_bridge.port_open():
        _record_shared_probe(False, "端口未监听")
        return False
    client.set_timeout(_CLIENT_PROBE_TIMEOUT_S)
    started = time.monotonic()
    try:
        client.get_server_version()
    except Exception as exc:  # noqa: BLE001  (any RPC failure means "rebuild")
        carla_bridge.record_rpc(False, exc)
        _record_shared_probe(False, exc, time.monotonic() - started)
        return False
    else:
        # No record_rpc(True) here: the version handshake is answered from the
        # client's cached version string, so calling it a success would erase the
        # timeout evidence that is the only signal D3 has (live run #3: the
        # handshake answered while every real call timed out).
        _record_shared_probe(True, None, time.monotonic() - started)
        return True
    finally:
        # Restore whatever the caller had (steady state 30 s, or the long load
        # window of a preview that is in flight) so a probe can never shorten an
        # active load -- or leave the client on a timeout nobody asked for.
        _restore_client_timeout(client)


def _validate_client_world(client) -> bool:
    """Ask a *newly built* client for the world -- a real RPC, once per rebuild.

    A client without an episode has to validate versions, start listening and
    wait for a tick (``Simulator::GetReadyCurrentEpisode``), so this call talks
    to the server and honours the 2 s timeout. That makes it a genuine "the
    simulator can be read" check, which is why the result is what /health
    reports as the shared client's ``world_ok``.
    """
    client.set_timeout(_CLIENT_PROBE_TIMEOUT_S)
    started = time.monotonic()
    try:
        client.get_world()
    except Exception as exc:  # noqa: BLE001
        carla_bridge.record_rpc(False, exc)
        _record_shared_world(False, exc, time.monotonic() - started)
        return False
    else:
        carla_bridge.record_rpc(True)
        _record_shared_world(True, None, time.monotonic() - started)
        return True
    finally:
        _restore_client_timeout(client)


def _client_rebuild_reason(client) -> str | None:
    """Why the cached client must not be handed to a session (None = fine).

    D3 left a client that answered the handshake and then timed out every real
    operation. The evidence of that is recorded by ``carla_bridge.record_rpc``:
    within ``_STALE_CLIENT_TIMEOUT_WINDOW_S`` of a timeout, the cached client is
    replaced instead of reused. A replacement costs one ``carla.Client()`` and
    one validated world query, so being a little aggressive here is much cheaper
    than another 300 s ``load_world`` on a dead socket.
    """
    if not carla_bridge.port_open():
        return "端口未监听"
    evidence = carla_bridge.rpc_evidence(_STALE_CLIENT_TIMEOUT_WINDOW_S)
    age = evidence["timeout_age"]
    if age is not None and not evidence["success_after_timeout"]:
        return f"{age:.0f} 秒前有 CARLA 调用超时，客户端可能已卡死"
    if not _client_still_connected(client):
        return "握手失败"
    return None


def _acquire_client():
    """Return the process-wide shared ``carla.Client``, rebuilding it when dead."""
    global _last_client_rebuild
    with _shared_client_lock:
        client = _shared_client
        if client is not None:
            reason = _client_rebuild_reason(client)
            if reason is None:
                return client
            _replace_shared_client(None)
            now = time.monotonic()
            if now - _last_client_rebuild < _CLIENT_REBUILD_MIN_INTERVAL_S:
                raise SessionError(
                    "CARLA 连接刚刚中断，模拟器可能正在重启；请稍后重试"
                    f"（{paths.CARLA_HOST}:{paths.CARLA_PORT}）：{reason}")
            _last_client_rebuild = now
            carla_bridge.record_rpc(False, RuntimeError(reason))

        # A rebuild is only worth doing when something is listening; asking the
        # socket (0.3 s, no CARLA call) keeps the "editor is down" path cheap
        # and turns it into the same explicit error a fresh backend gives.
        if not carla_bridge.port_open():
            raise SessionError(
                f"CARLA 未运行：{paths.CARLA_HOST}:{paths.CARLA_PORT} 上没有监听"
                "（先启动 CarlaUnreal）")

        # The native client prints a version-mismatch warning the first time
        # it is asked for the world; the process-wide stderr filter keeps it
        # out of the terminal (see carla_bridge.install_stderr_filter).
        client = _carla().Client(paths.CARLA_HOST, paths.CARLA_PORT)
        client.set_timeout(30.0)
        _replace_shared_client(client)
        _last_client_rebuild = time.monotonic()
        # D3: a fresh socket is not a working client. Ask it for the world once
        # (2 s) before handing it out: when the simulator itself is wedged, the
        # alternative is a load_world that burns its full 300 s timeout and looks
        # like a broken backend. A readable error now is strictly better, and the
        # cost on a healthy editor is one RPC (~0.2 s) on a rebuild only.
        if not _validate_client_world(client):
            _replace_shared_client(None)
            probe = _shared_probe_snapshot()
            reason = probe.get("error") or "world query failed"
            raise SessionError(
                "模拟器连上了，但读不到世界（世界查询失败："
                f"{reason}）；模拟器可能卡死，请重启 CarlaUnreal")
        return client


def _positive_float(value: Any) -> float | None:
    """A finite, strictly positive number, or None.

    ``run.max_duration_s`` is optional and comes from the panel: absent, null,
    zero and a non-number all have to mean "no limit" rather than "stop at once"
    or a TypeError in the tick loop.
    """
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    number = float(value)
    if not math.isfinite(number) or number <= 0.0:
        return None
    return number


# --------------------------------------------------------------------------- #
# algorithm parameters -> the CARLA agent library
#
# The panel renders and posts whatever an algorithm's schema declares, so this
# module has to be equally schema-blind: every key it receives is offered to the
# agent. Only *names* are translated, because the library spells two of them
# differently. That translation is a rename table, not an allow-list: a key that
# is not listed is forwarded under its own name, and a key the agent turns out
# not to consume is reported in the session events instead of vanishing.
# --------------------------------------------------------------------------- #
_AGENT_PARAM_ALIASES: dict[str, tuple[str, ...]] = {
    # schema key -> the names the agent library knows it under
    "target_speed_kmh": ("target_speed",),
    # BasicAgent caches `_sampling_resolution` for its GlobalRoutePlanner while
    # its LocalPlanner reads `sampling_radius` for the queue it actually grows;
    # both have to be set or the two disagree.
    "sampling_resolution": ("sampling_resolution", "sampling_radius"),
}


def _agent_param_names(key: str) -> list[str]:
    names = [key]
    for alias in _AGENT_PARAM_ALIASES.get(key, ()):
        if alias not in names:
            names.append(alias)
    return names


def _ctor_split(cls, params: dict) -> tuple[dict, dict, set[str]]:
    """Split schema params into ``__init__`` kwargs, ``opt_dict`` entries, and
    the schema keys the constructor itself takes.

    The constructor's own signature decides what is a keyword argument, so a new
    agent class with a new first-class parameter needs no change here.
    """
    import inspect  # noqa: PLC0415

    try:
        accepted = {
            name for name in inspect.signature(cls.__init__).parameters
            if name not in ("self", "vehicle", "opt_dict", "map_inst", "grp_inst")
        }
    except (TypeError, ValueError):  # noqa: BLE001  (builtins / C types)
        accepted = set()

    kwargs: dict[str, Any] = {}
    opt_dict: dict[str, Any] = {}
    direct: set[str] = set()
    for key, value in params.items():
        hit = next((name for name in _agent_param_names(key) if name in accepted), None)
        if hit is not None:
            kwargs[hit] = value
            direct.add(key)
            continue
        # Everything else is offered to the agents' opt_dict, under every name
        # the library may look it up by. Both BasicAgent and LocalPlanner ignore
        # keys they do not know, so sending the aliases is safe. opt_dict alone
        # is not trusted, though: BasicAgent.__init__ overwrites
        # opt_dict['target_speed'] with its own positional default, which is why
        # the setters are tried afterwards as well.
        for name in _agent_param_names(key):
            opt_dict[name] = value
    return kwargs, opt_dict, direct


def _value_kind(value: Any) -> str:
    if isinstance(value, bool):
        return "bool"
    if isinstance(value, (int, float)):
        return "number"
    if isinstance(value, str):
        return "str"
    return "other"


def _takes_one_positional(method) -> bool:
    """True when ``method(value)`` is a sane call: one positional parameter."""
    import inspect  # noqa: PLC0415

    try:
        params = list(inspect.signature(method).parameters.values())
    except (TypeError, ValueError):  # noqa: BLE001  (C callables)
        return True
    positional = [
        p for p in params
        if p.kind in (p.POSITIONAL_ONLY, p.POSITIONAL_OR_KEYWORD)
    ]
    return 1 <= len(positional) <= 2 and not any(
        p.kind == p.VAR_POSITIONAL for p in params)


def _read_agent_param(agent, key: str) -> list[str]:
    """Read the parameter back off the agent, so "applied" is not just a claim.

    Returns ``holder.attr=value`` strings for every place the key is stored.
    """
    holders = [agent]
    try:
        planner = agent.get_local_planner()
    except Exception:  # noqa: BLE001
        planner = None
    if planner is not None:
        holders.append(planner)
    out: list[str] = []
    for holder in holders:
        for name in _agent_param_names(key):
            attr = f"_{name}"
            if hasattr(holder, attr):
                try:
                    out.append(f"{type(holder).__name__}.{attr}={getattr(holder, attr)!r}")
                except Exception:  # noqa: BLE001
                    continue
    return out


def _apply_agent_param(agent, key: str, value: Any) -> list[str]:
    """Apply one parameter to a built agent; return what took it.

    Per holder, in order: a ``set_<name>`` method, a plain ``<name>`` method,
    then the private ``_<name>`` attribute the agent library stores the value in.
    Holders are the agent and its local planner, and every alias name is tried on
    each, because the library splits one schema knob over both (the agent's
    ``_sampling_resolution`` and its planner's ``_sampling_radius``).

    The private-attribute write is guarded by type: ``_behavior`` holds a
    Cautious/Normal/Aggressive object, not the schema's enum string, so a
    blanket setattr would replace it with a str and break the agent's next
    frame. Only a value of the same kind as the stored one is written.
    """
    holders = [agent]
    try:
        planner = agent.get_local_planner()
    except Exception:  # noqa: BLE001
        planner = None
    if planner is not None:
        holders.append(planner)

    hits: list[str] = []
    for holder in holders:
        for name in _agent_param_names(key):
            setter = getattr(holder, f"set_{name}", None)
            if callable(setter) and _takes_one_positional(setter):
                try:
                    setter(value)
                except Exception:  # noqa: BLE001
                    continue
                hits.append(f"{type(holder).__name__}.set_{name}()")
                continue
            plain = getattr(holder, name, None)
            if callable(plain) and _takes_one_positional(plain):
                try:
                    plain(value)
                except Exception:  # noqa: BLE001
                    continue
                hits.append(f"{type(holder).__name__}.{name}()")
                continue
            attr = f"_{name}"
            if not hasattr(holder, attr):
                continue
            current = getattr(holder, attr)
            if _value_kind(current) != _value_kind(value):
                # e.g. _behavior (an object) vs the schema's "normal" string:
                # this attribute is not where that parameter lives.
                continue
            try:
                setattr(holder, attr, value)
            except Exception:  # noqa: BLE001
                continue
            hits.append(f"{type(holder).__name__}.{attr}")
    return hits


class SessionError(RuntimeError):
    pass



# ---- Traffic Manager RPC port ------------------------------------------- #
# The TM's RPC server is created *in this backend process* (LibCarla
# TrafficManager::CreateTrafficManagerServer), listening on
# carla::traffic_manager::constants::Networking::TM_DEFAULT_PORT = 8000, and the
# simulator is told where to find it. It is not one of the simulator's own
# ports: carla_port+1/+2 are streaming/secondary and belong to the editor, so
# probing those would answer a different question and could never explain this
# failure.
#
# When the bind fails, TrafficManagerServer's constructor retries the *same*
# port MIN_TRY_COUNT (20) times, 500 ms apart, and then throws -- which is why
# the symptom is a 10-second stall followed by "trying to create rpc server for
# traffic manager; but the system failed to create because of bind error."
# surfacing at spawn_ego (set_autopilot -> TM ctor -> CreateTrafficManagerServer).
# Observed 2026-12-04 round 13: 2 of 4 preview_map attempts died this way with a
# *different* Traffic Manager already holding 8000 in that interpreter.
#
# So the port is checked and, when taken, re-bound BEFORE the first TM call: a
# TM is keyed by port (TrafficManager::_tm_map), so a free port both fixes the
# bind and gives this backend its own TM rather than attaching to one that will
# never step our world. get_trafficmanager(port) and set_autopilot(…, tm_port)
# both take the port, so this needs no simulator restart and no fork change.
CARLA_TM_PORT_ENV = "CARLA_TM_PORT"
# How far past the configured port the search may walk before giving up. TM
# ports are cheap (one listening socket) and nothing else uses this range, but a
# scan has to end: 32 consecutive taken ports means something is wrong with the
# machine, not with us.
TM_PORT_REBIND_SPAN = 32
# One probe is a non-blocking bind, but the wait-and-reprobe exists because the
# common collision is a TM that is *shutting down* (a previous backend exiting,
# a session destroy that is still in flight). 3 s is the number the round-13
# evidence supports: the failed loads had spent 57.5 s, so the port had been held
# for a while, and a transient holder releases well inside this window.
TM_PORT_RECHECK_S = 3.0
TM_PROBE_TIMEOUT_S = 0.3


def tm_port() -> int:
    """The Traffic Manager RPC port this backend should use.

    Read at call time rather than import time so a test (or an operator) can
    change ``CARLA_TM_PORT`` without reloading the module.
    """
    raw = os.environ.get(CARLA_TM_PORT_ENV, "")
    try:
        value = int(str(raw).strip())
    except (TypeError, ValueError):
        value = paths.CARLA_TM_PORT
    if value <= 0 or value > 65535:
        value = paths.CARLA_TM_PORT
    return value


def _port_is_free(port: int, host: str = "127.0.0.1") -> bool:
    """True when we can bind ``port`` -- i.e. the TM could bind it.

    Bind, not connect: the TM's failure is a *bind* failure, and a port held by
    a process in a different network namespace or with SO_REUSEADDR would answer
    a connect() probe differently from what the bind will do. SO_REUSEADDR is
    cleared so this answers the question the TM will ask.
    """
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 0)
        sock.bind((host, port))
        return True
    except OSError:
        return False
    finally:
        sock.close()


def _port_holder(port: int) -> str:
    """Who holds ``port``, as "pid 1234 (UnrealEditor.exe)", or "" if unknown.

    Best effort on purpose: the answer is operator-facing evidence, and the code
    path that needs it must still work on a machine without psutil or where the
    holder is another user's process and cannot be inspected. Never raises.
    """
    pid = _port_owner_pid(port)
    if pid is None:
        return ""
    return f"pid {pid} ({_pid_name(pid)})"


def _pid_name(pid: int) -> str:
    """"python.exe" for a readable pid, "?" when it cannot be inspected."""
    try:
        import psutil  # noqa: PLC0415

        return psutil.Process(pid).name()
    except Exception:  # noqa: BLE001
        return "?"


def _port_owner_pid(port: int) -> int | None:
    """PID listening on ``port``, or None when that cannot be determined.

    None is ambiguous on purpose ("no listener *or* no permission to see it"),
    and every caller treats it as "not known to be ours", which is the safe
    reading: an unattributable holder is reported, never assumed to be us.
    """
    try:
        import psutil  # noqa: PLC0415  (optional, only needed for this message)
    except Exception:  # noqa: BLE001
        return None
    try:
        for conn in psutil.net_connections(kind="inet"):
            if (conn.laddr and conn.laddr.port == port
                    and conn.status == psutil.CONN_LISTEN):
                return conn.pid
    except Exception:  # noqa: BLE001  (no permission, no net_connections support)
        return None
    return None


class TmPortError(SessionError):
    """The Traffic Manager's RPC port is held and no free one was found."""


# Ports whose Traffic Manager was created by *this* process. LibCarla keeps the
# TM's RPC server alive for the life of the process, so from the second session
# on the configured port is held -- by us. Asking psutil "who holds it" was the
# only way to tell, and psutil is not a declared dependency: without it every
# session read its own TM as a foreign holder, waited, and re-bound one port
# higher, leaking a TM per session until the scan window ran out. Remembering
# which ports we handed out answers the same question with no dependency.
_OWNED_TM_PORTS: set[int] = set()
_OWNED_TM_PORTS_LOCK = threading.Lock()


def _note_tm_port_owned(port: int) -> None:
    with _OWNED_TM_PORTS_LOCK:
        _OWNED_TM_PORTS.add(int(port))


def _tm_port_is_owned(port: int) -> bool:
    with _OWNED_TM_PORTS_LOCK:
        return int(port) in _OWNED_TM_PORTS


def ensure_tm_port() -> dict:
    """Make sure the Traffic Manager can bind a port; re-bind if it cannot.

    Returns a report ``{"port", "configured_port", "rebound", "holder",
    "waited_s", "owned_by_self"}`` where ``port`` is the one the caller must
    pass to every TM call. Raises :class:`TmPortError` with the holder's identity
    when no port in the scan window is free -- that message says "port in use",
    never "timed out", because the whole point of this preflight is that the
    round-13 failure looked like a timeout for 57.5 s while the actual cause was
    a taken port.

    A port held by *this* process is not a conflict: the TM's RPC server is
    created in the backend process, so after the first ``set_autopilot`` the
    configured port is held by our own TM and reusing it is exactly right. Only
    a *foreign* holder can cause the bind failure, so only a foreign holder can
    trigger a rebind (``owned_by_self`` vs ``holder``).

    A rebind is recorded in the report (and logged) rather than done silently:
    ``port_rebound: 8000 -> 8001`` is the answer to "why is the TM on a
    different port than I configured?".
    """
    configured = tm_port()
    report = {
        "port": configured,
        "configured_port": configured,
        "rebound": None,
        "holder": "",
        "waited_s": 0.0,
        "owned_by_self": False,
    }
    if _port_is_free(configured):
        return report

    # Our own TM from an earlier session: no psutil needed to know that.
    if _tm_port_is_owned(configured):
        report["owned_by_self"] = True
        return report

    # Not free. Before calling that a collision, ask *who* holds it: this
    # process's own TM is the expected steady state once a session has run once,
    # and rebinding away from it would create a second TM for no reason.
    owner = _port_owner_pid(configured)
    if owner is not None and owner == os.getpid():
        report["owned_by_self"] = True
        return report

    # Genuinely foreign. It may be a TM on its way out (a backend exiting, a
    # destroy still in flight), so ask again before moving: rebinding when the
    # configured port would have come free is worse than waiting briefly,
    # because the configured port is what the operator expects.
    holder = _port_holder(configured)
    deadline = time.monotonic() + TM_PORT_RECHECK_S
    while time.monotonic() < deadline:
        time.sleep(min(0.25, max(0.0, deadline - time.monotonic())))
        if _port_is_free(configured):
            report["waited_s"] = round(TM_PORT_RECHECK_S, 2)
            report["holder"] = holder
            return report
        # It can also become *ours* mid-wait (a TM shutting down hands the port
        # back and ours picks it up); same verdict as the initial check.
        owner = _port_owner_pid(configured)
        if owner is not None and owner == os.getpid():
            report["owned_by_self"] = True
            return report

    report["waited_s"] = round(TM_PORT_RECHECK_S, 2)
    report["holder"] = _port_holder(configured) or holder

    # Still taken. Walk the scan window for a free port.
    for candidate in range(configured + 1, configured + 1 + TM_PORT_REBIND_SPAN):
        if candidate > 65535:
            break
        if _port_is_free(candidate):
            report["port"] = candidate
            report["rebound"] = f"{configured} -> {candidate}"
            detail = (
                f"TM 端口 {configured} 被占用（{report['holder'] or '占用者未知'}），"
                f"已改绑到 {candidate}（port_rebound: {report['rebound']}）")
            print(f"[tm-port] {detail}", flush=True)
            return report

    raise TmPortError(
        f"TM 端口被占，不是超时：{configured} 被 "
        f"{report['holder'] or '其它进程'} 占用，"
        f"且随后 {TM_PORT_REBIND_SPAN} 个端口也都被占用"
        f"（已等 {report['waited_s']:.0f} s 复查）。"
        "请结束占用该端口的进程，或设置 CARLA_TM_PORT 指到空闲端口后重启后端")

# --------------------------------------------------------------------------- #
# map validation (world-free)
#
# Same layer and same reason as the weather check below: a *fresh config* is
# checked before a Session exists and before preview_map destroys the running
# one. Unknown map names used to pass the deny-list-only check, answer 200, and
# only fail later while resolving the route -- after the operator's world had
# already been torn down. The catalogue's ALLOWED_MAPS list is the allow-list;
# EXCLUDED_MAPS stays a deny-list with its original wording.
# --------------------------------------------------------------------------- #
def map_key(value: Any) -> str:
    """Comparison key for any map spelling the launch paths hand us.

    Accepts the catalogue id (``Town10HD``), what the simulator actually ships
    (``Town10HD_Opt``), an object path with the asset suffix
    (``/Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt``) and any casing; the key is
    the package's leaf name, ``_Opt`` removed, lower-cased. This is the same
    normalisation preview() and _resolve_world_name() used inline, collected in
    one place so the allow-list check and the world-name match cannot drift.
    """
    text = str(value).strip()
    leaf = text.replace("\\", "/").rsplit("/", 1)[-1]
    dot = leaf.rfind(".")  # object path's trailing ".AssetName"
    if dot > 0:
        leaf = leaf[:dot]
    low = leaf.lower()
    if low.endswith("_opt"):
        low = low[:-4]
    return low


_ALLOWED_MAP_BY_KEY = {map_key(name): name for name in paths.ALLOWED_MAPS}
_EXCLUDED_MAP_BY_KEY = {map_key(name): name for name in paths.EXCLUDED_MAPS}


def resolve_map_id(value: Any) -> str:
    """Validate a config ``map`` value and return the catalogue id for it.

    Raises SessionError naming the offending input; an excluded map keeps its
    historical "不在可选地图列表里" message, anything outside the allow-list is
    reported as an unknown map (with the selectable range), never as a missing
    route preset.
    """
    if not isinstance(value, str):
        raise SessionError(
            f"map 必须是字符串，收到 {type(value).__name__}: {value!r}")
    if not value.strip():
        raise SessionError("map 不能为空")
    key = map_key(value)
    if not key:
        raise SessionError(f"未知地图 {value!r}：无法从该值解析出地图名")
    if key in _EXCLUDED_MAP_BY_KEY:
        raise SessionError(f"{_EXCLUDED_MAP_BY_KEY[key]} 不在可选地图列表里")
    canonical = _ALLOWED_MAP_BY_KEY.get(key)
    if canonical is None:
        allowed = "、".join(paths.ALLOWED_MAPS)
        raise SessionError(f"未知地图 {value!r}；可选地图：{allowed}")
    return canonical


def validate_map_config(config: dict) -> None:
    """Validate ``config['map']`` and canonicalise it to the catalogue id.

    Rewriting the value here (``/Game/.../Town10HD_Opt`` -> ``Town10HD``) is what
    lets the rest of the runner keep using ``config['map']`` as the route-preset
    key instead of having to normalise it again at every use.
    """
    config["map"] = resolve_map_id(config.get("map"))


# --------------------------------------------------------------------------- #
# weather validation (world-free)
#
# These live at module level, not on Session, because a *fresh config* has to be
# checked before a Session exists at all: POST /sessions creates one and
# POST /sessions/preview_map destroys the current one before creating the next.
# Both paths build their config through the same helpers below, so an invalid
# weather block is a 400 that leaves the caller's world untouched.
# --------------------------------------------------------------------------- #
def _resolve_weather_params(preset, custom):
    """Validate a (preset, custom) pair and return its WeatherParameters.

    Pure: it never touches a world, so the same check runs when a fresh config
    is posted (before any session or map load) and when preview applies the
    stored config. Unknown presets and bad custom values raise SessionError
    naming the offending input.
    """
    carla = _carla()
    if not isinstance(preset, str):
        raise SessionError(f"weather.preset 必须是字符串，收到 {preset!r}")
    if preset == "custom":
        return _custom_weather_params(custom)
    preset_obj = getattr(carla.WeatherParameters, preset, None)
    # The class also carries methods/attributes (clone, _fields, ...); only a
    # real WeatherParameters instance is a usable preset.
    if not isinstance(preset_obj, carla.WeatherParameters):
        raise SessionError(f"未知天气预设 {preset}")
    return preset_obj


def _custom_weather_params(custom):
    """Build the WeatherParameters for ``preset == "custom"``.

    Custom weather is a *baseline plus the fields the operator moved*, not
    a bare struct: ``carla.WeatherParameters()`` is all zeros (sun altitude
    0 = on the horizon, fog_distance 0), which renders as a dim, fog-less
    scene nobody asked for when the panel is on "custom" and every slider is
    still untouched. ClearNoon -- the platform's own default preset -- is a
    sane daylight baseline, so an empty/missing ``custom`` block is simply
    ClearNoon and a partial block starts from it.

    Unknown keys and non-numeric/non-finite values are errors, not silently
    dropped: a typo used to do nothing at all, which looks like the weather
    being ignored. The message names the offending key (and the accepted
    field names for an unknown one) so the operator can fix it.
    """
    carla = _carla()
    params = carla.WeatherParameters()
    baseline = carla.WeatherParameters.ClearNoon
    for field in _WEATHER_FIELDS:
        setattr(params, field, getattr(baseline, field))
    if custom is None:
        return params
    if not isinstance(custom, dict):
        raise SessionError(
            f"weather.custom 必须是对象（键为天气字段名），收到 {type(custom).__name__}")
    unknown = sorted(k for k in custom if k not in _WEATHER_FIELDS)
    if unknown:
        raise SessionError(
            "weather.custom 含未知字段：" + "、".join(unknown)
            + "；可用字段：" + "、".join(sorted(_WEATHER_FIELDS)))
    for key, value in custom.items():
        # bool is a subclass of int, so float(True) == 1.0 and the "casts to a
        # number" check below would accept ``true``/``false`` as 1/0. A weather
        # field is a number, never a boolean; reject it explicitly.
        if isinstance(value, bool):
            raise SessionError(
                f"weather.custom.{key} 需要数字，收到布尔值 "
                f"{str(value).lower()}")
        try:
            number = float(value)
        except (TypeError, ValueError):
            raise SessionError(
                f"weather.custom.{key} 必须是数字，收到 {value!r}") from None
        if not math.isfinite(number):
            raise SessionError(
                f"weather.custom.{key} 必须是有限数值，收到 {value!r}")
        # Range check runs after the finite check so NaN/inf never produce a
        # nonsense bounds message. Fields with no published bound are only
        # required to be finite numbers.
        low, high = _WEATHER_BOUNDS.get(key, (None, None))
        if ((low is not None and number < low)
                or (high is not None and number > high)):
            if low is not None and high is not None:
                allowed = f"{low:g}–{high:g}"
            elif low is not None:
                allowed = f"≥ {low:g}"
            else:
                allowed = f"≤ {high:g}"
            raise SessionError(
                f"weather.custom.{key} 应在 {allowed} 之间，收到 {value!r}")
        setattr(params, key, number)
    return params


def validate_weather_config(weather_cfg) -> None:
    """Validate a ``config['weather']`` block with no world and no session.

    ``POST /sessions`` and ``POST /sessions/preview_map`` carry the weather
    block inside a fresh config. Running this before the session is created --
    and, for preview_map, before the *current* session is destroyed -- turns a
    bad value into a 400 that leaves the operator's world untouched.
    """
    if weather_cfg is None:
        weather_cfg = {}
    if not isinstance(weather_cfg, dict):
        raise SessionError(
            f"weather 必须是对象，收到 {type(weather_cfg).__name__}")
    preset = weather_cfg.get("preset", "ClearNoon")
    _resolve_weather_params(preset, weather_cfg.get("custom"))


def validate_new_session_config(config: dict) -> None:
    """Cheap, world-free validation of a fresh session config.

    Covers the two things a create would otherwise reject only *after* side
    effects: the map allow-list and the weather block. ``preview_map`` runs
    this before it destroys the current session, so a bad config never costs
    the operator a running world.
    """
    if not isinstance(config, dict):
        raise SessionError("会话配置必须是对象")
    validate_map_config(config)
    validate_weather_config(config.get("weather"))


class Session:
    def __init__(self, session_id: str, config: dict):
        self.id = session_id
        self.config = config
        self.state = "created"
        self._carla_lock = _carla_rpc_lock
        self.error: str | None = None
        self.created_at = time.time()
        self.started_at: float | None = None
        self.stopped_at: float | None = None

        self.output_dir = paths.RUNS_DIR / session_id
        self.output_dir.mkdir(parents=True, exist_ok=True)

        self.client = None
        self.world = None
        self.map = None
        self.ego = None
        self.agent = None
        # The process-global TrafficManager proxy this session obtained at /start
        # (client.get_trafficmanager()). Kept so destroy() can shut it down: the
        # TM is a process-wide singleton keyed by port and is otherwise never
        # released, which is one half of the long-lived-backend wedge (D1).
        self.traffic_manager = None
        # Which TM port THIS session bound. Every TM call has to use the same
        # one -- a TM is keyed by port, so a set_autopilot on a different port
        # would create a second TM rather than talk to this one. Resolved by the
        # preflight in preview()/start() (see ensure_tm_port) and defaulting to
        # the configured port so a status read before then still answers.
        self._tm_port = tm_port()
        self._tm_port_report: dict | None = None
        self.traffic: list[Any] = []
        self.walkers: list[Any] = []
        self.spectator = None

        self.tick = 0
        self.sim_time = 0.0
        self.route_waypoints: list[dict] = []
        self.route_length_m = 0.0
        self.travelled_m = 0.0
        self.events: list[dict] = []
        self.metrics: list[dict] = []
        self.preview_camera: dict | None = None
        # Which camera the route's world-thickness was last calibrated for; a
        # preview<->follow switch must flush the old lines (see the tick loop).
        self._route_view_mode = "preview"
        # Who paints the route right now ("debug" overlay vs "mesh" geometry);
        # kept per session so a switch inside one run is noticed on the next tick.
        self._route_renderer = "mesh"
        # True when _route_camera_position() could not read the pose and fell
        # back to the assumed view height; surfaced in status for diagnosis.
        self._route_width_assumed = False
        self.preview_degraded = False
        # Preview and the run it turns into are separate phases with separate
        # rates, so each gets its own overrun streak and its own "already
        # degraded" flag. They used to share `preview_degraded`, and that made a
        # slow preview switch the running-phase watchdog off for the rest of the
        # session: a run that overran every tick never fell back to
        # RUN_FALLBACK_HZ, because the branch was gated on a flag the preview had
        # already set.
        self.run_degraded = False
        self._preview_overruns = 0
        self._run_overruns = 0
        self._paused = False
        self.last_error: str | None = None
        # Full traceback behind last_error (not exposed over HTTP: the one-line
        # summary above says which step and how many seconds, which is what the
        # operator needs; the stack is for whoever reads the process log).
        self.last_error_traceback: str | None = None
        # Where the last preview load spent its time: {"step", "elapsed_s",
        # "timeout_s"}. Reported by /sessions/current so a slow map is visible
        # as a number instead of a mystery.
        self._load_timing: dict | None = None

        self._thread: threading.Thread | None = None
        self._stop_evt = threading.Event()
        self._lock = threading.Lock()
        self._target_hz = PREVIEW_HZ
        # Timestamps (perf_counter) of the ticks this loop completed, kept only
        # as far back as MEASURE_TICK_HZ_WINDOW_S: `tick_hz` is counted from
        # these instead of echoing `_target_hz` (see measured_tick_hz).
        self._tick_stamps: deque[float] = deque(maxlen=512)
        self._tick_stamps_lock = threading.Lock()
        # Wall-clock seconds between the last two ticks. It sizes the
        # measurement window (see _measured_window_s), so it belongs to the
        # phase it was measured in and is cleared with the stamps.
        self._last_tick_interval_s = 0.0
        self._running_metrics = False
        self._recording = False
        self._stalled_ticks = 0
        self._stall_reported = False
        self._destination = None
        self._arrived_reported = False
        # ---- how and when a run ends by itself (see _request_auto_stop) ----
        # `run.max_duration_s` was posted by the panel (300 s) and never read, and
        # `ego_arrived` only recorded an event, so a car that reached its
        # destination sat there forever and the panel never came back.
        run_cfg = config.get("run") or {}
        self.max_duration_s: float | None = _positive_float(
            run_cfg.get("max_duration_s"))
        self._arrival_stop_s = ARRIVAL_STOP_S
        # Simulation seconds spent standing still *at the destination* since the
        # arrival was first seen; None until the car gets there.
        self._arrived_at_sim: float | None = None
        self._auto_stop_started = False
        self._teardown_lock = threading.Lock()
        self._torn_down = False
        # The world-load slot this session holds while loading (D1); set by
        # sessions_api.preview_map before the worker starts, released by
        # preview()/destroy() whichever comes first.
        self._load_lease = None
        self.stop_reason: str | None = None
        self._route_draw_error: str | None = None
        # Set when the drawn line no longer matches what should be on screen (a
        # preset switch, or the route hidden); the tick loop does the actual
        # flush, because it owns the simulator connection.
        self._route_clear_pending = False
        # Set by Session.request_route_redraw() (an HTTP thread) when the width
        # config changed; the tick loop consumes it and reuses the clear+repaint
        # path below. It has to be session state: `bForceRouteDraw` is local to
        # one tick iteration, so an HTTP caller cannot reach it. A plain bool
        # assignment is atomic under the GIL, and the worst case of a lost race
        # is one refresh interval of the old width.
        self._route_redraw_pending = False
        # Set by request_preview_reframe() (an HTTP thread, from POST
        # /route/view_rect) when the panel reported a different free rectangle;
        # the tick loop recomputes the overview pose on that tick. A separate
        # flag from the redraw one: the rect moves the camera, not the width.
        self._preview_reframe_pending = False
        # Why the overview pose is what it is: "route" (the route's own bounds
        # inside the reported rect), "network" (the pre-existing whole-map
        # fallback) or "none". Surfaced in the status and in the load log, so
        # "the route is framed from the route" is evidence, not an assumption.
        self._preview_framing: dict = {}
        # Per-segment lane widths, in the same order as `_route_points` (see
        # _cache_route_points), plus their mean; the "lane_ratio" width mode is
        # a fraction of these rather than of the camera distance.
        self._route_lane_widths: list = []
        self._route_lane_width_avg: float | None = None
        self._traffic_report: dict = {}
        self.show_route = bool(config.get("run", {}).get("show_route", True))
        self._route_points: list = []
        self._route_color = None
        # True while `_route_points` describe the run that just ended rather than
        # the plan a live session owns. The teardown keeps that polyline on
        # purpose (the configuration screen draws the route hint from it), so
        # "there are points" no longer means "a session is running it": this flag
        # is what tells the two apart, for the pac-man cut and for the client.
        self._route_from_last_run = False
        # The plan the agent actually follows, and the polyline drawn for it:
        # the overlay has to show what the car drives, not the preset's control
        # points (those are a subset of the plan now, so the drawn line is the
        # plan itself).
        self._plan: list = []
        self._plan_stats: dict = {}
        self.spawn_pose: dict | None = None
        self._spawn_request_location = None
        self._spawn_source = None
        self._grp = None
        # What the simulator confirmed about the clock. `_fixed_delta` is the
        # last delta it really ran at, so losing synchronous mode degrades the
        # metrics to "last known delta" instead of killing the loop with a
        # None.
        self._fixed_delta: float | None = None
        self._requested_delta: float | None = None
        self.sync_lost = False
        self.sync_lost_detail: str | None = None
        self.sync_lost_at: float | None = None
        self.sync_reasserts = 0
        self._last_reassert_at = 0.0
        # Settings-swap window (see SYNC_CONFIRM_GRACE_S). ``_reconfiguring`` is
        # true for the whole of start()'s async-then-sync swap; ``_settings_changed_at``
        # is the last time any apply_settings ran, and covers the one-tick race at
        # the window's edge.
        self._reconfiguring = False
        self._settings_changed_at = 0.0
        # Set while destroy() is releasing resources, so a tick/preview worker that
        # is still finishing does not clobber the terminal state with "error".
        self._closing = False
        # On-demand native CARLA RayCast LiDAR sensor (mounted only in LiDAR view).
        self._lidar_sensor = None
        self._lidar_lock = threading.Lock()
        self._lidar_latest: dict = {
            "active": False,
            "channels": 32,
            "range_m": 50.0,
            "total_points": 0,
            "points": [],
        }

    # ------------------------------------------------------------------ #
    # config helpers
    # ------------------------------------------------------------------ #
    @property
    def map_name(self) -> str:
        return self.config["map"]

    def _traffic_counts(self) -> tuple[int, int]:
        traffic = self.config.get("traffic", {})
        preset_id = traffic.get("preset", "light")
        preset = next((p for p in catalog.TRAFFIC_PRESETS if p["id"] == preset_id), None)
        vehicles = traffic.get("vehicles", preset["vehicles"] if preset else 4)
        walkers = traffic.get("walkers", preset["walkers"] if preset else 6)
        return int(vehicles), int(walkers)

    def _resolve_route(self) -> list[dict]:
        """Preset id or explicit list -> validated [(road_id, lane_id, s)]."""
        route = self.config.get("route", {})
        if route.get("source") == "custom":
            wps = route.get("waypoints") or []
            if len(wps) < 2:
                raise SessionError("自定义路线至少需要 2 个路点")
            return wps
        preset_id = route.get("preset_id")
        data = catalog.routes_for(self.map_name)
        if data is None:
            raise SessionError(f"没有 {self.map_name} 的路线预设")
        preset = next((p for p in data.get("presets", []) if p["id"] == preset_id), None)
        if preset is None:
            raise SessionError(f"{self.map_name} 没有预设 {preset_id}")
        return preset["waypoints"]

    # ------------------------------------------------------------------ #
    # CARLA plumbing
    # ------------------------------------------------------------------ #
    def _connect(self):
        if self.client is None:
            # Borrow the process-wide shared client (see _acquire_client): a
            # per-session client that we destroy on release made the next
            # load_world() crash the backend after ~17 cycles.
            self.client = _acquire_client()
            _set_client_timeout(self.client, CLIENT_TIMEOUT_S)
        if self.world is None:
            try:
                self.world = self.client.get_world()
                carla_bridge.record_rpc(True)
            except Exception as exc:  # noqa: BLE001
                carla_bridge.record_rpc(False, exc)
                raise SessionError(
                    f"连接 CARLA 失败（{paths.CARLA_HOST}:{paths.CARLA_PORT}）："
                    f"{exc or '请先启动 CarlaUnreal'}") from exc
        try:
            self.map = self.world.get_map()
        except RuntimeError:
            # A world can genuinely have no OpenDrive at all. The config-screen
            # entry level is an empty host *with* an empty OpenDrive (zero roads,
            # Content/TestPlatform/Maps/OpenDrive/L_TestPlatformEntry.xodr), so it
            # maps fine; this is the fallback for any other mapless level. preview()
            # loads the town before anything needs the map, and
            # _compute_preview_camera already handles None.
            self.map = None

    def _current_world_name(self) -> str:
        """Name of the map the simulator is showing, "" when it has none.

        The entry level's empty OpenDrive yields an empty Map whose name never
        matches the requested town, so preview() goes on and loads it. A world
        that cannot build a Map at all raises ``RuntimeError`` here; that is
        still "no map", not an error.
        """
        try:
            return self.world.get_map().name
        except RuntimeError:
            return ""

    def _set_settings(self, hz: float):
        settings = self.world.get_settings()
        settings.synchronous_mode = True
        delta = 1.0 / max(0.1, hz)
        settings.fixed_delta_seconds = delta
        # Constraints (see PHYSICS_SUBSTEP_S / MAX_SUBSTEPS):
        #   1 <= max_substeps <= 16
        #   fixed_delta_seconds <= max_substep_delta_time * max_substeps
        # Use 10 ms substeps where 16 of them suffice, and grow the substep size
        # (not the count) beyond that, so every allowed rate -- down to 1 Hz --
        # is covered without the engine's "not valid" warnings. The 1.05 margin
        # keeps the product above delta after the engine stores these as 32-bit
        # floats; without it 0.2 s / 16 rounds to just under 0.2.
        substeps = max(1, min(MAX_SUBSTEPS, int(math.ceil(delta / PHYSICS_SUBSTEP_S))))
        substep_dt = (delta / substeps) * 1.05
        while substep_dt * substeps < delta:
            substep_dt *= 1.05
        settings.max_substep_delta_time = substep_dt
        settings.max_substeps = substeps
        self.world.apply_settings(settings)
        self._requested_delta = delta
        self._fixed_delta = delta
        self._settings_changed_at = time.time()

    def _world_step_seconds(self) -> float | None:
        """The *simulated* step the world is stepping at, or None if unknown.

        Read-only and side-effect free (unlike ``_tick_delta``, which records a
        lost synchronous mode): this exists so the export can say what the world
        really advanced per tick instead of assuming the request was honoured.
        ``None`` when there is no world, or when the simulator reports no fixed
        delta (synchronous mode gone).
        """
        world = getattr(self, "world", None)
        if world is None:
            return None
        try:
            delta = world.get_settings().fixed_delta_seconds
        except Exception:  # noqa: BLE001
            return None
        try:
            delta = float(delta)
        except (TypeError, ValueError):
            return None
        return delta if delta > 0.0 else None

    def _tick_delta(self) -> float:
        """Seconds this tick advanced; never ``None``.

        ``world.get_settings().fixed_delta_seconds`` is the delta the world is
        running at, but it is not guaranteed to exist: the simulator drops out of
        synchronous mode on its own (``carla.SyncCueTimeout``, or another client
        applying asynchronous settings) and then reports
        ``fixed_delta_seconds = None``. Doing ``self.sim_time += None`` killed the
        tick loop and turned a lost sync mode into ``state=error``, so the loop
        keeps running on the last delta it actually saw and records the loss.
        """
        delta = None
        try:
            delta = self.world.get_settings().fixed_delta_seconds
        except Exception:  # noqa: BLE001  (a lost world must not kill the loop either)
            delta = None
        if delta is not None and delta > 0.0:
            delta = float(delta)
            self._fixed_delta = delta
            if self.sync_lost:
                self.sync_lost = False
                self.sync_lost_detail = None
                self.events.append({
                    "t": self.sim_time,
                    "kind": "sync_mode_restored",
                    "detail": f"同步模式已恢复，固定步长 {delta:.4f} s",
                })
            return delta

        # Synchronous mode is gone *at this instant*, but it may be our own
        # settings swap: start() runs the world asynchronously so pending spawns
        # complete, then re-applies sync. Inside that window (or the one-tick tail
        # right after it) this is not a real loss -- report nothing and keep
        # stepping on the last known delta. A genuine loss persists past the grace
        # and is recorded below.
        if (self._reconfiguring
                or (time.time() - self._settings_changed_at) < SYNC_CONFIRM_GRACE_S):
            return self._fallback_delta()

        # Synchronous mode is gone: record it once, ask for it back, keep going.
        if not self.sync_lost:
            self.sync_lost = True
            self.sync_lost_at = time.time()
            self.sync_lost_detail = (
                "模拟器不再处于同步模式（fixed_delta_seconds 为空）：仿真继续运行，"
                f"指标按最后已知步长 {self._fallback_delta():.4f} s 计时")
            self.events.append({
                "t": self.sim_time,
                "kind": "sync_mode_lost",
                "detail": self.sync_lost_detail,
            })
            print(f"[session {self.id}] {self.sync_lost_detail}", flush=True)
        self._reassert_sync()
        return self._fallback_delta()

    def _fallback_delta(self) -> float:
        if self._fixed_delta and self._fixed_delta > 0.0:
            return float(self._fixed_delta)
        if self._requested_delta and self._requested_delta > 0.0:
            return float(self._requested_delta)
        return DEFAULT_FIXED_DELTA

    def _reassert_sync(self) -> None:
        """Ask for the intended settings back, at most every 2 s.

        The engine drops synchronous mode when it gives up on a client; a client
        that is alive again (resumed, reconnected) re-applies what it wanted
        instead of silently running free for the rest of the session.
        """
        now = time.time()
        if now - self._last_reassert_at < 2.0:
            return
        self._last_reassert_at = now
        self.sync_reasserts += 1
        try:
            self._set_settings(self._target_hz)
        except Exception:  # noqa: BLE001  (the next tick retries)
            pass

    def _run_async(self) -> None:
        """Spawn requests complete on a server tick; in synchronous mode nobody
        ticks yet, so actor creation must happen while the world runs freely."""
        if self.world is None:
            return
        settings = self.world.get_settings()
        if settings.synchronous_mode:
            settings.synchronous_mode = False
            settings.fixed_delta_seconds = 0.0
            self.world.apply_settings(settings)
            # Intentional async window (spawns complete on a server tick); the
            # tick loop must not read this as a lost sync (see _tick_delta).
            self._settings_changed_at = time.time()

    def _resolve_weather(self, preset, custom):
        """Instance wrapper around the module-level, world-free validator."""
        return _resolve_weather_params(preset, custom)

    def _apply_weather(self):
        weather_cfg = self.config.get("weather", {}) or {}
        preset = weather_cfg.get("preset", "ClearNoon")
        self.world.set_weather(
            self._resolve_weather(preset, weather_cfg.get("custom")))

    def _custom_weather(self, custom):
        """Instance wrapper around the module-level, world-free builder."""
        return _custom_weather_params(custom)

    def _spawn_point_from_waypoint(self, wp):
        carla = _carla()
        transform = wp.transform
        transform.location.z += 0.3
        return transform

    def _driving_waypoint_near(self, waypoint, max_steps: int = 80):
        """Walk along the lane until a real driving lane is found."""
        carla = _carla()
        current = waypoint
        for _ in range(max_steps):
            if current is None:
                break
            if current.lane_type == carla.LaneType.Driving:
                return current
            following = current.next(2.0)
            current = following[0] if following else None
        return waypoint

    @staticmethod
    def _lane_travel_sign(lane_id: int) -> int:
        """+1 when this lane travels along increasing ``s``, -1 when decreasing.

        Right-hand traffic in OpenDRIVE: lanes with a negative id lie right of
        the reference line and travel +s, positive ids lie left and travel -s.
        Verified on the live Town10HD map: road 5 lane -1 at s 2->8 bears 199.7
        deg, which matches its own yaw (-164.4); lane 1 of the same road bears
        the same 199.7 but its yaw is 15.6, i.e. it faces the other way.
        """
        return 1 if lane_id < 0 else -1

    def _waypoint_at(self, road_id: int, lane_id: int, s: float,
                     travel_sign: int | None = None):
        """Resolve a (road, lane, s) tuple onto a *driving* lane.

        ``travel_sign`` (+1/-1) says which way along the road the route goes
        through this point. A concrete lane id is used verbatim when it really is
        a driving lane travelling that way -- the generator already picked one.
        It is *not* trusted blindly: ``-1`` is a legitimate lane here (the right
        lane travelling +s) and it is also the "any driving lane" sentinel older
        preset files still carry, so the direction check is what tells the two
        apart. Anything that fails it -- the sentinel, a non-driving lane, or a
        lane pointing the wrong way -- falls back to a direction-aware probe.
        Returns None when nothing drivable matches, so the caller can decide
        whether that is fatal (start/end) or skippable.

        The old version took the first Driving lane in a fixed probe order and
        fell back to *any* lane, which is how the ``loop`` preset's first
        waypoint resolved to the opposite carriageway (spawn facing backwards)
        and the ``cross`` preset resolved onto ``shoulder``/``sidewalk`` lanes.
        """
        carla = _carla()
        if lane_id not in (None, 0):
            try:
                waypoint = self.map.get_waypoint_xodr(road_id, lane_id, s)
            except Exception:  # noqa: BLE001
                waypoint = None
            if waypoint is not None and waypoint.lane_type == carla.LaneType.Driving:
                if travel_sign is None or self._lane_travel_sign(
                        waypoint.lane_id) == travel_sign:
                    return waypoint

        found = []
        for lane in (1, 2, 3, 4, 5, 6, -1, -2, -3, -4, -5, -6):
            try:
                waypoint = self.map.get_waypoint_xodr(road_id, lane, s)
            except Exception:  # noqa: BLE001
                waypoint = None
            if waypoint is None or waypoint.lane_type != carla.LaneType.Driving:
                continue
            if travel_sign is not None and self._lane_travel_sign(
                    waypoint.lane_id) != travel_sign:
                continue
            found.append(waypoint)
        if found:
            return found[0]
        # No driving lane on the requested side. Rather than hand the car a lane
        # that points the wrong way (the original defect), report "unresolvable"
        # and let the caller skip the point.
        return None

    @staticmethod
    def _spec_travel_sign(specs: list[dict], index: int) -> int | None:
        """Which way a preset travels through ``specs[index]``.

        Taken from the neighbouring waypoint on the same road: a positive delta
        in ``s`` towards that neighbour means the route goes along +s there, and
        the neighbour's own ``s`` has to be subtracted in the right order (an
        entry point is followed by the exit, an exit point follows the entry).
        Without such a neighbour (a road visited only once, one point) the
        direction is unknown and the caller passes None.

        Static because the readiness probe and the full resolution must not be
        able to disagree about the direction: both call this one function.
        """
        if not 0 <= index < len(specs):
            return None
        spec = specs[index]
        road_id = int(spec["road_id"])
        s = float(spec["s"])
        for other, towards_next in (
                (specs[index + 1] if index + 1 < len(specs) else None, True),
                (specs[index - 1] if index else None, False)):
            if other is None or int(other["road_id"]) != road_id:
                continue
            # towards the next waypoint: s grows (or shrinks) as we leave here
            delta = (float(other["s"]) - s) if towards_next else (s - float(other["s"]))
            if abs(delta) > 1e-6:
                return 1 if delta > 0 else -1
        return None

    def _waypoint_spec_travel_sign(self, index: int) -> int | None:
        """Direction for ``self.route_waypoints[index]`` (see ``_spec_travel_sign``)."""
        return self._spec_travel_sign(self.route_waypoints, index)

    def _resolve_waypoint_spec(self, specs: list[dict], index: int):
        """One preset waypoint as a driving-lane ``carla.Waypoint``, or None.

        The single source of truth for "does this preset waypoint resolve":
        ``_wait_for_map_ready()``'s cheap probe calls it with index 0 and the
        full resolution calls it for every index, so the probe can never pass a
        waypoint the full walk then rejects (it used to: the probe only asked
        whether the lane *existed*, not whether it was a driving lane travelling
        the route's way, and waited out the whole readiness timeout on every
        preset whose first lane was a shoulder).
        """
        spec = specs[index]
        return self._waypoint_at(int(spec["road_id"]), int(spec["lane_id"]),
                                 float(spec["s"]),
                                 self._spec_travel_sign(specs, index))

    def _resolve_route_waypoints(self) -> list:
        """Every preset waypoint as a carla.Waypoint on a driving lane, in order."""
        return [self._resolve_waypoint_spec(self.route_waypoints, i)
                for i in range(len(self.route_waypoints))]

    def _lane_types_at(self, road_id: int, s: float) -> list[str]:
        """Distinct lane types the map reports at one ``(road, s)``, for messages.

        Probes the driving and opposite sides of the reference line, so an
        all-waypoints-unresolvable error can say what is actually there
        ("Shoulder/Sidewalk") instead of the misleading silence of a ``None``
        waypoint. Only ever runs on the all-failed path, never in the poll.
        """
        if self.map is None:
            return []
        seen: list[str] = []
        # Lane 0 is the OpenDRIVE reference line, not a lane: asking for it can
        # return a synthetic waypoint whose type prints as "NONE", which would
        # pollute the diagnostic. Probe only real lanes.
        for lane in (1, 2, 3, 4, 5, 6, -1, -2, -3, -4, -5, -6):
            try:
                waypoint = self.map.get_waypoint_xodr(road_id, lane, s)
            except Exception:  # noqa: BLE001
                waypoint = None
            if waypoint is None:
                continue
            name = str(waypoint.lane_type).rsplit(".", 1)[-1]
            if name not in seen:
                seen.append(name)
        return seen

    def _unresolvable_route_error(self, expected: int, ready: bool) -> SessionError:
        """Error for "not one preset waypoint resolved", naming the first failure.

        Old behaviour let this fall through to ``_spawn_ego()``'s generic
        "路线计划为空", which said nothing about *which* preset waypoint or road
        was broken. This one carries the preset id, the failure count, the first
        failing ``road/lane/s`` and the lane types actually present there.
        """
        first = self.route_waypoints[0]
        road_id = int(first["road_id"])
        lane_id = int(first["lane_id"])
        s = float(first["s"])
        types = self._lane_types_at(road_id, s)
        preset_id = (self.config.get("route") or {}).get("preset_id") or "custom"
        type_text = "/".join(types) if types else "NONE"
        map_state = "地图已就绪" if ready else "地图就绪检查超时"
        return SessionError(
            f"路线预设 '{preset_id}' 的 {expected} 个航点全部无法解析："
            f"首个失败 road={road_id} lane={lane_id} s={s!r}"
            f"（该位置没有与该路线方向一致的 Driving 车道，实际车道类型：{type_text}；"
            f"{map_state}）。请重跑 tools/gen_route_presets.py 重新生成该地图的预设。")

    def _map_topology_size(self):
        """Number of segments in the map's topology graph, or None if unreadable."""
        if self.map is None:
            return None
        try:
            return len(self.map.get_topology())
        except Exception:  # noqa: BLE001
            return None

    def _wait_for_map_ready(self):
        """Resolve every preset waypoint, waiting (bounded) for the map to settle.

        The first plan after a fresh ``load_world`` used to race the simulator's
        map build: every ``get_waypoint_xodr()`` returned ``None``, so all 47 hops
        were counted failed, the plan was empty, spawn failed, and only a second
        attempt -- by then the map had settled -- worked. The empty topology also
        makes ``GlobalRoutePlanner``'s graph empty, which would silently turn
        every ``trace_route`` into ``[]``.

        So before planning, wait until the map can answer at all: the topology
        graph is non-empty (its edges are what ``trace_route`` walks) and one
        known preset waypoint resolves. Poll up to ``MAP_READY_TIMEOUT_S``, then
        do one full resolution for the plan. Once the map is ready, any waypoint
        that still fails is a genuine preset problem, not a race, and the log
        reports the resolvable count so the two are never conflated.

        Returns ``(resolved, ready)``; ``resolved`` is what ``_build_plan`` uses,
        so the full resolution runs exactly once.
        """
        expected = len(self.route_waypoints)
        has_first = bool(self.route_waypoints)
        started = time.time()
        attempts = 0
        topology_n = None
        probe_ok = False
        while True:
            attempts += 1
            # Cheap readiness probe: the topology must be non-empty (that is
            # the edge source for trace_route) and the first preset waypoint
            # must resolve *the same way the full walk resolves it* -- driving
            # lane, travel direction included. It is the same call the full
            # resolution makes below, so the two cannot disagree; that is also
            # why it stays cheap: for a preset waypoint it is one
            # get_waypoint_xodr plus a lane-type/direction check.
            topology_n = self._map_topology_size()
            probe_ok = False
            if has_first and self.map is not None:
                try:
                    probe_ok = self._resolve_waypoint_spec(
                        self.route_waypoints, 0) is not None
                except Exception:  # noqa: BLE001
                    probe_ok = False
            if expected == 0 or (bool(topology_n) and probe_ok):
                break
            if time.time() - started >= MAP_READY_TIMEOUT_S:
                break
            time.sleep(MAP_READY_POLL_S)

        # One full resolution, used both for the plan and for the log. If the
        # cheap probe never passed, this is still the honest count to report.
        resolved = self._resolve_route_waypoints()
        resolved_n = sum(1 for w in resolved if w is not None)
        ready = expected == 0 or (bool(topology_n) and probe_ok)
        elapsed = time.time() - started
        detail = (
            f"地图就绪检查：{'通过' if ready else '超时'}，"
            f"等待上限 {MAP_READY_TIMEOUT_S:.0f} s，实际 {elapsed:.2f} s，"
            f"尝试 {attempts} 次，航点 {resolved_n}/{expected} 可解析，"
            f"拓扑 {topology_n if topology_n is not None else '不可用'}")
        self.events.append({
            "t": round(self.sim_time, 2),
            "kind": "map_ready" if ready else "map_ready_timeout",
            "detail": detail,
        })
        print(f"[session {self.id}] {detail}", flush=True)
        if expected and resolved_n == 0 and self.map is not None:
            # Not one waypoint resolved: fail here, naming the preset and the
            # first broken road, instead of later from _spawn_ego() with a
            # message that cannot be acted on. A missing map (connection lost)
            # keeps the old path -- there is no preset waypoint to blame yet.
            raise self._unresolvable_route_error(expected, ready)
        return resolved, ready

    # ------------------------------------------------------------------ #
    # plan building
    # ------------------------------------------------------------------ #
    def _import_agents(self, module: str, name: str):
        """Import a navigation agent module from the CARLA checkout.

        The pip wheel's ``carla`` is a bare extension module (``carla.agents``
        does not exist), and this machine's site-packages has an *unrelated*
        ``agents`` package that imports tensorflow and dies. So the checkout's
        ``PythonAPI/carla`` has to be ahead of site-packages on sys.path *before*
        the first ``agents`` import anywhere in the process -- the path insert
        used to live only in ``_build_agent()``, which is late enough that an
        earlier import could poison ``sys.modules['agents']``.
        """
        import sys  # noqa: PLC0415

        checkout = str(paths.PYTHON_API_CARLA)
        if paths.PYTHON_API_CARLA.is_dir() and sys.path[:1] != [checkout]:
            sys.path.insert(0, checkout)
        import importlib  # noqa: PLC0415

        return getattr(importlib.import_module(module), name)

    def _road_option_enum(self):
        return self._import_agents("agents.navigation.local_planner", "RoadOption")

    def _global_planner(self):
        """A GlobalRoutePlanner over this session's map, built once.

        The map is only handed over after ``_wait_for_map_ready`` has confirmed
        the topology is non-empty, and ``preview()`` drops the cached planner
        whenever it installs a new map, so a graph built from a half-loaded map
        can never be reused.
        """
        if getattr(self, "_grp", None) is None:
            GlobalRoutePlanner = self._import_agents(
                "agents.navigation.global_route_planner", "GlobalRoutePlanner")
            self._grp = GlobalRoutePlanner(self.map, PLAN_SAMPLING_M)
        return self._grp

    def _relocalize(self, waypoint):
        """A location on ``waypoint``'s own lane that ``map.get_waypoint()`` maps back to it.

        ``trace_route`` takes *locations* and localizes them with
        ``map.get_waypoint()``, which returns the nearest lane -- and junction
        connectors overlap in space, so 11 of the 152 Town10HD preset waypoints
        localize onto a different road. The trace then starts or ends somewhere
        else and detours up to 600 m around the block. Walking a little way
        along the intended lane finds a point that localizes correctly.
        """
        for direction in (1, -1):
            current = waypoint
            for _ in range(14):
                snapped = self.map.get_waypoint(current.transform.location)
                if (snapped.road_id == waypoint.road_id
                        and snapped.lane_id == waypoint.lane_id):
                    return current.transform.location
                nxt = (current.next(PLAN_SAMPLING_M) if direction > 0
                       else current.previous(PLAN_SAMPLING_M))
                if not nxt:
                    break
                current = nxt[0]
                if (current.road_id != waypoint.road_id
                        or current.lane_id != waypoint.lane_id):
                    break
        return None

    @staticmethod
    def _walk_same_lane(wp_a, wp_b):
        """Waypoints from ``wp_a`` to ``wp_b`` along one lane, or None.

        Same road, same section, same lane, and ``wp_b`` ahead of ``wp_a`` *in
        that lane's travel direction*: then the lane geometry is the plan, and
        asking trace_route for it would only re-derive (and sometimes
        mis-derive) the same points.
        """
        if (wp_a.road_id != wp_b.road_id or wp_a.lane_id != wp_b.lane_id
                or wp_a.section_id != wp_b.section_id):
            return None
        travel = 1 if wp_a.lane_id < 0 else -1
        if (wp_b.s - wp_a.s) * travel <= 0:
            return None
        out = [wp_a]
        current = wp_a
        for _ in range(4000):
            if current.transform.location.distance(
                    wp_b.transform.location) <= PLAN_SAMPLING_M * 1.5:
                break
            nxt = current.next(PLAN_SAMPLING_M)
            if not nxt:
                return None
            nxt = nxt[0]
            if nxt.road_id != wp_a.road_id or nxt.lane_id != wp_a.lane_id:
                return None
            current = nxt
            out.append(current)
        out.append(wp_b)
        return out

    def _trace_hop(self, wp_a, wp_b):
        """Plan points from ``wp_a`` to ``wp_b`` across a road change."""
        grp = self._global_planner()
        start = self._relocalize(wp_a) or wp_a.transform.location
        end = self._relocalize(wp_b) or wp_b.transform.location
        trace = grp.trace_route(start, end)
        if not trace:
            return None
        # trace_route's own endpoints are the *nearest* waypoints to the
        # locations it was handed, so its head and tail are replaced with the
        # preset waypoints: the plan has to visit them, not something nearby.
        return [wp_a] + [wp for wp, _opt in trace[1:-1]] + [wp_b]

    def _build_plan(self) -> list:
        """The configured route as ``[(carla.Waypoint, RoadOption)]``.

        Built from the preset, not from a destination point: every preset
        waypoint is resolved onto a driving lane travelling the right way, then
        the gaps between consecutive waypoints are filled -- by walking the lane
        when both ends share one, and by ``trace_route`` (which keeps the plan on
        the intended roads) when the road changes. ``set_destination()`` is never
        called: it re-plans from the ego's current position to a single point,
        which is exactly how the preset's intermediate waypoints used to be
        thrown away.
        """
        resolved, map_ready = self._wait_for_map_ready()
        if len(resolved) < 2:
            return []
        raw: list = []
        stats = {"hops": 0, "walked": 0, "traced": 0, "failed": 0,
                 "map_ready": map_ready}
        for wp_a, wp_b in zip(resolved, resolved[1:]):
            if wp_a is None or wp_b is None:
                stats["failed"] += 1
                continue
            stats["hops"] += 1
            walked = self._walk_same_lane(wp_a, wp_b)
            if walked is not None:
                raw.extend(walked)
                stats["walked"] += 1
                continue
            hopped = self._trace_hop(wp_a, wp_b)
            if hopped is None:
                stats["failed"] += 1
                self.events.append({
                    "t": self.sim_time,
                    "kind": "plan_hop_failed",
                    "detail": (f"road {wp_a.road_id}/{wp_a.lane_id} -> "
                               f"{wp_b.road_id}/{wp_b.lane_id} 无法规划，跳过该段"),
                })
                continue
            raw.extend(hopped)
            stats["traced"] += 1

        plan = []
        for waypoint in raw:
            if plan and self._same_plan_point(plan[-1][0], waypoint):
                continue
            plan.append((waypoint, None))

        labelled = self._label_road_options(plan)
        self._plan_stats = {**stats, "points": len(labelled),
                            "length_m": round(self._plan_length(labelled), 1),
                            "unresolved_waypoints": sum(1 for w in resolved if w is None)}
        detail = (f"路线计划：{stats['hops']} 段（沿车道 {stats['walked']}，"
                  f"跨路 {stats['traced']}，失败 {stats['failed']}），"
                  f"{len(labelled)} 点，{self._plan_stats['length_m']} m，"
                  f"预设航点 {len(resolved)} 个")
        self.events.append({"t": self.sim_time, "kind": "route_plan", "detail": detail})
        print(f"[session {self.id}] {detail}", flush=True)
        return labelled

    @staticmethod
    def _same_plan_point(a, b) -> bool:
        return (a.road_id == b.road_id and a.section_id == b.section_id
                and a.lane_id == b.lane_id
                and a.transform.location.distance(b.transform.location) < 0.5)

    @staticmethod
    def _plan_length(plan) -> float:
        return sum(a[0].transform.location.distance(b[0].transform.location)
                   for a, b in zip(plan, plan[1:]))

    @staticmethod
    def _point_along(plan, start: int, metres: float):
        base = plan[start][0].transform.location
        index = start
        while index + 1 < len(plan):
            index += 1
            if plan[index][0].transform.location.distance(base) >= metres:
                break
        return plan[index][0]

    def _label_road_options(self, plan: list) -> list:
        """Attach a RoadOption to every plan point, from the plan's own geometry.

        ``trace_route`` does return labels, but they describe *its* A* route and
        it carries turn state between calls (``_previous_decision``); a plan
        spliced from many hops plus lane walks is not that route, so its labels
        would be wrong exactly where it matters. The turn is therefore measured
        on the plan: the heading change between the point ~10 m behind and the
        point ~10 m ahead, taking the sign of the cross product (CARLA's yaw
        grows towards +Y, so a positive cross product is a left turn). The 35
        degree threshold is the agent library's own
        (``local_planner._compute_connection``), so LANEFOLLOW/LEFT/RIGHT mean
        what BasicAgent and BehaviorAgent already interpret.

        Only points at or next to a junction get LEFT/RIGHT: a lane that merely
        curves is not a turn instruction, and labelling every arc would make
        BehaviorAgent slow down at every bend (``behavior_agent.run_step``
        case 3).
        """
        RoadOption = self._road_option_enum()

        labelled = []
        for i, (waypoint, _unused) in enumerate(plan):
            j = i
            while j > 0 and plan[j][0].transform.location.distance(
                    waypoint.transform.location) < PLAN_TURN_LOOKAHEAD_M:
                j -= 1
            before = plan[j][0]
            after = self._point_along(plan, i, PLAN_TURN_LOOKAHEAD_M)
            v1x = waypoint.transform.location.x - before.transform.location.x
            v1y = waypoint.transform.location.y - before.transform.location.y
            v2x = after.transform.location.x - waypoint.transform.location.x
            v2y = after.transform.location.y - waypoint.transform.location.y
            cross = v1x * v2y - v1y * v2x
            turn = math.degrees(math.atan2(cross, v1x * v2x + v1y * v2y))
            near_junction = (waypoint.is_junction or before.is_junction
                             or after.is_junction)
            if not near_junction or abs(turn) < TURN_THRESHOLD_DEG:
                labelled.append((waypoint, RoadOption.LANEFOLLOW))
            elif turn > 0.0:
                labelled.append((waypoint, RoadOption.LEFT))
            else:
                labelled.append((waypoint, RoadOption.RIGHT))
        return labelled

    def _plan_heading_at_start(self) -> float:
        """Bearing of the plan's first segment, in CARLA yaw degrees.

        The ego has to face *the direction the plan travels*, which is not the
        same as the first waypoint's own lane yaw when the route leaves the road
        immediately (a junction connector, or a waypoint at a road's end): the
        lane's yaw is the road's tangent, the plan's heading is where the car
        will actually go. Before this, the ego was spawned on the lane's yaw of
        a waypoint that had resolved to the opposite carriageway, so it started
        facing backwards and drove 494 m to reach a point 94 m away.
        """
        if len(self._plan) >= 2:
            a = self._plan[0][0].transform.location
            # a few metres in, so a 2 m step does not amplify the noise
            target = a
            for waypoint, _opt in self._plan[1:]:
                target = waypoint.transform.location
                if a.distance(target) >= 4.0:
                    break
            if a.distance(target) > 1e-3:
                return math.degrees(math.atan2(target.y - a.y, target.x - a.x))
        if self._plan:
            return self._plan[0][0].transform.rotation.yaw
        return 0.0

    def _prepare_tm_port(self) -> None:
        """Pick the Traffic Manager port this session will use, once per load.

        Kept separate from :func:`ensure_tm_port` so the free function stays
        testable without a world, and so raising here lands in the caller's
        try/except with ``load_step = "tm_port"`` -- the operator sees
        "tm_port 失败 … 被占用" instead of a bind error surfacing at spawn_ego.

        A re-bind is an *event*, not a silent decision: it goes to the session
        events (so /sessions/current shows it) and to the log.
        """
        report = ensure_tm_port()
        self._tm_port_report = report
        self._tm_port = int(report["port"])
        # The TM for this port is created by this process from here on.
        _note_tm_port_owned(self._tm_port)
        if report.get("rebound"):
            detail = (
                f"TM 端口已改绑：port_rebound: {report['rebound']}"
                f"（原端口被 {report['holder'] or '占用者未知'} 占用）")
            self.events.append({"t": round(self.sim_time, 2), "kind": "tm_port_rebound",
                                "detail": detail})
            print(f"[session {self.id}] {detail}", flush=True)
        elif report.get("holder"):
            detail = (
                f"TM 端口 {report['configured_port']} 曾被占用"
                f"（{report['holder']}），{report['waited_s']:.0f} s 后已释放")
            self.events.append({"t": round(self.sim_time, 2), "kind": "tm_port_waited",
                                "detail": detail})

    def _spawn_ego(self) -> None:
        """Spawn the ego on the plan's first waypoint, facing the plan.

        The pose comes from the plan, not from the nearest map spawn point: the
        car has to start *on* the configured route's first waypoint and pointing
        along its first segment, otherwise the plan's opening metres are driven
        backwards or sideways. The map's spawn points are only a fallback for the
        case where the plan's own start is inside static geometry (kerbs, bridge
        decks, junction furniture) and the actor cannot be created there.
        """
        # Guarantee singleton ego: sweep any existing/stray hero vehicles and
        # wait one tick for UE to clear their collision before spawning.
        self._sweep_world_egos(keep_id=None)

        blueprint_id = self.config["ego"]["blueprint"]
        blueprints = self.world.get_blueprint_library()
        bp = blueprints.find(blueprint_id)
        if bp is None:
            raise SessionError(f"车型不存在：{blueprint_id}")
        ego_custom = self.config.get("ego", {}).get("custom") or {}
        self._apply_ego_blueprint_attrs(bp, ego_custom)

        if not self._plan:
            raise SessionError("路线计划为空：无法确定主车出生位姿")
        start_wp = self._plan[0][0]
        start_loc = start_wp.transform.location
        route_yaw = self._plan_heading_at_start()
        carla = _carla()

        def attempt(location, yaw):
            transform = carla.Transform(
                carla.Location(x=location.x, y=location.y, z=location.z + 0.3),
                carla.Rotation(pitch=0.0, yaw=yaw, roll=0.0))
            actor = self.world.try_spawn_actor(bp, transform)
            return actor, transform

        self.ego = None
        self._spawn_request_location = None
        self._spawn_source = None
        # 1st choice: exactly on the plan's first waypoint, facing its first segment
        self.ego, transform = attempt(start_loc, route_yaw)
        if self.ego is not None:
            self._spawn_request_location = transform.location
            self._spawn_source = "plan_start"
        else:
            # 2nd choice: the nearest map spawn point, still rotated to the plan
            # heading, so the car is clear of geometry but points the right way
            candidates = sorted(self.map.get_spawn_points(),
                                key=lambda sp: sp.location.distance(start_loc))
            aligned = []
            for spawn_point in candidates[:16]:
                yaw_delta = abs((spawn_point.rotation.yaw - route_yaw + 180.0) % 360.0 - 180.0)
                aligned.append((yaw_delta, spawn_point))
            aligned.sort(key=lambda item: (item[0] > 60.0, item[0],
                                           item[1].location.distance(start_loc)))
            for _delta, spawn_point in aligned[:12]:
                self.ego, transform = attempt(spawn_point.location, route_yaw)
                if self.ego is not None:
                    self._spawn_request_location = transform.location
                    self._spawn_source = "map_spawn_point"
                    break
        if self.ego is None:
            raise SessionError("主车生成失败：路线起点与地图出生点都无法生成")

        # set_autopilot takes the TM port and, *even when disabling*, builds the
        # process-wide TM for it (LibCarla Vehicle::SetAutopilot -> TM tm(...)),
        # which is what binds the RPC server. Passing ours means the preflight's
        # verdict is what actually gets used.
        self.ego.set_autopilot(False, self._tm_port)
        self.ego.apply_control(carla.VehicleControl())
        self._capture_ego_bbox()
        self._apply_ego_runtime_custom(ego_custom, apply_physics=False)
        self._pending_ego_physics = bool(ego_custom.get("physics"))

        # Record the pose the simulator really gave us, so the run can prove the
        # spawn faced the route instead of assuming it did. The transform is not
        # readable in the same call that created the actor (it comes back as the
        # default zero pose), so it is captured on the first tick instead --
        # see _capture_spawn_pose().
        self.spawn_pose = {
            "x": None, "y": None, "z": None, "yaw": None,
            "plan_yaw": round(route_yaw, 2),
            "plan_first_waypoint": {
                "road_id": start_wp.road_id,
                "lane_id": start_wp.lane_id,
                "s": round(start_wp.s, 2),
            },
            "source": self._spawn_source,
            "requested_distance_to_plan_start_m": round(
                self._spawn_request_location.distance(start_loc), 2)
            if self._spawn_request_location is not None else None,
            "measured": False,
        }
        self._capture_spawn_pose()

    def _capture_spawn_pose(self) -> None:
        """Fill in the ego's real spawn pose once the simulator reports it.

        ``try_spawn_actor`` returns an actor whose transform is not populated
        yet; reading it immediately yields (0, 0, 0) with yaw 0, which is worse
        than no number at all because it looks like a measurement. Retried on
        every tick until the simulator answers, and left as ``measured: False``
        if it never does.
        """
        if self.ego is None or self.spawn_pose is None or self.spawn_pose.get("measured"):
            return
        try:
            actual = self.ego.get_transform()
        except Exception:  # noqa: BLE001
            return
        if (abs(actual.location.x) < 1e-6 and abs(actual.location.y) < 1e-6
                and abs(actual.rotation.yaw) < 1e-6):
            return  # the simulator has not published the spawn yet
        plan_start = self._plan[0][0].transform.location if self._plan else None
        self.spawn_pose.update({
            "x": round(actual.location.x, 2),
            "y": round(actual.location.y, 2),
            "z": round(actual.location.z, 2),
            "yaw": round(actual.rotation.yaw, 2),
            "distance_to_plan_start_m": (
                round(actual.location.distance(plan_start), 2)
                if plan_start is not None else None),
            "yaw_delta_deg": round(
                (actual.rotation.yaw - self.spawn_pose["plan_yaw"] + 180.0) % 360.0 - 180.0, 2),
            "measured": True,
        })
        detail = (f"主车出生：road {self.spawn_pose['plan_first_waypoint']['road_id']} "
                  f"lane {self.spawn_pose['plan_first_waypoint']['lane_id']} "
                  f"（{self.spawn_pose.get('source')}）"
                  f"yaw {actual.rotation.yaw:.1f}（计划首段 "
                  f"{self.spawn_pose['plan_yaw']:.1f}，偏差 "
                  f"{self.spawn_pose['yaw_delta_deg']:+.1f}°），"
                  f"距计划起点 {self.spawn_pose['distance_to_plan_start_m']} m")
        self.events.append({"t": round(self.sim_time, 2), "kind": "ego_spawn",
                            "detail": detail})
        print(f"[session {self.id}] {detail}", flush=True)

    def _spawn_traffic(self, vehicles: int, autopilot: bool) -> None:
        """Spawn the configured background traffic and record why it did or did not.

        The old version kept a 1.5 km "clear bubble" ahead of the ego; Town10HD
        is ~500 m across (its farthest spawn point is 245 m from the route
        start), so *every* spawn point was skipped and the preset silently
        produced zero cars. The bubble is now 25 m, the cars are picked farthest
        from the ego first and spread at least 25 m apart, and each failed
        attempt is attributed instead of dropped on the floor.
        """
        report = {
            "requested": int(vehicles),
            "spawn_points": 0,
            "blueprints": 0,
            "skipped_clearance": 0,
            "skipped_gap": 0,
            "attempted": 0,
            "spawned": 0,
            "failed": 0,
            "reasons": [],
            "ego_clearance_m": TRAFFIC_EGO_CLEARANCE_M,
            "min_gap_m": TRAFFIC_MIN_GAP_M,
        }
        self._traffic_report = report
        if vehicles <= 0:
            return
        library = self.world.get_blueprint_library()
        candidates = list(library.filter("vehicle.*"))
        blueprints = [bp for bp in candidates
                      if bp.has_attribute("number_of_wheels")
                      and bp.get_attribute("number_of_wheels").as_int() == 4]
        if not blueprints:  # never refuse to spawn over wheels we cannot read
            blueprints = candidates
        report["blueprints"] = len(blueprints)
        if not blueprints:
            report["reasons"].append("no vehicle blueprint in this build")
            self._record_traffic()
            return

        spawn_points = list(self.world.get_map().get_spawn_points())
        report["spawn_points"] = len(spawn_points)
        if not spawn_points:
            report["reasons"].append("map has no spawn points")
            self._record_traffic()
            return

        traffic_cfg = self.config.get("traffic", {})
        try:
            seed = int(traffic_cfg.get("seed") or 0)
        except (TypeError, ValueError):
            seed = 0
        rng = random.Random(seed) if seed else random
        ego_loc = self.ego.get_location() if self.ego is not None else None
        # farthest first: the traffic ends up spread over the map, not queued
        # behind the ego, and everything within the clearance is simply left out
        ordered = sorted(
            spawn_points,
            key=lambda sp: -(sp.location.distance(ego_loc) if ego_loc else 0.0))
        for spawn_point in ordered:
            if len(self.traffic) >= vehicles:
                break
            if ego_loc is not None and spawn_point.location.distance(ego_loc) < TRAFFIC_EGO_CLEARANCE_M:
                report["skipped_clearance"] += 1
                continue
            if any(spawn_point.location.distance(actor.get_location()) < TRAFFIC_MIN_GAP_M
                   for actor in self.traffic):
                report["skipped_gap"] += 1
                continue
            bp = rng.choice(blueprints)
            report["attempted"] += 1
            try:
                # spawn_actor (not try_spawn_actor) so the collision/blueprint
                # reason survives as the exception text instead of a bare None
                actor = self.world.spawn_actor(bp, spawn_point)
            except Exception as exc:  # noqa: BLE001
                report["failed"] += 1
                reason = f"{type(exc).__name__}: {str(exc).splitlines()[0][:140]}"
                if reason not in report["reasons"]:
                    report["reasons"].append(reason)
                continue
            actor.set_autopilot(autopilot, self._tm_port)
            if not autopilot:
                # parked until /start hands it to the Traffic Manager
                actor.apply_control(_carla().VehicleControl())
            self.traffic.append(actor)
            report["spawned"] += 1
        self._record_traffic()

    def _record_traffic(self) -> None:
        """Put the traffic spawn report in the log, the events and the status."""
        report = self._traffic_report
        detail = (f"背景车：请求 {report.get('requested', 0)}，生成 {report.get('spawned', 0)}，"
                  f"候选点 {report.get('spawn_points', 0)}，蓝图 {report.get('blueprints', 0)}，"
                  f"间距跳过 {report.get('skipped_clearance', 0) + report.get('skipped_gap', 0)}，"
                  f"失败 {report.get('failed', 0)}")
        if report.get("reasons"):
            detail += "（" + "; ".join(report["reasons"][:3]) + "）"
        print(f"[session {self.id}] {detail}", flush=True)
        if report.get("requested", 0) > 0 and report.get("spawned", 0) == 0:
            self.events.append({"t": self.sim_time, "kind": "traffic_spawn_failed",
                                "detail": detail})
        else:
            self.events.append({"t": self.sim_time, "kind": "traffic_spawn",
                                "detail": detail})

    def _spawn_walkers(self, walkers: int) -> None:
        if walkers <= 0:
            return
        carla = _carla()
        bp = self.world.get_blueprint_library().filter("walker.pedestrian.*")
        controller_bp = self.world.get_blueprint_library().find("controller.ai.walker")
        if not bp or controller_bp is None:
            return
        spawn_points = []
        for _ in range(walkers):
            loc = self.world.get_random_location_from_navigation()
            if loc is not None:
                spawn_points.append(carla.Transform(loc))
        for transform in spawn_points:
            actor = self.world.try_spawn_actor(random.choice(bp), transform)
            if actor is None:
                continue
            controller = self.world.try_spawn_actor(controller_bp, carla.Transform(), actor)
            if controller is None:
                actor.destroy()
                continue
            controller.start()
            controller.go_to_location(self.world.get_random_location_from_navigation())
            self.walkers.append((actor, controller))

    def _compute_preview_camera(self) -> None:
        """Camera over the route, framed inside the panel's free rectangle.

        Three things changed here from the original whole-map pose, and each was
        a measured defect rather than a preference:

        * **What is framed.** The old pose framed the entire road network
          (``generate_waypoints(8.0)`` bounding box), so a 542 m route inside a
          2028 m map occupied ~5 % of the frame. The route is what the operator
          asked to see ("配置界面选择路线后地图就显示主车将要行驶的路线"), so
          the route's own bounds are used, and the whole network is only the
          fallback for "no route selected yet".
        * **Where on the screen.** The old pose centred the route on the *screen*
          centre, which the configuration layout does not expose: the vehicle
          cards start at y≈392 of 1019 px and are opaque. Round 13 saw the band
          drawn perfectly and completely hidden (x[805..900] y[430..585] versus a
          card from y=392). The panel now reports the rectangle it actually
          leaves free (STestPlatformUI -> POST /route/view_rect) and the route is
          centred in that, with an 8 % margin.
        * **How far.** ``max(60, span*2.2)`` was a constant that happened to fit
          the whole map; it is now solved from the free rectangle (see
          ``_fit_overview_camera``), so the route fills the strip instead of
          being a speck in it, and a route that is wider than tall is not clipped
          by the short axis.

        With no reported rectangle, or no route, the original behaviour is
        reproduced exactly: whole network bounding box, ``max(60, span*2.2)``,
        centred on the screen. A panel that cannot measure is never worse off.

        CARLA's Python API reports metres; the UE camera actor wants centimetres,
        so everything below is converted on the way out.
        """
        if self.map is None:
            self.preview_camera = None
            return

        route_bounds = _bounds_from_xy(getattr(self, "_route_points", None))
        view_rect = _route_view_rect_snapshot()
        viewport = _route_view_rect_viewport_snapshot()

        if route_bounds is not None and view_rect is not None:
            self.preview_camera = _fit_overview_camera(
                route_bounds, view_rect, viewport)
            self._preview_framing = {
                "source": "route",
                "bounds_m": [round(v, 2) for v in route_bounds],
                "view_rect": {k: round(float(v), 4) for k, v in view_rect.items()},
                "viewport_px": ([round(v) for v in viewport] if viewport else None),
                "projection": _project_bounds_to_pixels(
                    route_bounds, self.preview_camera, viewport),
            }
            return

        # ---- pre-existing behaviour: whole network, screen-centred ----------
        # Frame the whole road network, not just the spawn points (those cover a
        # fraction of the map and produced a close-up of the downtown block).
        try:
            samples = self.map.generate_waypoints(8.0)
        except Exception:  # noqa: BLE001
            samples = []
        if samples:
            xs = [w.transform.location.x for w in samples]
            ys = [w.transform.location.y for w in samples]
        else:
            spawn_points = self.map.get_spawn_points()
            if not spawn_points:
                self.preview_camera = None
                self._preview_framing = {"source": "none"}
                return
            xs = [sp.location.x for sp in spawn_points]
            ys = [sp.location.y for sp in spawn_points]
        cx, cy = (min(xs) + max(xs)) / 2.0, (min(ys) + max(ys)) / 2.0
        span = math.hypot(max(xs) - min(xs), max(ys) - min(ys))  # metres
        # FOV 90 => vertical coverage is 2*height: 0.6*span frames the map
        # with a little margin while staying as close as possible
        height_m = max(60.0, span * 2.2)
        self.preview_camera = {
            "x": cx * 100.0,
            "y": cy * 100.0,
            "z": height_m * 100.0,
            "pitch": ROUTE_OVERVIEW_PITCH_DEG,
            "yaw": 0.0,
            "roll": 0.0,
        }
        # The fallback keeps its framing but still reports it: an acceptance that
        # must show "no route -> whole network" needs the reason in the log, not
        # an inference from a height.
        self._preview_framing = {
            "source": "network",
            "no_route": route_bounds is None,
            "no_view_rect": view_rect is None,
            "network_span_m": round(span, 1),
        }

    def _cleanup_actors(self) -> None:
        for actor in self.traffic:
            try:
                actor.destroy()
            except Exception:  # noqa: BLE001
                pass
        self.traffic.clear()
        for walker, controller in self.walkers:
            try:
                controller.stop()
                controller.destroy()
            except Exception:  # noqa: BLE001
                pass
            try:
                walker.destroy()
            except Exception:  # noqa: BLE001
                pass
        self.walkers.clear()
        if self.ego is not None:
            try:
                self.ego.destroy()
            except Exception:  # noqa: BLE001
                pass
            self.ego = None
        self.agent = None

    # ------------------------------------------------------------------ #
    # lifecycle
    # ------------------------------------------------------------------ #
    def _resolve_world_name(self) -> str:
        """The name the simulator itself lists for this map (Town01 -> Town01_Opt).

        ``load_world`` wants a map name the *server* knows, and the server's own
        answer to "which maps do you have" is ``get_available_maps()``: base
        asset names without any ``/Game/`` prefix (``UCarlaStatics::GetAllMapNames``
        returns ``FPaths::GetBaseFilename``, and ``CarlaEpisode::LoadNewEpisode``
        matches it by base filename through ``UCarlaStatics::FindMapPath``).

        This used to fall back to the catalogue id when the list could not be
        read, which is how a naked ``Town01`` reached the engine and came back as
        ``Map 'Town01' not found`` from CarlaServer.cpp:451 after a 30 s wait --
        no asset of that name exists (the map is ``Town01_Opt``). There is no
        fallback any more: an unreadable list or a missing entry raises a
        readable SessionError *before* the engine is asked to load anything.
        """
        try:
            available = [str(name) for name in self.client.get_available_maps()]
            carla_bridge.record_rpc(True)
        except Exception as exc:  # noqa: BLE001
            carla_bridge.record_rpc(False, exc)
            raise SessionError(
                f"读不到模拟器的可用地图列表（{exc}）；确认模拟器仍在运行后重试") from exc
        if not available:
            raise SessionError("模拟器报告没有任何可用地图（get_available_maps 为空）")
        wanted = map_key(self.map_name)
        for candidate in available:
            if map_key(candidate) == wanted:
                return candidate
        shown = ", ".join(sorted(available)[:8])
        more = "…" if len(available) > 8 else ""
        raise SessionError(
            f"地图 {self.map_name} 在当前模拟器中不存在（可用：{shown}{more}）")

    def preview_async(self) -> dict:
        """Start loading in a worker thread and answer at once.

        ``client.load_world`` blocks the simulator for tens of seconds, so keeping
        it off the request thread lets the UI show progress instead of a dead
        button (and lets the user click another map, which supersedes this one).
        """
        if self.state in ("preview", "running"):
            # This request did not start a load, so it must not hold the slot.
            self._release_load_lease()
            return self.status()
        self.state = "preview_loading"
        self.error = None

        def worker() -> None:
            try:
                self.preview()
                if not self._is_current():
                    return
            except Exception:  # noqa: BLE001  (preview() already recorded state)
                pass
            finally:
                # preview() releases too; this covers a crash before it started.
                self._release_load_lease()

        threading.Thread(target=worker, name=f"preview-{self.id}", daemon=True).start()
        return self.status()

    # ------------------------------------------------------------------ #
    # world-load slot (D1)
    # ------------------------------------------------------------------ #
    def adopt_load_lease(self, lease) -> None:
        """Take ownership of the slot reserved by the request that created us."""
        self._release_load_lease()
        self._load_lease = lease

    def _release_load_lease(self) -> None:
        lease = getattr(self, "_load_lease", None)
        if lease is None:
            return
        self._load_lease = None
        world_load_gate.release(lease)

    def _is_current(self) -> bool:
        from . import session_runner as runner  # noqa: PLC0415

        return runner.manager.current() is self

    def preview(self) -> dict:
        """Load the world for the selected map and park everything (no loading later)."""
        if self.state not in ("created", "stopped", "finished", "error", "preview_loading"):
            self._release_load_lease()
            return self.status()
        # A preview reached directly (POST /sessions/{id}/preview) has to claim
        # the world-load slot itself; the /sessions/preview_map path already
        # reserved it before it destroyed the previous session.
        if getattr(self, "_load_lease", None) is None:
            lease = world_load_gate.reserve(self.map_name, f"session {self.id}")
            if lease is None:
                raise SessionError(world_load_gate.busy_message(self.map_name))
            self._load_lease = lease
        self.state = "preview_loading"
        self.error = None
        self._closing = False
        self._reconfiguring = False
        # Which step of the load we are in, and when the load began. Both end up
        # in `last_error` when a step raises: "the load failed" is useless to the
        # operator, "load_world 超时, 已等 41.5 s（上限 120 s）" says what to do.
        load_step = "resolve_route"
        load_started = time.monotonic()
        load_timeout_s = map_load_timeout_s()

        def enter(name: str) -> None:
            nonlocal load_step
            load_step = name

        try:
            self.route_waypoints = self._resolve_route()
            enter("connect")
            self._connect()
            carla = _carla()
            # One timeout for the whole load *and settle* window (see
            # MAP_LOAD_TIMEOUT_S): the simulator is still finishing the episode
            # long after load_world returns, so a flat 30 s made the follow-up
            # calls (lights, Traffic Manager, apply_settings, spawn batch) expire
            # and turned a slow-but-fine load into state=error.
            _set_client_timeout(self.client, load_timeout_s)
            enter("read_world_name")
            raw_name = self._current_world_name()
            # e.g. "Carla/Maps/Town10HD_Opt" -> "town10hd"; the entry level's
            # empty map name never matches, so the town is loaded.
            current = map_key(raw_name)
            if current != map_key(self.map_name):
                enter("resolve_world_name")
                world_name = self._resolve_world_name()
                enter("load_world")
                try:
                    self.world = self.client.load_world(world_name)
                    carla_bridge.record_rpc(True)
                except Exception as exc:  # noqa: BLE001
                    carla_bridge.record_rpc(False, exc)
                    raise
                self.map = self.world.get_map()
            else:
                enter("get_world")
                try:
                    self.world = self.client.get_world()
                    carla_bridge.record_rpc(True)
                except Exception as exc:  # noqa: BLE001
                    carla_bridge.record_rpc(False, exc)
                    raise
                self.map = self.world.get_map()

            # A GlobalRoutePlanner is built from one map's topology; a new world
            # means a new map, so a cached planner must never survive it.
            self._grp = None
            enter("apply_settings")
            self._run_async()
            # reset before spawning, so the spawn/traffic reports survive
            self.tick = 0
            self.sim_time = 0.0
            self.travelled_m = 0.0
            self.metrics = []
            self.events = []
            enter("apply_weather")
            self._apply_weather()
            # The plan comes first: the ego is spawned on its first waypoint
            # facing its first segment, and the overlay paints it.
            enter("build_plan")
            self._plan = self._build_plan()
            # What /plan.json falls back to once the session is torn down, so the
            # route hint still has geometry to draw on the configuration screen.
            self._plan_snapshot = list(self._plan)
            self._cache_route_points()
            enter("tm_port")
            # Before the first Traffic Manager call, not after it fails. The TM
            # RPC server is created in this process on a fixed port; when
            # someone else holds it, LibCarla retries 20x and throws, and the
            # error surfaces from spawn_ego looking like a timeout (round 13:
            # 57.5 s then "bind error", 2 of 4 loads). Checked here so the
            # session fails (or re-binds) in milliseconds instead.
            self._prepare_tm_port()
            enter("spawn_ego")
            self._spawn_ego()
            enter("spawn_traffic")
            vehicles, _walkers = self._traffic_counts()
            self._spawn_traffic(vehicles, autopilot=False)
            # Async-by-default preview: keep the world in asynchronous mode so UE
            # renders freely without waiting on Python RPC ticks. Synchronous mode
            # and the tick loop are enabled only when start() begins an active run.
            enter("preview_settings")
            self._run_async()
            self._fixed_delta = None
            self._requested_delta = None
            self.sync_lost = False
            self.sync_lost_detail = None
            self._capture_spawn_pose()
            self._refresh_preview_ego_pose()
            if getattr(self, "_pending_ego_physics", False) and self.ego is not None:
                self._apply_ego_runtime_custom(
                    self.config.get("ego", {}).get("custom") or {},
                    apply_physics=True,
                    include_preview_steer=True)
            enter("preview_camera")
            self._compute_preview_camera()
            self._log_preview_framing()
            self._stalled_ticks = 0
            self._stall_reported = False
            self._arrived_reported = False
            self._arrived_at_sim = None
            self._auto_stop_started = False
            self._torn_down = False
            self.stop_reason = None
            self._destination = None
            self._route_draw_error = None
            self._route_clear_pending = False
            self._stop_evt.clear()
            self._target_hz = 0.0
            self._reset_tick_pace()
            self.preview_degraded = False
            self._preview_overruns = 0
            carla_bridge.clear_tick_watch(self.id)
            self.state = "preview"
            # The load window ends here: the tick loop goes back to the steady
            # 30 s so a dead simulator is still noticed quickly. The world is up
            # and the episode is settled, which is what the long window was for.
            _set_client_timeout(self.client, CLIENT_TIMEOUT_S)
            self._load_timing = {
                "step": "done",
                "elapsed_s": round(time.monotonic() - load_started, 2),
                "timeout_s": load_timeout_s,
            }
        except Exception as exc:  # noqa: BLE001
            # A destroy() that raced this load has already chosen the terminal
            # state and dropped the client; do not turn that into "error".
            if not self._closing:
                self.state = "error"
                self.error = str(exc)
                # Which step, how long it had been running, and what the ceiling
                # was: a bare CARLA "time-out of 30000ms" cannot be told apart
                # from a broken backend, and the round-2 acceptance spent a
                # paragraph on exactly that ambiguity.
                elapsed = time.monotonic() - load_started
                self.last_error = (
                    f"{load_step} 失败，已耗时 {elapsed:.1f} s"
                    f"（map_load_timeout_s={load_timeout_s:g}）：{exc}"
                )
                self.last_error_traceback = traceback.format_exc()
                self._load_timing = {
                    "step": load_step,
                    "elapsed_s": round(elapsed, 2),
                    "timeout_s": load_timeout_s,
                }
            raise SessionError(str(exc)) from exc
        finally:
            # Whatever the outcome, the world-load slot is free again: a load
            # that raised must not lock every later preview out (D1). A failed
            # load also leaves the client on the long window otherwise, which
            # would make the next tick call wait 120 s before reporting.
            if self.client is not None:
                _set_client_timeout(self.client, CLIENT_TIMEOUT_S)
            self._release_load_lease()
        return self.status()

    def plan_polyline(self) -> list[dict]:
        """The plan as plain data, so a checker can measure against it.

        Falls back to the snapshot taken at teardown so the route hint still has
        geometry once the run is over (the configuration screen draws it too).
        """
        # The live plan while the session owns it, else the snapshot taken at
        # teardown, else nothing. Exposed instead of the agent's live queue
        # because the queue is consumed as the car drives; this is the whole
        # route the run committed to.
        plan = self._plan if self._plan else getattr(self, "_plan_snapshot", [])
        return [
            {
                "x": round(waypoint.transform.location.x, 2),
                "y": round(waypoint.transform.location.y, 2),
                "z": round(waypoint.transform.location.z, 2),
                "yaw": round(waypoint.transform.rotation.yaw, 2),
                "road_id": waypoint.road_id,
                "section_id": waypoint.section_id,
                "lane_id": waypoint.lane_id,
                "s": round(waypoint.s, 2),
                "lane_type": str(waypoint.lane_type),
                "is_junction": bool(waypoint.is_junction),
                "option": str(option),
            }
            for waypoint, option in plan
        ]

    def _cache_route_points(self) -> None:
        """Cache the polyline the overlay paints: the plan the agent follows.

        The overlay used to paint the preset's control points -- 18 vertices for
        a 498 m preset -- and the car, planning on its own, drove somewhere else
        (20 % of the drive was within 3 m of the line). It now paints the plan,
        so what is drawn and what is driven are the same points.

        Only ever the selected plan: there is one ``_plan`` per session, rebuilt
        from the one selected preset, and the tick loop draws this list and
        nothing else, so switching presets replaces the line instead of adding a
        second one. The points are lifted by ``ROUTE_LIFT_M`` for drawing only
        (see the constants above); the plan itself keeps the road-surface z, so
        the ego still follows the lane and not a line floating above it.
        """
        carla = _carla()
        self._route_points = [
            carla.Location(
                x=waypoint.transform.location.x,
                y=waypoint.transform.location.y,
                z=waypoint.transform.location.z + ROUTE_LIFT_M,
            )
            for waypoint, _opt in self._plan
        ]
        # Per-segment lane width, same index order as `_route_points` (segment i
        # runs from point i to point i+1, so `_route_lane_widths[i]` describes
        # the lane that segment sits on). Kept beside the points rather than on
        # them: the drawing loop only needs Locations, and the width config may
        # be "lane_ratio", where the lane width is what the thickness is made of.
        # Non-positive or missing values become None, which the width function
        # reads as "use the session average, else CARLA's default".
        lanes = []
        for waypoint, _opt in self._plan:
            width = getattr(waypoint, "lane_width", None)
            try:
                width = float(width)
            except (TypeError, ValueError):
                width = None
            lanes.append(width if width is not None and width > 0.0 else None)
        self._route_lane_widths = lanes
        valid = [w for w in lanes if w is not None]
        self._route_lane_width_avg = (sum(valid) / len(valid)) if valid else None
        self._route_color = carla.Color(
            *_route_colour_rgb(_route_width_snapshot().get("color")))
        # Rebuilt from the live plan: these points are the *current* route again,
        # not the leftovers of a finished run (see _release_carla).
        self._route_from_last_run = False

    def _route_camera_position(self):
        """The view position in metres, for the overlay's width calculation.

        Returns ``(location, assumed)`` and never ``None``: a width must always
        be computable. The pose comes from the same values the panel applies --
        ``preview_camera`` while the panel owns the view, ``follow_camera()``
        while the run is in a follow state, both in centimetres -- so it is the
        distance the real camera uses. If that pose is missing or unreadable
        (``preview_camera`` is None before the map is framed), fall back to an
        explicit assumed height above the route's centroid instead of returning
        None. The old code returned None here and the caller then drew every
        segment at the metre-scale 8.5 m fallback -- the "far and near both a
        thick slab" the operator reported. ``assumed`` is True on that path so
        callers can surface it.
        """
        follow = self._route_view_is_follow()
        default_h = (ROUTE_DEFAULT_FOLLOW_HEIGHT_M if follow
                     else ROUTE_DEFAULT_OVERVIEW_HEIGHT_M)
        try:
            pose = self.follow_camera() if follow else self.preview_camera
            if pose:
                return _carla().Location(
                    x=pose["x"] / 100.0,
                    y=pose["y"] / 100.0,
                    z=pose["z"] / 100.0), False
        except Exception:  # noqa: BLE001  (a width hint must never break the loop)
            pass
        # Assumed pose: straight above the route's centroid at the default
        # height, so the distance to a top-down segment is ~the height.
        cx = cy = 0.0
        points = getattr(self, "_route_points", None) or []
        if points:
            cx = sum(p.x for p in points) / len(points)
            cy = sum(p.y for p in points) / len(points)
        return _carla().Location(x=cx, y=cy, z=default_h), True

    def _route_view_is_follow(self) -> bool:
        """True while the panel is rendering the chase camera.

        The panel keys its camera off the polled state the same way
        (TestPlatformModule::HandleSessionState: bInRun = running || stopping),
        so this is the same reliable discriminator -- not a distance guess.
        """
        return getattr(self, "state", None) in _FOLLOW_STATES

    def request_route_redraw(self) -> None:
        """Ask the tick loop to flush and repaint the route on its next tick.

        Called from an HTTP thread after the width config changed, so a new
        width shows up on the *next* tick instead of waiting for
        ``ROUTE_DRAW_EVERY_S`` (up to a second, and the old lines would linger
        next to the new ones until their lifetime ran out). The loop owns the
        simulator connection; this only raises the flag and returns.
        """
        self._route_redraw_pending = True

    def request_preview_reframe(self) -> None:
        """Re-frame the overview from the new view rect.

        ``POST /route/view_rect`` arrives on an HTTP thread. Two cases:

        * a session with a live **tick loop** (``preview``) owns the pose, so the
          flag is raised and the loop recomputes on its next tick -- doing it here
          would race the loop's own writes;
        * a session with **no loop** (``stopped``/``error``/``created``) has no
          tick to raise the flag for, and that is exactly the state the panel
          returns to when a run ends -- where the restore of the config strip was
          being stored and then never applied, leaving the overview framed for the
          whole screen (the cards covered the route again). For those, compute it
          now: nothing else is writing the pose.

        ``_compute_preview_camera`` is pure given ``self.map`` and
        ``_route_points`` (no simulator call), so running it here is cheap and
        cannot block on CARLA.
        """
        self._preview_reframe_pending = True
        if getattr(self, "state", None) in _LIVE_STATES_WITH_TICK:
            return
        self._reframe_preview_if_asked()

    def _reframe_preview_if_asked(self) -> None:
        """Consume ``_preview_reframe_pending``: recompute the overview pose.

        Cheap (one bounds scan plus a closed-form solve), and only ever runs when
        the panel actually reported a new rect. The pose only exists while the
        panel owns the view: during a run the camera is the chase rig's, and
        overwriting ``preview_camera`` is still correct (it is what the module
        snaps back to when the run ends).
        """
        if not getattr(self, "_preview_reframe_pending", False):
            return
        self._preview_reframe_pending = False
        if self.map is None:
            return
        try:
            self._compute_preview_camera()
        except Exception as exc:  # noqa: BLE001  (a camera hint must never stop the loop)
            self._preview_framing = {"source": "error", "error": str(exc)}
        self._log_preview_framing()

    def _log_preview_framing(self) -> None:
        """One line per framing decision, with the numbers a capture is checked against.

        The acceptance for "the route is visible on the config screen" is a
        screenshot, so the log has to say where the route *should* be: without
        this line, judging a capture means re-deriving the projection from a
        camera pose by hand (which is exactly how round 13 got the axes
        backwards and concluded "hidden", and how the same mistake made a
        correct render look like a 2.5x width error).
        """
        framing = getattr(self, "_preview_framing", None) or {}
        camera = self.preview_camera
        if camera is None:
            print(f"[session {self.id}] overview framing: none (no map)", flush=True)
            return
        source = framing.get("source", "?")
        if source == "route":
            proj = framing.get("projection") or {}
            rect = framing.get("view_rect") or {}
            vw = proj.get("viewport_w", 0.0)
            vh = proj.get("viewport_h", 0.0)
            print(
                f"[session {self.id}] overview framing: route bounds "
                f"x[{framing['bounds_m'][0]:.1f}..{framing['bounds_m'][2]:.1f}] "
                f"y[{framing['bounds_m'][1]:.1f}..{framing['bounds_m'][3]:.1f}] m "
                f"-> camera ({camera['x'] / 100.0:.1f}, {camera['y'] / 100.0:.1f}) "
                f"h {camera['z'] / 100.0:.1f} m | free rect "
                f"x{rect.get('x', 0):.3f} y{rect.get('y', 0):.3f} "
                f"w{rect.get('w', 0):.3f} h{rect.get('h', 0):.3f} "
                f"= px x[{rect.get('x', 0) * vw:.0f}..{(rect.get('x', 0) + rect.get('w', 0)) * vw:.0f}] "
                f"y[{rect.get('y', 0) * vh:.0f}..{(rect.get('y', 0) + rect.get('h', 0)) * vh:.0f}] "
                f"of {vw:.0f}x{vh:.0f} | route projects to "
                f"x[{proj.get('x0', 0):.0f}..{proj.get('x1', 0):.0f}] "
                f"y[{proj.get('y0', 0):.0f}..{proj.get('y1', 0):.0f}] "
                f"({proj.get('width_px', 0):.0f}x{proj.get('height_px', 0):.0f} px)",
                flush=True)
        else:
            reason = ("no route selected" if framing.get("no_route")
                      else "panel reported no free rect" if framing.get("no_view_rect")
                      else "fallback")
            print(
                f"[session {self.id}] overview framing: whole road network "
                f"({framing.get('network_span_m', 0):.1f} m span) at "
                f"({camera['x'] / 100.0:.1f}, {camera['y'] / 100.0:.1f}) "
                f"h {camera['z'] / 100.0:.1f} m -- {reason}",
                flush=True)

    def _route_thickness(self, camera=None, begin=None, end=None,
                         *, follow: bool | None = None,
                         lane_width: float | None = None) -> float:
        """World-space thickness that projects to a constant width on screen.

        The apparent width is ``ROUTE_FOCAL_PX * thickness / distance``, so a
        constant apparent width needs ``thickness = P * distance / ROUTE_FOCAL_PX``
        with ``P`` the per-view screen target (``ROUTE_LINE_PIXELS`` in the chase
        view, ``ROUTE_OVERVIEW_LINE_PIXELS`` from the map overview -- see the
        constants for why they differ). Recomputed per segment because a long
        route's two ends can differ by hundreds of metres from the camera.

        ``camera`` is a Location in metres; ``begin``/``end`` are the segment's
        endpoints. With no camera (or no segment) the assumed view height is used
        -- still a screen-scaled width, never the old 8.5 m constant. ``follow``
        defaults to the live view state; tests may pass it to pin the branch
        without a full Session.

        The formula itself lives in the module-level ``_route_thickness_for`` so
        the HTTP API's `derived` block and this loop cannot drift apart. The
        live config is read per call (a copy under the lock), which is what lets
        /route/width change the width of an already-drawn route; under the
        default config this is exactly the old expression.
        """
        if follow is None:
            follow = self._route_view_is_follow()
        if camera is not None and begin is not None and end is not None:
            dx = (begin.x + end.x) * 0.5 - camera.x
            dy = (begin.y + end.y) * 0.5 - camera.y
            dz = (begin.z + end.z) * 0.5 - camera.z
            distance = math.sqrt(dx * dx + dy * dy + dz * dz)
        else:
            distance = (ROUTE_DEFAULT_FOLLOW_HEIGHT_M if follow
                        else ROUTE_DEFAULT_OVERVIEW_HEIGHT_M)
        if lane_width is None:
            # The segment carried no lane width; the session's plan average is
            # the best stand-in, and the pure function falls back to CARLA's
            # default when even that is absent.
            lane_width = getattr(self, "_route_lane_width_avg", None)
        return _route_thickness_for(distance, follow=follow,
                                    lane_width_m=lane_width,
                                    config=_route_width_snapshot())

    def set_algorithm(self, algo_id: str | None, params: dict | None) -> dict:
        """Replace the algorithm and its parameter block on a live session.

        Only legal before the run starts: once ``self.agent`` exists the
        parameters have already been handed to it, and silently accepting a new
        set would make /sessions/current claim values the car is not driving by.
        """
        if self.state in ("running", "preview_loading"):
            raise SessionError(f"当前状态 {self.state} 不能改算法参数，请先停止")
        algo = self.config.setdefault("algorithm", {})
        if algo_id:
            algo["id"] = str(algo_id)
        if params is not None:
            # Stored verbatim: this module does not decide which keys exist, the
            # algorithm's schema does (see catalog.ALGORITHMS).
            algo["params"] = dict(params)
        return self.status()

    EGO_ROLE_NAME = "hero"

    def _sweep_world_egos(self, keep_id: int | None = None) -> int:
        """Destroy all ego ('hero') vehicles except ``keep_id`` to enforce singleton ego.

        In async mode UE defers actor destruction to the next game tick, so when
        at least one actor is destroyed we wait one tick before callers spawn a
        replacement at the same coordinates (preventing overlap/fallback spawns).
        """
        destroyed_ids: set[int] = set()
        if self.ego is not None:
            ego_id = getattr(self.ego, "id", None)
            if keep_id is None or ego_id != keep_id:
                try:
                    self.ego.destroy()
                    if ego_id is not None:
                        destroyed_ids.add(int(ego_id))
                    else:
                        destroyed_ids.add(-1)
                except Exception:  # noqa: BLE001
                    pass
                self.ego = None
        if self.world is not None:
            get_actors = getattr(self.world, "get_actors", None)
            if callable(get_actors):
                try:
                    actors = get_actors()
                    vehicles = actors.filter("vehicle.*") if hasattr(actors, "filter") else actors
                    for actor in list(vehicles or []):
                        aid = getattr(actor, "id", None)
                        if keep_id is not None and aid == keep_id:
                            continue
                        if aid is not None and int(aid) in destroyed_ids:
                            continue
                        attrs = getattr(actor, "attributes", None) or {}
                        if attrs.get("role_name") == self.EGO_ROLE_NAME:
                            try:
                                actor.destroy()
                                destroyed_ids.add(int(aid) if aid is not None else -2)
                            except Exception:  # noqa: BLE001
                                pass
                except Exception:  # noqa: BLE001
                    pass
        if destroyed_ids and self.world is not None:
            wait_fn = getattr(self.world, "wait_for_tick", None)
            if callable(wait_fn):
                try:
                    wait_fn(1.0)
                except Exception:  # noqa: BLE001
                    pass
        return len(destroyed_ids)

    def _relocate_ego_to_plan_start(self) -> bool:
        """Teleport the existing singleton ego to the current plan's start pose.

        Never destroys or respawns the actor: actor.id, role_name, paint,
        lights, and physics stay intact while the vehicle moves cleanly onto
        the newly selected route's first waypoint.
        """
        if self.world is None or not self._plan:
            return False
        if self.ego is None:
            return False
        try:
            start_wp = self._plan[0][0]
            start_loc = start_wp.transform.location
            route_yaw = self._plan_heading_at_start()
            carla = _carla()
            target_tf = carla.Transform(
                carla.Location(x=start_loc.x, y=start_loc.y, z=start_loc.z + 0.3),
                carla.Rotation(pitch=0.0, yaw=route_yaw, roll=0.0))
            ego_id = getattr(self.ego, "id", None)
            self._sweep_world_egos(keep_id=ego_id)
            set_tf = getattr(self.ego, "set_transform", None)
            if not callable(set_tf):
                return False
            set_tf(target_tf)
            zero_vec = carla.Vector3D(x=0.0, y=0.0, z=0.0)
            for fn_name in ("set_target_velocity", "set_target_angular_velocity"):
                fn = getattr(self.ego, fn_name, None)
                if callable(fn):
                    try:
                        fn(zero_vec)
                    except Exception:  # noqa: BLE001
                        pass
            try:
                self.ego.apply_control(carla.VehicleControl())
            except Exception:  # noqa: BLE001
                pass
            wait_fn = getattr(self.world, "wait_for_tick", None)
            if callable(wait_fn):
                try:
                    wait_fn(0.5)
                except Exception:  # noqa: BLE001
                    pass
            self._spawn_request_location = target_tf.location
            self._spawn_source = "plan_start"
            self.spawn_pose = {
                "x": round(float(target_tf.location.x), 3),
                "y": round(float(target_tf.location.y), 3),
                "z": round(float(target_tf.location.z), 3),
                "yaw": round(float(route_yaw), 2),
                "plan_yaw": round(route_yaw, 2),
                "plan_first_waypoint": {
                    "road_id": start_wp.road_id,
                    "lane_id": start_wp.lane_id,
                    "s": round(start_wp.s, 2),
                },
                "source": "plan_start",
                "requested_distance_to_plan_start_m": 0.0,
                "measured": True,
            }
            self._refresh_preview_ego_pose()
            return True
        except Exception:  # noqa: BLE001
            return False

    @staticmethod
    def _apply_ego_blueprint_attrs(bp, custom: dict) -> None:
        """Apply fixed hero role_name, paint color, and variation attributes before spawn."""
        attrs = (custom or {}).get("attributes") or {}
        role_name = str(attrs.get("role_name") or Session.EGO_ROLE_NAME)
        if bp.has_attribute("role_name"):
            try:
                bp.set_attribute("role_name", role_name)
            except Exception:  # noqa: BLE001
                pass
        if not custom:
            return
        color = custom.get("color")
        if color and bp.has_attribute("color"):
            try:
                bp.set_attribute("color", str(color))
            except Exception:  # noqa: BLE001
                pass
        for key in ("sticky_control", "terramechanics",
                    "ros2_ackermann_control", "ros2_autoware_control"):
            if key not in attrs or not bp.has_attribute(key):
                continue
            val = attrs[key]
            try:
                if isinstance(val, bool):
                    bp.set_attribute(key, "true" if val else "false")
                else:
                    bp.set_attribute(key, str(val))
            except Exception:  # noqa: BLE001
                pass

    def _apply_ego_runtime_custom(self, custom: dict,
                                  apply_physics: bool = True,
                                  include_preview_steer: bool = True) -> None:
        """Apply live visual & physics overrides onto self.ego."""
        if self.ego is None or not custom:
            return
        carla = _carla()

        # 1) VehicleLightState bitmask
        if "lights" in custom:
            lights = custom.get("lights") or []
            mask = int(carla.VehicleLightState.NONE)
            for name in lights:
                flag = getattr(carla.VehicleLightState, str(name), None)
                if flag is not None:
                    mask |= int(flag)
            try:
                self.ego.set_light_state(carla.VehicleLightState(mask))
            except Exception:  # noqa: BLE001
                pass

        # 2) Doors (only when explicitly specified)
        if "doors" in custom:
            want_open = {str(d) for d in (custom.get("doors") or [])}
            for door_name in ("FL", "FR", "RL", "RR"):
                door_enum = getattr(carla.VehicleDoor, door_name, None)
                if door_enum is None:
                    continue
                try:
                    if door_name in want_open:
                        self.ego.open_door(door_enum)
                    else:
                        self.ego.close_door(door_enum)
                except Exception:  # noqa: BLE001
                    pass

        # 3) Preview front-wheel steering showcase (only in preview mode)
        if include_preview_steer and "preview_steer_deg" in custom:
            steer_deg = float(custom.get("preview_steer_deg", 0.0))
            try:
                if abs(steer_deg) > 0.25:
                    self.ego.set_wheel_animation_override(True)
                    self.ego.set_wheel_steer_direction(
                        carla.VehicleWheelLocation.FL_Wheel, steer_deg)
                    self.ego.set_wheel_steer_direction(
                        carla.VehicleWheelLocation.FR_Wheel, steer_deg)
                else:
                    self.ego.set_wheel_steer_direction(
                        carla.VehicleWheelLocation.FL_Wheel, 0.0)
                    self.ego.set_wheel_steer_direction(
                        carla.VehicleWheelLocation.FR_Wheel, 0.0)
                    self.ego.set_wheel_animation_override(False)
            except Exception:  # noqa: BLE001
                pass

        # 4) Ackermann controller PID settings
        ack = custom.get("ackermann")
        if isinstance(ack, dict) and ack:
            try:
                cur = self.ego.get_ackermann_controller_settings()
                for k in ("speed_kp", "speed_ki", "speed_kd",
                          "accel_kp", "accel_ki", "accel_kd"):
                    if k in ack:
                        setattr(cur, k, float(ack[k]))
                self.ego.apply_ackermann_controller_settings(cur)
            except Exception:  # noqa: BLE001
                pass

        # 5) Chaos VehiclePhysicsControl + verified WheelPhysicsControl fields
        phys = custom.get("physics")
        if apply_physics and isinstance(phys, dict) and phys:
            try:
                pc = self.ego.get_physics_control()
                scalar_floats = (
                    "mass", "drag_coefficient", "downforce_coefficient",
                    "max_torque", "max_rpm", "front_rear_split",
                    "final_ratio", "gear_change_time",
                )
                for k in scalar_floats:
                    if k in phys and hasattr(pc, k):
                        setattr(pc, k, float(phys[k]))
                if "differential_type" in phys and hasattr(pc, "differential_type"):
                    pc.differential_type = int(phys["differential_type"])
                if "use_automatic_gears" in phys and hasattr(pc, "use_automatic_gears"):
                    pc.use_automatic_gears = bool(phys["use_automatic_gears"])
                if "use_sweep_wheel_collision" in phys and hasattr(pc, "use_sweep_wheel_collision"):
                    pc.use_sweep_wheel_collision = bool(phys["use_sweep_wheel_collision"])
                if ("center_of_mass_x" in phys or "center_of_mass_z" in phys) and hasattr(pc, "center_of_mass"):
                    com = pc.center_of_mass
                    cx = float(phys.get("center_of_mass_x", com.x))
                    cz = float(phys.get("center_of_mass_z", com.z))
                    pc.center_of_mass = carla.Vector3D(x=cx, y=com.y, z=cz)

                # Per-wheel overrides (only the verified UE 5.8 Chaos fields)
                wheels = list(pc.wheels)
                if wheels:
                    for idx, w in enumerate(wheels):
                        if "friction_multiplier" in phys and hasattr(w, "friction_force_multiplier"):
                            w.friction_force_multiplier = float(phys["friction_multiplier"])
                        if "max_steer_angle" in phys and hasattr(w, "max_steer_angle"):
                            # Apply steering angle to front wheels (indices 0, 1) or steering-enabled wheels
                            if getattr(w, "affected_by_steering", idx < 2):
                                w.max_steer_angle = float(phys["max_steer_angle"])
                        if "max_brake_torque" in phys and hasattr(w, "max_brake_torque"):
                            w.max_brake_torque = float(phys["max_brake_torque"])
                        if "abs_enabled" in phys and hasattr(w, "abs_enabled"):
                            w.abs_enabled = bool(phys["abs_enabled"])
                        if "traction_control_enabled" in phys and hasattr(w, "traction_control_enabled"):
                            w.traction_control_enabled = bool(phys["traction_control_enabled"])
                    pc.wheels = wheels
                self.ego.apply_physics_control(pc)
                self._pending_ego_physics = False
            except Exception:  # noqa: BLE001
                pass

    def _release_preview_wheel_override(self) -> None:
        """Hand wheel animation back to Chaos physics before driving starts."""
        if self.ego is None:
            return
        try:
            self.ego.set_wheel_animation_override(False)
        except Exception:  # noqa: BLE001
            pass

    def set_ego(self, blueprint: str | None = None, custom: dict | None = None) -> dict:
        """Update ego blueprint and/or custom attributes live during preview."""
        lock = getattr(self, "_carla_lock", None)
        if lock is not None:
            lock.acquire()
        try:
            return self._set_ego_locked(blueprint, custom)
        finally:
            if lock is not None:
                lock.release()

    def _set_ego_locked(self, blueprint: str | None = None, custom: dict | None = None) -> dict:
        if self.state in ("running", "preview_loading"):
            raise SessionError(f"当前状态 {self.state} 不能修改主车配置，请先停止")
        ego_cfg = self.config.setdefault("ego", {})
        prev_bp = ego_cfg.get("blueprint")
        prev_custom = dict(ego_cfg.get("custom") or {})
        new_bp = str(blueprint) if blueprint else prev_bp
        new_custom = dict(custom) if isinstance(custom, dict) else prev_custom

        need_respawn = (
            new_bp != prev_bp
            or new_custom.get("color") != prev_custom.get("color")
            or (new_custom.get("attributes") or {}) != (prev_custom.get("attributes") or {})
            or (bool(prev_custom.get("physics")) and not bool(new_custom.get("physics")))
            or (bool(prev_custom.get("ackermann")) and not bool(new_custom.get("ackermann")))
        )
        if new_bp:
            ego_cfg["blueprint"] = new_bp
        if custom is not None:
            ego_cfg["custom"] = new_custom

        if self.world is not None and self.state == "preview":
            if need_respawn or self.ego is None:
                # Preserve exact parked transform when swapping paint/blueprint
                saved_tf = None
                if self.ego is not None:
                    try:
                        saved_tf = self.ego.get_transform()
                    except Exception:  # noqa: BLE001
                        saved_tf = None
                # Enforce singleton ego: destroy current ego + any stray hero
                # vehicles and wait one tick so UE vacates the spawn slot.
                # A LiDAR attached to the old ego dies with it; drop our handle
                # first so it is not left pointing at a destroyed actor.
                self._destroy_lidar_sensor()
                self._sweep_world_egos(keep_id=None)
                if saved_tf is not None and new_bp:
                    carla = _carla()
                    bp = self.world.get_blueprint_library().find(new_bp)
                    if bp is None:
                        raise SessionError(f"车型不存在：{new_bp}")
                    self._apply_ego_blueprint_attrs(bp, new_custom)
                    spawn_tf = carla.Transform(
                        carla.Location(x=saved_tf.location.x,
                                       y=saved_tf.location.y,
                                       z=saved_tf.location.z + 0.15),
                        saved_tf.rotation)
                    self.ego = self.world.try_spawn_actor(bp, spawn_tf)
                if self.ego is None:
                    self._spawn_ego()
                else:
                    carla = _carla()
                    # Wait one async frame so UE finishes BeginPlay & Chaos
                    # registration before applying control/lights/physics; never
                    # touch TrafficManager (set_autopilot) during preview.
                    wait_fn = getattr(self.world, "wait_for_tick", None)
                    if callable(wait_fn):
                        try:
                            wait_fn(1.5)
                        except Exception:  # noqa: BLE001
                            pass
                    try:
                        self.ego.apply_control(carla.VehicleControl())
                    except Exception:  # noqa: BLE001
                        pass
                    self._capture_ego_bbox()
                    has_physics = bool(new_custom.get("physics"))
                    thread = getattr(self, "_thread", None)
                    if thread is not None and thread.is_alive():
                        self._apply_ego_runtime_custom(new_custom, apply_physics=False)
                        self._pending_ego_physics = has_physics
                    else:
                        self._apply_ego_runtime_custom(new_custom, apply_physics=has_physics)
                        self._pending_ego_physics = False
            else:
                self._apply_ego_runtime_custom(new_custom, apply_physics=True)
            self._refresh_preview_ego_pose()
            _record_shared_world(True)
        return self.status()

    def set_weather(self, preset: str, custom: dict | None = None) -> dict:
        """Validate, store, then apply to the live world (preview repaints once).

        Validation happens before the config is touched and does not need a
        world, so an unknown preset or an out-of-range custom value is rejected
        with a 400 even in the ``created`` state. It used to live in
        ``_apply_weather`` and was skipped whenever ``self.world`` was None, so
        invalid weather was stored and only reported later at preview. A valid
        setting is still stored (and applied at preview) exactly as before.
        """
        weather = self.config.setdefault("weather", {})
        # ``custom=None`` means "keep the block already stored"; validate exactly
        # what preview would later apply.
        effective_custom = custom if custom is not None else weather.get("custom")
        self._resolve_weather(preset, effective_custom)
        weather["preset"] = preset
        if custom is not None:
            weather["custom"] = custom
        if self.world is not None:
            lock = getattr(self, "_carla_lock", None)
            if lock is not None:
                with lock:
                    self._apply_weather()
            else:
                self._apply_weather()
        return self.status()

    def set_route(self, visible: bool | None = None,
                  preset_id: str | None = None) -> dict:
        route_cfg = self.config.setdefault("route", {})
        if preset_id:
            previous_preset = route_cfg.get("preset_id")
            route_cfg["preset_id"] = preset_id
            self.route_waypoints = self._resolve_route()
            if self.map is not None:
                self._plan = self._build_plan()
                # What /plan.json falls back to once the session is torn down, so
                # the route hint still has geometry on the configuration screen.
                self._plan_snapshot = list(self._plan)
                # ...and this is the active plan again, not the last run's
                # leftover (see _cache_route_points / _release_carla).
                self._cache_route_points()
                # The previous preset's line is still on screen; ask the tick
                # loop to wipe it so only the newly selected route is visible.
                self._route_clear_pending = True
                # The route just changed, so the overview pose that frames it
                # is stale: the camera still shows the old route's bounds. Re-
                # frame from the new points, so the new route is what the
                # operator sees.
                #
                # The fit uses *every* point of the plan (the plan is the whole
                # route, walked lane by lane), so a route that closes a polygon
                # is framed by its whole extent, not by its first and last
                # waypoint.
                self.request_preview_reframe()
                # Move the singleton ego in-place to the new route's start
                # (preserves actor.id, paint, lights, physics without respawning).
                if getattr(self, "world", None) is not None and getattr(self, "state", None) == "preview" and self._plan:
                    lock = getattr(self, "_carla_lock", None)
                    if lock is not None:
                        lock.acquire()
                    try:
                        self._relocate_ego_to_plan_start()
                    finally:
                        if lock is not None:
                            lock.release()
            elif preset_id != previous_preset:
                # No live world (the session already stopped), so the new
                # preset's geometry cannot be built here. The kept polyline
                # belongs to the route the operator just replaced -- drawing it
                # would be the *wrong* line, and that is worse than an empty
                # screen the next preview fills in. Same outcome as before the
                # round-17 fix, deliberately: a *re-selection* replaces the
                # route, a finished run keeps it.
                self._route_points = []
                self._route_lane_widths = []
                self._route_lane_width_avg = None
                self._route_color = None
                self._route_from_last_run = False
                self._route_clear_pending = True
        if visible is not None:
            self.show_route = bool(visible)
            self.config.setdefault("run", {})["show_route"] = self.show_route
            if not self.show_route:
                self._route_clear_pending = True
        return self.status()

    def start(self) -> dict:
        if self.state == "created":
            self.preview()
        if self.state != "preview":
            raise SessionError(f"当前状态 {self.state} 无法启动，请先进入预览")
        self._closing = False
        # The async->sync swap below is our own doing; keep the tick loop from
        # reporting it as a lost sync (see _tick_delta / SYNC_CONFIRM_GRACE_S).
        self._reconfiguring = True
        try:
            run = self.config.get("run", {})
            want_sync = bool(run.get("sync_mode", True))
            hz = 1.0 / max(0.01, float(run.get("fixed_delta_seconds", 0.05)))
            self._target_hz = max(1.0, min(hz, 100.0))
            # Start the run's rate measurement from scratch.
            self._reset_tick_pace()
            self.run_degraded = False
            self._run_overruns = 0
            self._preview_overruns = 0
            self._run_async()
            self._activate_traffic(sync_mode=want_sync)
            _vehicles, walkers = self._traffic_counts()
            self._spawn_walkers(walkers)

            self._release_preview_wheel_override()
            if getattr(self, "_pending_ego_physics", False):
                self._apply_ego_runtime_custom(
                    self.config.get("ego", {}).get("custom") or {},
                    apply_physics=True,
                    include_preview_steer=False)
            self.agent = self._build_agent()
            if want_sync:
                self._set_settings(self._target_hz)
            else:
                self._run_async()
                self._fixed_delta = None
                self._requested_delta = None

            if bool(run.get("record", True)):
                log_path = str(self.output_dir / "rec.log")
                try:
                    self.client.start_recorder(log_path, False)
                    self._recording = True
                except Exception as exc:  # noqa: BLE001
                    self.events.append({"t": self.sim_time, "kind": "recorder_error",
                                        "detail": str(exc)})

            self.state = "running"
            self._stop_evt.clear()
            # Arm the /health stall clock now, not at the next tick: the tick that
            # hangs is often this first one.
            carla_bridge.note_state(self.id, self.state, self._tick_period())
            self.started_at = time.time()
            self._running_metrics = True
            if self._thread is None or not self._thread.is_alive():
                self._start_loop()
        except Exception as exc:  # noqa: BLE001
            self.state = "error"
            self.error = f"启动失败：{exc}"
            self.last_error = traceback.format_exc()
            # Whatever got as far as sync mode / the recorder must be undone, or
            # UE stays parked waiting for a tick nobody will send.
            self._recover_world_after_failure(cleanup_actors=False)
            raise SessionError(self.error) from exc
        finally:
            # Settings are now applied (or the start failed): close the swap
            # window and start the grace clock so the tick loop stops treating
            # the intermediate async state as a loss.
            self._reconfiguring = False
            self._settings_changed_at = time.time()
        return self.status()

    def _activate_traffic(self, sync_mode: bool = True) -> None:
        """Hand the parked preview traffic to the Traffic Manager at /start.

        The TM lives in this process (it steps when *we* tick the world), and a
        synchronous world wants a synchronous TM -- a mixed pair is the classic
        source of jittering or frozen traffic (control-traffic skill).
        """
        if not self.traffic:
            return
        traffic_cfg = self.config.get("traffic", {})
        autopilot = bool(traffic_cfg.get("autopilot", True))
        for actor in self.traffic:
            try:
                actor.set_autopilot(autopilot, self._tm_port)
            except Exception as exc:  # noqa: BLE001
                self.events.append({"t": self.sim_time, "kind": "traffic_autopilot_error",
                                    "detail": f"{actor.type_id}: {exc}"})
        if not autopilot:
            return
        detail = f"交通管理器：{len(self.traffic)} 辆车已交给 TM 自动驾驶"
        try:
            tm = self.client.get_trafficmanager(self._tm_port)
            # Remember it so destroy() can shut it down. The TM is a process-wide
            # singleton (keyed by port); if we leave it running it keeps its
            # snapshot subscription and bound episode alive across sessions (D1).
            self.traffic_manager = tm
            tm.set_synchronous_mode(bool(sync_mode))
            detail += "，TM 同步模式开启" if sync_mode else "，TM 异步模式"
            try:
                seed = traffic_cfg.get("seed")
                if seed is not None:
                    tm.set_random_device_seed(int(seed))
                    detail += f"，随机种子 {seed}"
            except Exception:  # noqa: BLE001  (seed is optional)
                pass
            self.events.append({"t": self.sim_time, "kind": "traffic_manager",
                                "detail": detail})
            print(f"[session {self.id}] {detail}", flush=True)
        except Exception as exc:  # noqa: BLE001
            self.events.append({"t": self.sim_time, "kind": "traffic_manager_error",
                                "detail": str(exc)})

    def _instantiate_agent(self, AgentClass, algo_id: str, params: dict):
        """Build one agent from the schema params, applying every key it carries.

        No key is special-cased: the constructor signature takes what it accepts
        (renaming through _AGENT_PARAM_ALIASES where the library spells a key
        differently), everything else is offered to opt_dict, and every key is
        then re-applied through the agent's own setter or its planner's. The
        re-apply is not redundant: BasicAgent.__init__ overwrites
        opt_dict['target_speed'] with its own positional default, so passing it
        through opt_dict alone leaves the configured speed unapplied. A
        parameter nothing consumes is written to the session events, so a
        schema/agent mismatch is visible in /sessions/current instead of
        quietly doing nothing.
        """
        ctor_kwargs, opt_dict, direct = _ctor_split(AgentClass, params)
        agent = AgentClass(self.ego, opt_dict=dict(opt_dict), **ctor_kwargs)

        applied: dict[str, str] = {}
        for key, value in params.items():
            hits = _apply_agent_param(agent, key, value)
            if not hits:
                if key in direct:
                    # the constructor itself took it as a keyword argument
                    applied[key] = f"{AgentClass.__name__}(…)"
                    continue
                detail = (f"{algo_id}：参数 '{key}' = {value!r} 未被该算法消费"
                          f"（agent 与其 local planner 都没有 set_{key} / _{key}）")
                self.events.append({"t": self.sim_time, "kind": "agent_param_unused",
                                    "detail": detail})
                print(f"[session {self.id}] {detail}", flush=True)
                continue
            applied[key] = "、".join(hits)

        if params:
            detail = (f"算法参数：{len(applied)}/{len(params)} 项已应用 —— " +
                      "，".join(f"{k}={params[k]!r} → {applied[k]}"
                               for k in params if k in applied))
            self.events.append({"t": self.sim_time, "kind": "agent_params",
                                "detail": detail})
            print(f"[session {self.id}] {detail}", flush=True)
            # Read back what the agent now holds: the applied/hit list above only
            # says which code path ran, this says what the agent will act on.
            readback = {key: _read_agent_param(agent, key) for key in params}
            self.events.append({"t": self.sim_time, "kind": "agent_params_readback",
                                "detail": readback})
            print(f"[session {self.id}] 参数回读：{readback}", flush=True)
        return agent

    def _build_agent(self):
        """Instantiate the configured agent and point it at the route end."""
        algo = self.config.get("algorithm", {})
        algo_id = algo.get("id", "carla.behavior")
        params = dict(algo.get("params") or {})

        # The wheel has no `carla.agents`; the agents live in PythonAPI/carla,
        # and the path insert happens in _import_agents() before any import.
        def load(module: str, name: str):
            return self._import_agents(module, name)

        try:
            if "basic" in algo_id:
                BasicAgent = load("agents.navigation.basic_agent", "BasicAgent")
                agent = self._instantiate_agent(BasicAgent, algo_id, params)
            else:
                BehaviorAgent = load("agents.navigation.behavior_agent", "BehaviorAgent")
                agent = self._instantiate_agent(BehaviorAgent, algo_id, params)
        except SessionError:
            raise
        except Exception as exc:  # noqa: BLE001
            raise SessionError(f"算法 {algo_id} 初始化失败：{exc}") from exc

        # The agent follows the *configured* route. set_destination() is never
        # called: it re-plans from the ego's current position to a single point,
        # so the preset's intermediate waypoints were never visited (the ego
        # drove 494.6 m to reach a destination 94 m away).
        if not self._plan:
            raise SessionError("路线计划为空：无法交给算法执行")
        self._destination = self._plan[-1][0].transform.location
        self._apply_plan(agent)

        # A BehaviorAgent with an empty plan just sits there braking, so prove
        # the plan is really queued and otherwise fall back to the simpler lane
        # follower -- which is given the *same* plan, not a fresh destination.
        try:
            queued = agent.get_local_planner().get_plan()
        except Exception:  # noqa: BLE001
            queued = None
        if queued is not None and len(queued) == 0:
            self.events.append({
                "t": self.sim_time,
                "kind": "planner_fallback",
                "detail": (f"{algo_id} 未能装载路线计划（0 个航点），回退 BasicAgent，"
                           f"沿用同一计划"),
            })
            print(f"[session {self.id}] planner_fallback: {algo_id} -> BasicAgent", flush=True)
            agent = self._make_basic_agent()
            self._apply_plan(agent)
        return agent

    def _apply_plan(self, agent) -> None:
        """Hand the plan to ``agent`` via set_global_plan and verify it took it."""
        plan = [(waypoint, option) for waypoint, option in self._plan]
        try:
            agent.set_global_plan(plan)
        except TypeError:
            # older signature without the keyword arguments
            agent.get_local_planner().set_global_plan(plan)
        queued = agent.get_local_planner().get_plan()
        detail = (f"路线计划已装载：{len(queued)} 个航点，"
                  f"{self._plan_length(self._plan):.1f} m，"
                  f"终点 road {self._plan[-1][0].road_id} lane {self._plan[-1][0].lane_id}")
        self.events.append({"t": self.sim_time, "kind": "agent_plan", "detail": detail})
        print(f"[session {self.id}] {detail}", flush=True)

    def _make_basic_agent(self):
        """Fallback lane follower, built from the *same* schema params.

        The fallback exists because a BehaviorAgent with an empty plan just
        brakes; it must still honour the configured parameters, otherwise
        switching the algorithm's knobs would silently stop mattering at the
        exact moment the run degraded.
        """
        params = dict(self.config.get("algorithm", {}).get("params") or {})
        try:
            BasicAgent = self._import_agents("agents.navigation.basic_agent", "BasicAgent")
        except Exception as exc:  # noqa: BLE001
            raise SessionError(f"BasicAgent 不可用：{exc}") from exc
        return self._instantiate_agent(BasicAgent, "carla.basic(回退)", params)

    def _stop_tick_thread(self, timeout: float = 5.0) -> bool:
        """Signal and join the tick thread. True once it is gone.

        A ``world.tick()`` that is itself wedged can hold the thread for the
        client timeout; we do not block the caller that long. The loop checks
        ``_stop_evt`` at the top of each iteration and exits as soon as its
        in-flight call returns, so a false return is "still finishing", not
        "leaked forever".
        """
        self._stop_evt.set()
        thread = self._thread
        if thread is None:
            return True
        if thread is threading.current_thread():
            return False
        thread.join(timeout=timeout)
        if thread.is_alive():
            return False
        self._thread = None
        return True

    def _release_traffic_manager(self) -> None:
        """Detach this session's TrafficManager proxy WITHOUT shutting it down.

        ``client.get_trafficmanager()`` returns a process-global singleton keyed by
        port (``TrafficManager::_tm_map``), shared by every session in this backend
        and stepped from inside ``world.tick()``. Calling ``shut_down()`` on it per
        session destroys that shared instance; the next ``load_world()`` then has to
        recreate it in the middle of an episode reset, and the LibCarla client dies
        on the spot (reproduced twice on a clean server: 17 create/preview/start/
        stop/destroy cycles, then ``load_world(Town05)`` -> the backend process
        vanishes at ~18 s into the load, no Python traceback, no WER dump, while the
        simulator stays up). Dropping only our proxy ref avoids that: the singleton
        is *bounded* -- one per port, reused across sessions and maps -- so it is not
        the unbounded per-session leak that wedged the backend. With this, 34 cycles
        including a map switch keep the process's thread count flat (~53).
        """
        self.traffic_manager = None

    def _ensure_lidar_state(self) -> threading.Lock:
        lock = getattr(self, "_lidar_lock", None)
        if lock is None:
            lock = threading.Lock()
            self._lidar_lock = lock
            self._lidar_sensor = None
            self._lidar_latest = {
                "active": False,
                "channels": 32,
                "range_m": 50.0,
                "total_points": 0,
                "points": [],
            }
        if getattr(self, "_lidar_life_lock", None) is None:
            # Serialises enable/disable as a whole (spawn + listen, stop +
            # destroy), so two overlapping enables cannot spawn two sensors.
            self._lidar_life_lock = threading.RLock()
        return lock

    def _destroy_lidar_sensor(self) -> None:
        lock = getattr(self, "_lidar_lock", None)
        if lock is None:
            return
        life = getattr(self, "_lidar_life_lock", None)
        if life is None:
            self._ensure_lidar_state()
            life = self._lidar_life_lock
        with life:
            self._destroy_lidar_sensor_locked(lock)

    def _destroy_lidar_sensor_locked(self, lock) -> None:
        sensor = None
        with lock:
            sensor = getattr(self, "_lidar_sensor", None)
            self._lidar_sensor = None
            self._lidar_latest = {
                "active": False,
                "channels": 32,
                "range_m": 50.0,
                "total_points": 0,
                "points": [],
            }
        if sensor is not None:
            try:
                sensor.stop()
            except Exception:  # noqa: BLE001
                pass
            try:
                with _carla_rpc_lock:
                    sensor.destroy()
            except Exception:  # noqa: BLE001
                pass

    def set_lidar_enabled(self, enabled: bool) -> dict:
        self._ensure_lidar_state()
        with self._lidar_life_lock:
            return self._set_lidar_enabled_locked(enabled)

    def _set_lidar_enabled_locked(self, enabled: bool) -> dict:
        if not enabled:
            self._destroy_lidar_sensor()
            return self.get_lidar_snapshot()
        lock = self._ensure_lidar_state()
        with lock:
            if self._lidar_sensor is not None:
                return dict(self._lidar_latest)
        world = getattr(self, "world", None)
        ego = getattr(self, "ego", None)
        if world is None or ego is None:
            return self.get_lidar_snapshot()
        try:
            carla = _carla()
            with _carla_rpc_lock:
                bp_lib = world.get_blueprint_library()
                lidar_bp = bp_lib.find("sensor.lidar.ray_cast")
                lidar_bp.set_attribute("channels", "32")
                lidar_bp.set_attribute("range", "50.0")
                lidar_bp.set_attribute("points_per_second", "120000")
                lidar_bp.set_attribute("rotation_frequency", "20.0")
                lidar_bp.set_attribute("upper_fov", "10.0")
                lidar_bp.set_attribute("lower_fov", "-25.0")
                lidar_bp.set_attribute("dropoff_general_rate", "0.0")
                mount = carla.Transform(carla.Location(x=0.0, y=0.0, z=2.2))
                sensor = world.spawn_actor(lidar_bp, mount, attach_to=ego)

            def _on_lidar(meas) -> None:
                try:
                    raw = meas.raw_data
                    count = len(raw) // 16
                    if count <= 0:
                        return
                    max_out = 1600
                    stride = max(1, count // max_out)
                    tr = meas.transform
                    tx = tr.location.x
                    ty = tr.location.y
                    tz = tr.location.z
                    rot = tr.rotation
                    cy = math.cos(math.radians(rot.yaw))
                    sy = math.sin(math.radians(rot.yaw))
                    cp = math.cos(math.radians(rot.pitch))
                    sp = math.sin(math.radians(rot.pitch))
                    cr = math.cos(math.radians(rot.roll))
                    sr = math.sin(math.radians(rot.roll))
                    # UE left-handed rotation matrix basis vectors (forward, right, up)
                    fx, fy, fz = cp * cy, cp * sy, sp
                    rx, ry, rz = sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp
                    ux, uy, uz = -(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp
                    unpack = struct.Struct("<ffff").unpack_from
                    pts = []
                    for idx in range(0, count, stride):
                        lx, ly, lz, intensity = unpack(raw, idx * 16)
                        wx = (tx + fx * lx + rx * ly + ux * lz) * 100.0
                        wy = (ty + fy * lx + ry * ly + uy * lz) * 100.0
                        wz = (tz + fz * lx + rz * ly + uz * lz) * 100.0
                        pts.append([round(wx, 1), round(wy, 1), round(wz, 1), round(intensity, 3)])
                    with self._lidar_lock:
                        # A callback still in flight after the sensor was
                        # switched off (or replaced) must not mark it active.
                        if self._lidar_sensor is not sensor:
                            return
                        self._lidar_latest = {
                            "active": True,
                            "channels": 32,
                            "range_m": 50.0,
                            "total_points": count,
                            "points": pts,
                        }
                except Exception:  # noqa: BLE001
                    pass

            with self._lidar_lock:
                self._lidar_sensor = sensor
                self._lidar_latest = {
                    "active": True,
                    "channels": 32,
                    "range_m": 50.0,
                    "total_points": 0,
                    "points": [],
                }
            sensor.listen(_on_lidar)
        except Exception as exc:  # noqa: BLE001
            print(f"[session {self.id}] 启动 CARLA LiDAR 失败：{exc}", flush=True)
            self._destroy_lidar_sensor()
        return self.get_lidar_snapshot()

    def get_lidar_snapshot(self) -> dict:
        lock = self._ensure_lidar_state()
        with lock:
            snap = dict(self._lidar_latest)
        return snap

    def _release_carla(self) -> None:
        """Drop every CARLA reference this session holds.

        This is the core of the D1 fix. A destroyed session used to keep its
        ``carla.Client`` -- and through it the Episode, its snapshot-stream thread,
        its LightManager and the world/map/agent -- alive in SessionManager's
        records forever. Every preview/start/destroy cycle therefore leaked a live
        snapshot-stream thread (whose light-update RPC times out with "failed to
        update the lights for the new snapshot"), until new calls overran the
        30 s client timeout while a fresh process still answered in <1 s.

        The client is now the one shared, process-wide instance (see
        _acquire_client); dropping ``self.client`` here only surrenders this
        session's borrow, it does not destroy it. What must go per session are the
        episode-bound handles this session owns, so a destroyed session in
        SessionManager's records holds nothing live.

        Order matters:
          1. stop the tick thread (the only thread that steps our world/TM);
          2. detach the TrafficManager proxy (see _release_traffic_manager; the
             shared singleton is left running -- shutting it down per session
             segfaults the next load_world);
          3. drop world/map/agent/planner/actor refs;
          4. surrender the borrowed client reference last.
        Idempotent: a second call sees None everywhere.
        """
        self._closing = True
        # This session no longer expects ticks, whatever state it ends in (also
        # covers error/destroyed paths that never reach _teardown's "stopped").
        carla_bridge.clear_tick_watch(self.id)
        self._destroy_lidar_sensor()
        self._stop_tick_thread()
        self._release_traffic_manager()
        self.agent = None
        self._grp = None
        # Keep the committed plan: /plan.json is how the client draws the route
        # hint, and the configuration screen keeps looking at it after the run
        # ends. The waypoints themselves are cheap plain data, and the agent's
        # live queue is separate, so nothing here is stale in a dangerous way.
        if self._plan:
            self._plan_snapshot = list(self._plan)
        self._plan = []
        # Keep the painted polyline too -- but only for a run that ended. That is
        # the "back to the configuration screen" state, where the route hint has
        # to stay on the map; clearing it here made `status().route` report
        # `visible false / points 0` the instant a run was stopped, and the
        # client then wiped the band (round 17). Everything that is *not* a
        # finished run (error, destroy from created/preview) still drops it: the
        # route of a run that ended is meaningful, the route of a failed load is
        # not. `_route_from_last_run` is what says which of the two this is.
        if self.state == "stopped":
            self._route_from_last_run = bool(self._route_points)
        else:
            self._route_from_last_run = False
            self._route_points = []
            self._route_lane_widths = []
            self._route_lane_width_avg = None
            self._route_color = None
        self._route_redraw_pending = False
        self._destination = None
        self._spawn_request_location = None
        self.map = None
        self.ego = None
        self.traffic = []
        self.walkers = []
        self.world = None
        # Surrender this session's borrow; the shared client (and the episode it
        # currently holds) lives on for the next session.
        self.client = None

    def pause(self) -> dict:
        """Freeze CARLA simulation actors & clock while keeping UE5 UI responsive.

        Important: In CARLA synchronous mode, stopping world.tick() while leaving
        synchronous_mode=True blocks UE5's Game Thread and freezes the entire Slate
        UI. So pausing freezes ego/traffic/walker physics first, then temporarily
        switches the world to async mode so UE5 renders UI & camera controls at 60 FPS
        while every actor and sim_time remain frozen in place.
        """
        if self.state == "paused":
            return self.status()
        if self.state != "running":
            raise SessionError(f"当前状态 {self.state} 无法暂停")
        self._paused = True
        self.state = "paused"
        carla_bridge.note_state(self.id, self.state, None)

        lock = getattr(self, "_carla_lock", None)
        if lock is not None:
            lock.acquire()
        try:
            self._paused_ego_vel = None
            self._paused_ego_ang_vel = None
            if self.ego is not None:
                try:
                    self._paused_ego_vel = self.ego.get_velocity()
                except Exception:  # noqa: BLE001
                    pass
                try:
                    self._paused_ego_ang_vel = self.ego.get_angular_velocity()
                except Exception:  # noqa: BLE001
                    pass
                try:
                    self.ego.set_simulate_physics(False)
                except Exception:  # noqa: BLE001
                    pass
            for v in list(self.traffic or []):
                try:
                    v.set_autopilot(False, self._tm_port)
                except Exception:  # noqa: BLE001
                    pass
                try:
                    v.set_simulate_physics(False)
                except Exception:  # noqa: BLE001
                    pass
            for entry in list(self.walkers or []):
                # self.walkers holds (walker, controller) pairs; only the AI
                # controller can stop. Iterating the pair itself found no
                # stop() and the pedestrians kept walking through a pause.
                controller = entry[1] if isinstance(entry, tuple) and len(entry) > 1 else entry
                stop_fn = getattr(controller, "stop", None)
                if callable(stop_fn):
                    try:
                        stop_fn()
                    except Exception:  # noqa: BLE001
                        pass
            # Switch to async mode so UE5 Game Thread & Slate UI stay 100% responsive!
            if self.world is not None:
                try:
                    self._run_async()
                except Exception:  # noqa: BLE001
                    pass
        finally:
            if lock is not None:
                lock.release()
        return self.status()

    def resume(self) -> dict:
        """Resume a paused simulation from the exact frozen frame."""
        if self.state == "running":
            return self.status()
        if self.state != "paused":
            raise SessionError(f"当前状态 {self.state} 无法继续")

        lock = getattr(self, "_carla_lock", None)
        if lock is not None:
            lock.acquire()
        try:
            run = self.config.get("run", {})
            want_sync = bool(run.get("sync_mode", True))
            if self.world is not None and want_sync:
                try:
                    self._set_settings(self._target_hz)
                except Exception:  # noqa: BLE001
                    pass
            if self.ego is not None:
                try:
                    self.ego.set_simulate_physics(True)
                except Exception:  # noqa: BLE001
                    pass
                if getattr(self, "_paused_ego_vel", None) is not None:
                    try:
                        self.ego.set_target_velocity(self._paused_ego_vel)
                    except Exception:  # noqa: BLE001
                        pass
                if getattr(self, "_paused_ego_ang_vel", None) is not None:
                    try:
                        self.ego.set_target_angular_velocity(self._paused_ego_ang_vel)
                    except Exception:  # noqa: BLE001
                        pass
            autopilot = bool((self.config.get("traffic") or {}).get("autopilot", True))
            for v in list(self.traffic or []):
                try:
                    v.set_simulate_physics(True)
                except Exception:  # noqa: BLE001
                    pass
                if autopilot:
                    try:
                        v.set_autopilot(True, self._tm_port)
                    except Exception:  # noqa: BLE001
                        pass
            for entry in list(self.walkers or []):
                controller = entry[1] if isinstance(entry, tuple) and len(entry) > 1 else entry
                start_fn = getattr(controller, "start", None)
                if callable(start_fn):
                    try:
                        start_fn()
                        # A restarted AI controller has no destination; give it
                        # one or the pedestrian just stands there.
                        if self.world is not None:
                            controller.go_to_location(
                                self.world.get_random_location_from_navigation())
                    except Exception:  # noqa: BLE001
                        pass
        finally:
            if lock is not None:
                lock.release()

        self._paused = False
        self.state = "running"
        self._reset_tick_pace()
        carla_bridge.note_state(self.id, self.state, self._tick_period())
        return self.status()

    def stop(self) -> dict:
        if self.state in ("stopped", "finished"):
            return self.status()
        self._paused = False
        self.state = "stopping"
        self._stop_tick_thread()
        # A stop that races an automatic ending (arrival / max duration) is not an
        # error: whichever teardown runs first wins and the other is a no-op.
        self._teardown("manual")
        return self.status()

    def _teardown(self, reason: str) -> None:
        """Finish a run: recorder, settings, actors, export.

        Split out of ``stop()`` so the automatic endings (arrival, max duration)
        can reuse it. They must not call ``stop()``: that joins the tick thread,
        and the tick thread is the one that detected the end -- joining yourself
        raises ``RuntimeError``. The auto-stop path therefore stops the loop
        first and then calls this from its own worker thread.
        """
        with self._teardown_lock:
            if self._torn_down:
                return
            self._torn_down = True
        if self._recording and self.client is not None:
            try:
                self.client.stop_recorder()
            except Exception:  # noqa: BLE001
                pass
            self._recording = False
        self._running_metrics = False
        try:
            if self.world is not None:
                settings = self.world.get_settings()
                settings.synchronous_mode = False
                settings.fixed_delta_seconds = 0.0
                self.world.apply_settings(settings)
                self._settings_changed_at = time.time()
        except Exception:  # noqa: BLE001
            pass
        self._fixed_delta = None
        self._requested_delta = None
        self._cleanup_actors()
        self.stopped_at = time.time()
        self.stop_reason = reason
        self.state = "stopped"
        self._export()
        # Release the client/world/TM so a finished run holds no live CARLA
        # resources. Done after _export so the summary is written first.
        self._release_carla()

    def _request_auto_stop(self, reason: str, detail: str) -> None:
        """End the run by itself, off the tick thread.

        The run loop is the only place that can notice "the car is parked at the
        destination" or "the time limit is up", and it is also the one thread that
        cannot run the teardown (see ``_teardown``). So it records the reason and
        hands the ending to a worker: the event stops the loop, the worker joins
        it, then tears down. The session passes through ``stopping`` on the way
        out, exactly like a manual stop, so the panel's poll sees the same
        sequence and restores the config screen either way.
        """
        if self._auto_stop_started or self.state != "running":
            return
        self._auto_stop_started = True
        self.events.append({"t": round(self.sim_time, 2), "kind": f"run_end_{reason}",
                            "detail": detail})
        print(f"[session {self.id}] 自动结束（{reason}）：{detail}", flush=True)

        def worker() -> None:
            # Report `stopping` *before* waiting for the loop: the panel's 0.2 s
            # poll must never see a "running" session whose clock has stopped.
            self.state = "stopping"
            self._stop_tick_thread()
            self._teardown(reason)

        threading.Thread(target=worker, name=f"auto-stop-{self.id}", daemon=True).start()

    def destroy(self) -> dict:
        # A destroy can land while this session's worker still owns the
        # world-load slot (the D1 case: the panel asks for another map during a
        # load). If nothing is loading right now the slot is ours to free, or the
        # next preview would be refused forever; during "preview_loading" the
        # worker is inside load_world, so the slot stays reserved until that call
        # returns and preview() releases it -- otherwise the next request could
        # start a second load on the same editor.
        if self.state != "preview_loading":
            self._release_load_lease()
        if self.state in ("running", "paused"):
            # A paused run still owns a recorder, actors and results to export;
            # stop() tears all of that down exactly like a running one.
            self.stop()
        elif self.state == "stopping":
            # An automatic ending is already in flight (arrival / max duration).
            # Let it finish rather than tearing the world down under it; the
            # teardown is idempotent, so a second call here is harmless.
            self._stop_tick_thread()
            self._teardown("destroyed")
        elif self.state == "preview":
            self._stop_tick_thread()
            self._cleanup_actors()
            try:
                if self.world is not None:
                    settings = self.world.get_settings()
                    settings.synchronous_mode = False
                    settings.fixed_delta_seconds = 0.0
                    self.world.apply_settings(settings)
                    self._settings_changed_at = time.time()
            except Exception:  # noqa: BLE001
                pass
            self._fixed_delta = None
            self._requested_delta = None
        # Always release CARLA resources, whatever terminal state we ended in
        # (also covers created/finished/error and the preview branch above). This
        # is what stops a destroyed session from keeping a client (and its
        # Episode stream thread) and the TrafficManager alive. Idempotent.
        self._release_carla()
        if self.state not in ("stopped", "finished", "error"):
            # A never-run or preview-only session that is explicitly destroyed is
            # a finished record, not a zombie stuck in "created"/"preview_loading".
            self.state = "stopped"
        if self.stopped_at is None:
            self.stopped_at = time.time()
        if self.stop_reason is None:
            # Explicitly destroyed from created/preview/error: a finished record,
            # not a run that ended by arrival/limit, and not a zombie.
            self.stop_reason = "destroyed"
        return self.status()

    # ------------------------------------------------------------------ #
    # tick loop
    # ------------------------------------------------------------------ #
    def _start_loop(self) -> None:
        self._thread = threading.Thread(target=self._loop, name=f"session-{self.id}", daemon=True)
        self._thread.start()

    def _loop(self) -> None:
        budget = 1.0 / self._target_hz
        while not self._stop_evt.is_set():
            if getattr(self, "_paused", False):
                self._stop_evt.wait(0.05)
                continue
            t0 = time.perf_counter()
            try:
                # Feed the /health liveness/health counters: a normal tick is a
                # successful CARLA call; a wedged one is a timeout we can show.
                want_sync = bool(
                    ((getattr(self, "config", None) or {}).get("run") or {}).get("sync_mode", True)
                )
                async_dt = None
                # Only the run decides sync vs async. A stopping/paused run is
                # still the same run: switching it to world.tick() here used to
                # re-enable synchronous mode (via _tick_delta) on an async run
                # while it was being stopped.
                use_tick = want_sync or self.state not in ("running", "stopping", "paused")
                try:
                    if use_tick:
                        self.world.tick()
                    else:
                        snap = self.world.wait_for_tick(CLIENT_TIMEOUT_S)
                        ts = getattr(snap, "timestamp", None)
                        dt = getattr(ts, "delta_seconds", None)
                        if dt is not None and float(dt) > 0.0:
                            async_dt = float(dt)
                except Exception as tick_exc:  # noqa: BLE001
                    carla_bridge.record_rpc(False, tick_exc)
                    raise
                carla_bridge.record_rpc(True)
                # ...and stamp the tick itself: the counters above are fed by this
                # thread, so they cannot show this thread wedged inside tick().
                # Stamping here is what lets /health tell "hung" from "idle" (D3).
                carla_bridge.note_tick(self.id, self.state, self._tick_period())
                self.tick += 1
                # ...and stamp it here too, so the rate the panel prints is the
                # rate this loop was *seen* to run at, not the rate it asked for
                # (see measured_tick_hz).
                self._note_tick_pace()
                # Never `+= None`: a lost synchronous mode must degrade the run,
                # not end it (see _tick_delta).
                if use_tick:
                    self.sim_time += self._tick_delta()
                else:
                    self.sim_time += (async_dt if async_dt is not None else budget)
                self._capture_spawn_pose()
                if getattr(self, "_pending_ego_physics", False) and self.ego is not None:
                    self._apply_ego_runtime_custom(
                        self.config.get("ego", {}).get("custom") or {},
                        apply_physics=True,
                        include_preview_steer=(self.state == "preview"))
                if self.state == "running":
                    self._step_agent()
                    # `run.max_duration_s` (the panel posts 300 s) is the ceiling
                    # for a run that never arrives: without it a car that misses
                    # its destination drives until someone stops it by hand.
                    if (self.state == "running" and self.max_duration_s is not None
                            and self.sim_time >= self.max_duration_s):
                        self._request_auto_stop(
                            "max_duration",
                            f"仿真时长 {self.sim_time:.1f} s 达到 run.max_duration_s "
                            f"{self.max_duration_s:.1f} s，自动结束本次运行")
                if self._running_metrics and self.tick % max(1, int(self._target_hz / 10)) == 0:
                    self._sample_metrics()
                # paint the planned route into the world; it expires if we stop.
                # This CARLA build's DebugHelper has draw_line but no
                # draw_polyline, and the old call raised AttributeError into a
                # bare `except: pass` -- the route was never drawn at all.
                #
                # Only the selected plan is in `_route_points` (one list, rebuilt
                # by _cache_route_points from the one selected preset), so there
                # is no second route to draw and none is drawn. A preset switch
                # or a hide sets `_route_clear_pending`, which flushes the old
                # line here -- on the tick thread, the only thread allowed to
                # talk to the simulator -- instead of letting it linger until
                # its lifetime runs out next to the new one.
                #
                # A view switch (preview <-> follow) changes the camera distance
                # by two orders of magnitude, so lines drawn for the old view are
                # the wrong world width for the new one and read as a slab for up
                # to ROUTE_DRAW_LIFE_S. Flush them on the tick the view changes,
                # then repaint immediately with the new calibration.
                view_mode = "follow" if self._route_view_is_follow() else "preview"
                if view_mode != self._route_view_mode:
                    self._route_view_mode = view_mode
                    self._route_clear_pending = True
                # The panel reported a different free rectangle (POST
                # /route/view_rect): re-frame the overview. Done on the tick
                # thread because the fit reads the route points the load worker
                # cached; the pose is then picked up by the module's next poll.
                # A view switch to follow does not need it -- the chase camera
                # ignores preview_camera -- but recomputing is harmless and
                # keeps the pose right for the snap back.
                self._reframe_preview_if_asked()
                bForceRouteDraw = False
                # A width-config change (POST /route/width) asks for the same
                # flush a preset switch does: the already-drawn copies carry the
                # old world width, so they must leave the batcher before the new
                # ones are laid down, and the repaint must not wait a second.
                if getattr(self, "_route_redraw_pending", False):
                    self._route_redraw_pending = False
                    self._route_clear_pending = True
                if self._route_clear_pending:
                    try:
                        self.world.debug.clear_debug_shape()
                        self._route_clear_pending = False
                        # repaint on this same tick, so a preset switch never
                        # leaves the screen empty for a refresh interval
                        bForceRouteDraw = True
                    except Exception as exc:  # noqa: BLE001
                        if self._route_draw_error is None:
                            self._route_draw_error = str(exc)
                # Who paints the route is a setting, not a build: "debug" is the
                # world.debug.draw_line overlay above, "mesh" is the panel's own
                # ARouteHintActor (fed by /plan.json, drawn by the UE module).
                # A switch flushes the overlay so the two renders never stack.
                renderer = _route_width_snapshot().get("renderer", "mesh")
                # The colour is shared with the mesh renderer and can change at
                # any time, so the overlay picks it up here instead of only when
                # the plan is re-cached; an unparseable value keeps the old cyan.
                colour_rgb = _route_colour_rgb(
                    _route_width_snapshot().get("color"))
                if colour_rgb != getattr(self, "_route_colour_rgb", None):
                    self._route_colour_rgb = colour_rgb
                    if self._route_points:
                        # carla is imported lazily (see the module docstring), so
                        # this loop needs its own import handle.
                        import carla  # noqa: PLC0415
                        self._route_color = carla.Color(*colour_rgb)
                if renderer != getattr(self, "_route_renderer", None):
                    self._route_renderer = renderer
                    self._route_clear_pending = True
                    request_redraw = getattr(self, "request_route_redraw", None)
                    if callable(request_redraw):
                        request_redraw()
                    self.events.append({
                        "t": round(self.sim_time, 2),
                        "kind": "route_renderer",
                        "detail": ("路线改由几何渲染" if renderer == "mesh"
                                   else "路线改由 debug 线渲染（不支持吃过路径）"),
                    })
                if (renderer == "debug"
                        and self.show_route and len(self._route_points) >= 2
                        and self._route_color is not None
                        and (bForceRouteDraw
                             or self.tick % max(1, int(self._target_hz * ROUTE_DRAW_EVERY_S)) == 0)):
                    try:
                        # Always a pose: _route_camera_position() falls back to an
                        # assumed view height rather than None, so a refresh is
                        # never skipped and never falls back to a metre constant.
                        camera, assumed = self._route_camera_position()
                        self._route_width_assumed = assumed
                        # Segment i runs point i -> point i+1, so it takes lane
                        # width i. A missing entry (or a None slot) falls through
                        # to the session's plan average inside _route_thickness.
                        for i in range(len(self._route_points) - 1):
                            lane = None
                            lanes = getattr(self, "_route_lane_widths", None) or []
                            if i < len(lanes):
                                lane = lanes[i]
                            self.world.debug.draw_line(
                                self._route_points[i], self._route_points[i + 1],
                                self._route_thickness(camera, self._route_points[i],
                                                      self._route_points[i + 1],
                                                      lane_width=lane),
                                self._route_color, ROUTE_DRAW_LIFE_S, True)
                    except Exception as exc:  # noqa: BLE001
                        if self._route_draw_error is None:
                            self._route_draw_error = str(exc)
                            self.events.append({
                                "t": round(self.sim_time, 2),
                                "kind": "route_draw_error",
                                "detail": f"路线折线绘制失败：{exc}",
                            })
                            print(f"[session {self.id}] 路线绘制失败：{exc}", flush=True)
            except Exception as exc:  # noqa: BLE001
                self.last_error = traceback.format_exc()
                self.events.append({"t": self.sim_time, "kind": "tick_error", "detail": str(exc)})
                # A destroy() that raced this iteration already chose the terminal
                # state and dropped the world; do not turn that into "error".
                if not self._closing:
                    self.state = "error"
                    self.error = f"tick 失败：{exc}"
                break

            elapsed = time.perf_counter() - t0
            # Slow ticks are counted per phase (preview vs run) and each phase is
            # slowed down on its own streak; see _note_tick_overrun.
            self._note_tick_overrun(elapsed, budget)
            if self._target_hz > 0:
                budget = 1.0 / self._target_hz

            sleep_for = budget - elapsed
            if sleep_for > 0:
                self._stop_evt.wait(sleep_for)
        # A loop that died on an error (tick / agent) must not leave UE parked
        # in synchronous mode waiting for a tick this thread will never send:
        # that froze the whole editor until something else cleared sync mode.
        if getattr(self, "state", None) == "error" and not getattr(self, "_closing", False):
            self._recover_world_after_failure(
                cleanup_actors=bool(getattr(self, "_running_metrics", False)))
        # The loop is gone: no thread is expected to tick any more, so /health
        # must go back to "idle" instead of freezing on the last tick's age.
        carla_bridge.clear_tick_watch(self.id)

    def _recover_world_after_failure(self, cleanup_actors: bool) -> None:
        """Best-effort undo of a run that failed: recorder, sync mode, actors.

        Every step is independent and logged; none may raise, because this runs
        on the error path of the tick thread and of start().
        """
        if getattr(self, "_recording", False) and getattr(self, "client", None) is not None:
            try:
                self.client.stop_recorder()
            except Exception as exc:  # noqa: BLE001
                print(f"[session {self.id}] 停止录制失败：{exc}", flush=True)
            self._recording = False
        self._running_metrics = False
        try:
            if getattr(self, "world", None) is not None:
                settings = self.world.get_settings()
                if settings.synchronous_mode or settings.fixed_delta_seconds:
                    settings.synchronous_mode = False
                    settings.fixed_delta_seconds = 0.0
                    self.world.apply_settings(settings)
                    self._settings_changed_at = time.time()
        except Exception as exc:  # noqa: BLE001
            print(f"[session {self.id}] 恢复异步模式失败：{exc}", flush=True)
        self._fixed_delta = None
        self._requested_delta = None
        if cleanup_actors:
            try:
                self._destroy_lidar_sensor()
            except Exception:  # noqa: BLE001
                pass
            try:
                self._cleanup_actors()
            except Exception as exc:  # noqa: BLE001
                print(f"[session {self.id}] 清理 Actor 失败：{exc}", flush=True)

    def _tick_period(self) -> float | None:
        """Expected seconds between ticks, for the /health stall threshold."""
        try:
            hz = float(self._target_hz)
        except (TypeError, ValueError):
            return None
        return (1.0 / hz) if hz > 0 else None

    def _pace_hz(self) -> float | None:
        """Ticks per wall second the loop was actually observed running at.

        Counted from the ticks themselves (see ``measured_tick_hz``), *not* from
        ``_target_hz``: the target is what the loop asks for, and a host that
        cannot keep up runs several times slower than that. This used to return
        the target, which is how the panel came to print "同步模式 · 20 Hz" next
        to a health chip reading "5.4 fps" for the same session.

        Before the first measurement window closes there is nothing to count, so
        the pacing target stands in for it -- ``/sessions/current`` also carries
        ``target_tick_hz`` and ``measured_tick_hz``, so a reader that must not be
        fooled by that stand-in can take the measured value alone.
        """
        measured = self.measured_tick_hz()
        if measured is not None:
            return measured
        return self._target_pace_hz()

    def _target_pace_hz(self) -> float | None:
        """The rate the loop paces its ticks at; None when it is not pacing.

        This is the phase's *target*, which is not always ``1/fixed_delta``: the
        preview keeps the rate it was asked for and runs at whatever the host
        delivers, so the two differ whenever the host is the slower one (see
        _report_preview_shortfall). Reported alongside the measured rate so a
        display can show both when they disagree.
        """
        try:
            hz = float(self._target_hz)
        except (AttributeError, TypeError, ValueError):
            return None
        return round(hz, 3) if hz > 0.0 else None

    def _measured_window_s(self) -> float:
        """Window wide enough to hold MEASURE_TICK_HZ_MIN_SAMPLES ticks.

        Two seconds at 20 Hz, but six at 0.5 Hz: a host that only manages
        0.5 Hz would put one stamp in a fixed 2 s window and report nothing.

        The target alone cannot size that window any more. The preview keeps
        its requested rate and runs at whatever the host delivers (see
        _report_preview_shortfall), so a host doing 0.5 Hz would put one stamp
        in a 2 s window -- the measurement would report nothing, and the chip
        would fall back to the *target* and announce 30 Hz for a host that
        draws half a frame a second. The window therefore also follows the
        interval the loop is actually keeping.
        """
        try:
            target = float(self._target_hz)
        except (AttributeError, TypeError, ValueError):
            target = 0.0
        window = MEASURE_TICK_HZ_WINDOW_S
        if target > 0.0:
            window = max(window, MEASURE_TICK_HZ_MIN_SAMPLES / target)
        observed = float(getattr(self, "_last_tick_interval_s", 0.0) or 0.0)
        if observed > 0.0:
            window = max(window, MEASURE_TICK_HZ_MIN_SAMPLES * observed)
        return window

    def _reset_tick_pace(self) -> None:
        """Forget the measured rate (the phase or its rate is changing).

        Stamps taken at one rate describe a world that no longer exists once the
        phase switches (preview -> run) or the watchdog lowers the rate:
        mixing them would report a rate nobody is running at.
        """
        stamps = getattr(self, "_tick_stamps", None)
        if stamps is None:
            return
        with self._tick_stamps_lock:
            stamps.clear()
        # The interval belongs to the phase it was measured in: a slow preview
        # must not keep the run's measurement window stretched, or the run
        # would report a rate below the one it is actually running at.
        self._last_tick_interval_s = 0.0

    def _note_tick_pace(self) -> None:
        """Record the wall-clock time of a tick that just completed."""
        stamps = getattr(self, "_tick_stamps", None)
        if stamps is None:
            return
        now = time.perf_counter()
        window = self._measured_window_s()
        with self._tick_stamps_lock:
            if stamps:
                self._last_tick_interval_s = max(0.0, now - stamps[-1])
            stamps.append(now)
            # Keep at least MIN_SAMPLES stamps whatever their age: a host that
            # only manages 0.5 Hz has a newest stamp that is older than a 2 s
            # window by itself.
            while len(stamps) > MEASURE_TICK_HZ_MIN_SAMPLES and now - stamps[0] > window:
                stamps.popleft()

    def measured_tick_hz(self) -> float | None:
        """Ticks per wall second over the recent window, or None if unmeasurable.

        ``(n - 1) / (t_last - t_first)`` over the retained stamps: intervals, not
        ticks, because the gap between the first and the last stamp spans
        ``n - 1`` of them.
        """
        stamps = getattr(self, "_tick_stamps", None)
        if not stamps:
            return None
        with self._tick_stamps_lock:
            recent = list(stamps)
        if len(recent) < MEASURE_TICK_HZ_MIN_SAMPLES:
            return None
        span = recent[-1] - recent[0]
        if span < MEASURE_TICK_HZ_MIN_SPAN_S:
            return None
        return round((len(recent) - 1) / span, 3)

    def actual_tick_interval_seconds(self) -> float | None:
        """Mean wall-clock seconds between two ticks (1 / measured rate)."""
        hz = self.measured_tick_hz()
        if not hz:
            return None
        return round(1.0 / hz, 5)

    def _note_tick_overrun(self, elapsed: float, budget: float) -> None:
        """Count a slow tick and slow the phase down when they keep coming.

        ``preview`` and ``running`` are watched independently, because they are
        different phases at different rates: preview ticks at PREVIEW_HZ, a run
        ticks at whatever ``run.fixed_delta_seconds`` the panel posted. One
        shared flag made a flagged preview silently switch the running-phase
        watchdog off for the rest of the session -- the run then overran every
        tick without ever falling back.

        Each phase therefore has its own streak (``_preview_overruns`` /
        ``_run_overruns``) and its own flag (``preview_degraded`` /
        ``run_degraded``). A phase is judged once, on
        DEGRADE_AFTER_OVERRUNS consecutive ticks slower than
        ``budget * OVERRUN_BUDGET_FACTOR``; a fast tick resets its own streak
        and nothing else. Other states (stopped / error / created) are ignored:
        no tick is expected there.

        What happens to a slow phase afterwards differs by phase. A run lowers
        its pacing rate and re-applies the world settings, so ``fixed_delta``
        -- the *simulated* step -- really becomes 1/rate (see _degrade_rate).
        The preview lowers nothing: in synchronous mode the client's tick rate
        IS the editor's frame rate, so a floor there freezes the editor (see
        _report_preview_shortfall). Both publish the rate the loop actually
        achieves separately (``tick_hz`` / ``measured_tick_hz``) instead of
        deriving it from the step.
        """
        slow = elapsed > budget * OVERRUN_BUDGET_FACTOR
        if self.state == "preview":
            self._preview_overruns = self._preview_overruns + 1 if slow else 0
            if self._preview_overruns >= DEGRADE_AFTER_OVERRUNS and not self.preview_degraded:
                # The preview does not lower its pace -- it only says what
                # happened. See _report_preview_shortfall for why a floor here
                # would freeze the editor instead of protecting it.
                self.preview_degraded = True
                self._report_preview_shortfall(self._preview_overruns)
        elif self.state == "running":
            self._run_overruns = self._run_overruns + 1 if slow else 0
            if self._run_overruns >= DEGRADE_AFTER_OVERRUNS and not self.run_degraded:
                self.run_degraded = True
                # Never speed a run up: a run posted below the fallback rate keeps
                # its own (slower) rate, and then there is nothing to re-apply.
                self._degrade_rate(
                    "run_fallback",
                    f"运行 tick 连续 {self._run_overruns} 次超出预算，",
                    min(float(self._target_hz), RUN_FALLBACK_HZ), apply_world=True)

    def _report_preview_shortfall(self, overruns: int) -> None:
        """Say that the preview cannot sustain PREVIEW_HZ -- and stop there.

        It used to *lower* the pacing rate to a 0.5 Hz floor. In synchronous
        mode the client's tick rate IS the editor's frame rate: the simulator
        parks its game thread between client ticks, so every second the backend
        spends asleep is a second the editor does not draw. The floor
        therefore did not protect the editor, it froze it. An independent
        observer (a second carla.Client counting world.on_tick callbacks, not
        driving the world) measured the degraded preview at 0.5 Hz with a
        0.0333 s world step while the panel's own fps chip read
        "0.5 fps · 1943.6 ms" -- see
        CarlaUnreal/acceptance/20261201T210102Z-final-four.md.
        The editor was not slow, it was parked.

        Nothing has to be lowered for the editor to keep its own frame rate.
        The loop skips its sleep whenever a tick already cost more than the
        slot, so pacing at the requested rate yields min(requested, what the
        host delivers) -- the host's own rate, with no artificial idle on top.
        The watchdog's job here is to say what happened; the rate the loop
        really runs at is published as ``measured_tick_hz``.

        The world's step stays at the engine's small one (1/30 s): enlarging it
        would multiply the physics work of every tick, which is the stall this
        report names rather than cures.
        """
        measured = self.measured_tick_hz()
        if measured:
            detail = (f"预览 tick 连续 {overruns} 次超出预算，未降频，"
                      f"按实测速率运行（实测 {measured:.1f} Hz，"
                      f"目标 {PREVIEW_HZ:.1f} Hz）")
        else:
            detail = (f"预览 tick 连续 {overruns} 次超出预算，未降频"
                      f"（目标 {PREVIEW_HZ:.1f} Hz）")
        self.events.append({"t": self.sim_time, "kind": "preview_shortfall",
                            "detail": detail})
        # Deliberately not printed: nothing was lowered, so there is no state
        # change to announce on the terminal -- the operator asked for this
        # line to go away, and the event list still carries the fact (the panel
        # shows it). A run that really is slowed down still prints, because
        # there the world's step changes.

    def _degrade_rate(self, kind: str, prefix: str, applied_hz: float,
                      apply_world: bool) -> None:
        """Slow this phase down to ``applied_hz`` and say what actually happened.

        A phase's rate is not only its pacing: a synchronous world *is* its
        ``fixed_delta_seconds``, and that is the number the panel's sync chip and
        ``/sessions/current`` print. Lowering only ``_target_hz`` therefore left a
        run that stepped at 20 Hz announcing "同步模式 · 30 Hz", so a run that
        really slows down re-applies its world settings as well. Nothing else
        reads the step here: the backend subscribes to no CARLA sensor, and the
        physics substeps are recomputed by ``_set_settings``.

        Only a run degrades this way. The preview does not: a floor on its
        pace would freeze the editor instead of protecting it, so the preview
        watchdog only reports the shortfall (see _report_preview_shortfall).

        The event text follows the same rule as the rate: it reports the value
        that took effect and the one it replaced, or -- when ``min()`` kept a
        slower run at its own rate -- that nothing was lowered, so a 10 Hz run
        does not claim to have been cut to 20 Hz.
        """
        try:
            current_hz = float(self._target_hz)
        except (TypeError, ValueError):
            current_hz = 0.0
        applied_hz = float(applied_hz)
        changed = current_hz > 0.0 and applied_hz < current_hz - 1e-9
        if changed:
            detail = f"{prefix}降频到 {applied_hz:.1f} Hz（原 {current_hz:.1f} Hz）"
        else:
            detail = f"{prefix}已是 {current_hz:.1f} Hz，不再降频"
        self.events.append({"t": self.sim_time, "kind": kind, "detail": detail})
        sid = getattr(self, "id", None)
        if sid:
            print(f"[session {sid}] {detail}", flush=True)
        if not changed:
            return
        self._target_hz = applied_hz
        # Stamps taken at the old rate would keep the reported rate at the value
        # that was just given up (stamps taken at one rate describe a loop that
        # no longer exists).
        self._reset_tick_pace()
        if apply_world:
            self._apply_rate(applied_hz, kind)

    def _apply_rate(self, hz: float, kind: str) -> None:
        """Make the world step at ``hz``; a failure keeps the old step and is
        recorded instead of killing the loop.

        ``_target_hz`` has already been lowered when this runs: pacing a slow
        host correctly matters more than the label, and the next ``_reassert_sync``
        retries the world settings.
        """
        world = getattr(self, "world", None)
        if world is None:
            return
        try:
            self._set_settings(hz)
        except Exception as exc:  # noqa: BLE001  (the tick loop must survive)
            self.events.append({
                "t": round(self.sim_time, 2),
                "kind": "tick_rate_apply_error",
                "detail": f"{kind}：把固定步长改为 {hz:.1f} Hz 失败：{exc}",
            })

    def _remaining_plan_points(self) -> int | None:
        """How many plan points the agent still has queued, or None if unknown."""
        if self.agent is None:
            return None
        try:
            return len(self.agent.get_local_planner().get_plan())
        except Exception:  # noqa: BLE001
            return None

    def _at_destination(self) -> bool:
        """True when the ego is parked *because the route ended*.

        The decisive signal is the agent's own plan: the local planner pops a
        waypoint as it is reached, so an (almost) empty queue means the route is
        driven. Distance to the destination alone is not enough -- a ``loop``
        preset ends where it began, ~3 m from the spawn point on the opposite
        lane, so a radius test declared "arrived" on the first tick of every
        loop run. Distance is therefore only used as a corroborating signal
        once the queue is nearly exhausted.
        """
        if self.ego is None:
            return False
        remaining = self._remaining_plan_points()
        if remaining is not None:
            if remaining == 0:
                return True
            # a couple of points left is the planner's tail, not a detour
            if remaining <= 2 and self._destination is not None:
                try:
                    return self.ego.get_location().distance(
                        self._destination) <= ARRIVAL_RADIUS_M
                except Exception:  # noqa: BLE001
                    return False
            return False
        # No plan introspection (an agent without get_local_planner): fall back
        # to the old radius test.
        if self._destination is None:
            return False
        try:
            return self.ego.get_location().distance(self._destination) <= ARRIVAL_RADIUS_M
        except Exception:  # noqa: BLE001
            return False

    def _step_agent(self) -> None:
        if self.agent is None or self.ego is None:
            return
        try:
            control = self.agent.run_step()
            control.manual_gear_shift = False
            self.ego.apply_control(control)

            # A standing car is only a stall when something asked it to move and
            # it did not: parked at the planned end it is an arrival, and with
            # throttle 0 / brake on it is being held (red light, queue, the
            # agent's own stop). Both used to be reported as "8 s 未移动".
            velocity = self.ego.get_velocity()
            speed = math.sqrt(velocity.x ** 2 + velocity.y ** 2 + velocity.z ** 2) * 3.6
            if speed >= 0.5:
                self._stalled_ticks = 0
                # Moving again: an earlier "arrived but still rolling" does not
                # count towards the standing-still window.
                self._arrived_at_sim = None
            elif self._at_destination():
                self._stalled_ticks = 0
                if not self._arrived_reported:
                    self._arrived_reported = True
                    distance = (self.ego.get_location().distance(self._destination)
                                if self._destination is not None else float("nan"))
                    self.events.append({
                        "t": round(self.sim_time, 2),
                        "kind": "ego_arrived",
                        "detail": (f"主车走完路线计划（剩余航点 "
                                   f"{self._remaining_plan_points()}，距终点 {distance:.1f} m），"
                                   f"停车不算停滞"),
                    })
                # Arrival is not the end of the run by itself: the car is parked
                # at the destination, so nothing else will ever end it. Count the
                # simulated seconds spent standing here and let the loop finish.
                if self._arrived_at_sim is None:
                    self._arrived_at_sim = self.sim_time
                elif self.sim_time - self._arrived_at_sim >= self._arrival_stop_s:
                    self._request_auto_stop(
                        "arrived",
                        f"到达终点后静置 {self.sim_time - self._arrived_at_sim:.1f} s"
                        f"（阈值 {self._arrival_stop_s:.1f} s），自动结束本次运行")
            elif control.throttle >= 0.05:
                self._stalled_ticks += 1
            else:
                # commanded to hold, not to move
                self._stalled_ticks = 0

            stall_seconds = self._stalled_ticks / max(1.0, self._target_hz)
            if (stall_seconds > 8.0 and not self._stall_reported):
                self._stall_reported = True
                remaining = (self.ego.get_location().distance(self._destination)
                             if self._destination is not None else float("nan"))
                self.events.append({
                    "t": round(self.sim_time, 2),
                    "kind": "ego_stalled",
                    "detail": f"主车 8 s 未移动（throttle={control.throttle:.2f}, "
                              f"brake={control.brake:.2f}, 距终点 {remaining:.1f} m）",
                })
        except Exception as exc:  # noqa: BLE001
            self.state = "error"
            self.error = f"算法运行失败：{exc}"
            self.last_error = traceback.format_exc()
            self._stop_evt.set()

    # ------------------------------------------------------------------ #
    # metrics
    # ------------------------------------------------------------------ #
    def _sample_metrics(self) -> None:
        if self.ego is None:
            return
        carla = _carla()
        try:
            tf = self.ego.get_transform()
            vel = self.ego.get_velocity()
            ctrl = self.ego.get_control()
            speed = math.sqrt(vel.x ** 2 + vel.y ** 2 + vel.z ** 2) * 3.6
            row = {
                "t": round(self.sim_time, 3),
                "frame": self.tick,
                "x": round(tf.location.x, 2),
                "y": round(tf.location.y, 2),
                "z": round(tf.location.z, 2),
                "yaw": round(tf.rotation.yaw, 2),
                "speed_kmh": round(speed, 2),
                "throttle": round(ctrl.throttle, 3),
                "brake": round(ctrl.brake, 3),
                "steer": round(ctrl.steer, 3),
                # A row timed at a fallback delta because the simulator dropped
                # synchronous mode says so, instead of looking like a normal one.
                "sync_lost": int(self.sync_lost),
            }
            self.metrics.append(row)
        except Exception:  # noqa: BLE001
            pass

    def _export(self) -> None:
        out = self.output_dir
        # config.json keeps the *requested* values under their original names
        # (`fixed_delta_seconds`); beside them it records what actually ran. A
        # run that had to be degraded steps at a coarser delta than requested,
        # so a reader who only sees this file can tell the two apart. A
        # preview's fallback only stretches the tick interval, not the world
        # step, and is deliberately not counted as a run degradation.
        config = dict(self.config)
        run_cfg = config.get("run")
        requested_delta = None
        if isinstance(run_cfg, dict):
            try:
                requested_delta = float(run_cfg.get("fixed_delta_seconds"))
            except (TypeError, ValueError):
                requested_delta = None
        degraded = bool(self.run_degraded)
        # `effective_fixed_delta_seconds` is the *simulated* step the world
        # really advanced per tick -- one quantity, one name. What the loop
        # achieved in wall time is a different quantity (a run can step 0.05 s
        # per tick and still manage only 5 ticks a wall second), so it gets its
        # own fields below rather than being smuggled into this one. Prefer what
        # the world reports; fall back to the request when there is no world to
        # ask (an export before a connection, or a unit test).
        effective_delta = self._world_step_seconds()
        if effective_delta is None:
            if degraded and self._target_hz:
                effective_delta = 1.0 / float(self._target_hz)
            else:
                effective_delta = requested_delta
        if effective_delta is not None:
            effective_delta = round(effective_delta, 5)
        measured_hz = self.measured_tick_hz()
        actual_interval = self.actual_tick_interval_seconds()
        target_hz = self._target_pace_hz()
        config["effective_fixed_delta_seconds"] = effective_delta
        config["degraded"] = degraded
        # What the loop was *seen* to do, beside the step it was asked for:
        # mean wall-clock seconds between two ticks, and the same thing as a
        # rate. Null when the session was too short to measure (< 3 ticks).
        config["actual_tick_interval_seconds"] = actual_interval
        config["measured_tick_hz"] = measured_hz
        config["target_tick_hz"] = target_hz
        (out / "config.json").write_text(
            json.dumps(config, ensure_ascii=False, indent=1), encoding="utf-8")
        (out / "route.json").write_text(
            json.dumps({"waypoints": self.route_waypoints}, ensure_ascii=False, indent=1),
            encoding="utf-8")
        if self.metrics:
            keys = list(self.metrics[0].keys())
            with (out / "metrics.csv").open("w", newline="", encoding="utf-8") as fh:
                writer = csv.DictWriter(fh, fieldnames=keys)
                writer.writeheader()
                writer.writerows(self.metrics)
        (out / "events.json").write_text(
            json.dumps(self.events, ensure_ascii=False, indent=1), encoding="utf-8")
        speeds = [m["speed_kmh"] for m in self.metrics]
        summary = {
            "session_id": self.id,
            "map": self.map_name,
            "state": self.state,
            "duration_s": round(self.sim_time, 2),
            "ticks": self.tick,
            "samples": len(self.metrics),
            # Same pair as config.json: the request and what the run actually
            # stepped at. Kept here too so a summary read on its own cannot
            # mistake a degraded run for the requested pace. `..._fixed_delta`
            # is the simulated step; `actual_tick_interval_seconds` /
            # `measured_tick_hz` are the wall-clock reality beside it.
            "fixed_delta_seconds": requested_delta,
            "effective_fixed_delta_seconds": effective_delta,
            "actual_tick_interval_seconds": actual_interval,
            "measured_tick_hz": measured_hz,
            "target_tick_hz": target_hz,
            "degraded": degraded,
            "speed_kmh": {
                "avg": round(sum(speeds) / len(speeds), 2) if speeds else 0.0,
                "max": round(max(speeds), 2) if speeds else 0.0,
            },
            "events": len(self.events),
            "sync_lost": self.sync_lost,
            "sync_lost_at_s": (round(self.sim_time, 2) if self.sync_lost else None),
            "stop_reason": self.stop_reason,
            "max_duration_s": self.max_duration_s,
            "wall_clock_s": round((self.stopped_at or time.time()) -
                                  (self.started_at or self.created_at), 2),
        }
        (out / "summary.json").write_text(
            json.dumps(summary, ensure_ascii=False, indent=1), encoding="utf-8")

    # ------------------------------------------------------------------ #
    # status
    # ------------------------------------------------------------------ #
    def _capture_ego_bbox(self) -> None:
        """Cache ego bounding box (metres) for dynamic 3D inspection camera framing."""
        self._ego_bbox = None
        if self.ego is None:
            return
        try:
            bb = getattr(self.ego, "bounding_box", None)
            if bb is None:
                return
            ex = float(bb.extent.x)
            ey = float(bb.extent.y)
            ez = float(bb.extent.z)
            cz = float(bb.location.z)
            if ex > 0.2 and ey > 0.1 and ez > 0.1:
                self._ego_bbox = {
                    "ex": round(ex, 3),
                    "ey": round(ey, 3),
                    "ez": round(ez, 3),
                    "cz": round(cz, 3),
                }
        except Exception:  # noqa: BLE001
            self._ego_bbox = None

    def _read_live_ego_pose(self) -> dict | None:
        if self.ego is None:
            return None
        try:
            tf = self.ego.get_transform()
            vel = self.ego.get_velocity()
            ctrl = self.ego.get_control()
            if getattr(self, "_ego_bbox", None) is None:
                self._capture_ego_bbox()
            out = {
                "x": tf.location.x,
                "y": tf.location.y,
                "z": tf.location.z,
                "yaw": tf.rotation.yaw,
                "speed_kmh": math.sqrt(vel.x ** 2 + vel.y ** 2 + vel.z ** 2) * 3.6,
                "control": {
                    "throttle": round(ctrl.throttle, 3),
                    "brake": round(ctrl.brake, 3),
                    "steer": round(ctrl.steer, 3),
                    "hand_brake": bool(ctrl.hand_brake),
                    "gear": int(ctrl.gear),
                },
            }
            if getattr(self, "_ego_bbox", None) is not None:
                out["bbox"] = self._ego_bbox
            return out
        except Exception:  # noqa: BLE001
            return None

    def _refresh_preview_ego_pose(self) -> None:
        """Capture and cache the parked ego pose once for zero-RPC preview polls."""
        self._cached_preview_ego_pose = self._read_live_ego_pose()

    def _ego_pose(self) -> dict | None:
        if self.ego is None:
            return None
        # In async preview the ego is parked; serve the cached pose so 0.2 s
        # /sessions/current polls do zero CARLA C++ RPCs and cannot crash if
        # UE closes or restarts underneath the backend.
        if self.state == "preview":
            cached = getattr(self, "_cached_preview_ego_pose", None)
            if cached is not None:
                return dict(cached)
            pose = self._read_live_ego_pose()
            self._cached_preview_ego_pose = pose
            return dict(pose) if pose is not None else None
        return self._read_live_ego_pose()

    def detach_dead_simulator(self, reason: str = "simulator_disconnected") -> None:
        """Drop all C++ CARLA references without making RPCs to a dead simulator."""
        self._closing = True
        self._stop_evt.set()
        self._recording = False
        self._running_metrics = False
        self.ego = None
        self.world = None
        self.map = None
        self.client = None
        self.traffic = []
        self.walkers = []
        self.traffic_manager = None
        self._grp = None
        self._cached_preview_ego_pose = None
        self._fixed_delta = None
        self._requested_delta = None
        carla_bridge.clear_tick_watch(self.id)
        if self.state in ("preview", "running", "paused", "stopping"):
            self.state = "stopped"
            self.stopped_at = time.time()
            self.stop_reason = reason

    def follow_camera(self, ego: dict | None = None) -> dict | None:
        # Called from two places: status() (which already read the pose for its
        # own "ego" field) and the route camera path. Taking the pose as an
        # argument keeps the poll at three carla RPCs instead of six -- each one
        # costs a full simulator tick, which is 2 s at the 0.5 fps the heavy maps
        # run at, and that is what pushed the panel's poll past its timeout.
        if ego is None:
            ego = self._ego_pose()
        if ego is None:
            return None
        # metres -> centimetres, then a chase offset behind and above the ego
        yaw = math.radians(ego["yaw"])
        back_cm, up_cm = 1200.0, 1800.0
        return {
            "x": ego["x"] * 100.0 - math.cos(yaw) * back_cm,
            "y": ego["y"] * 100.0 - math.sin(yaw) * back_cm,
            "z": ego["z"] * 100.0 + up_cm,
            "pitch": -62.0,
            "yaw": ego["yaw"],
            "roll": 0.0,
        }

    def status(self) -> dict:
        # One locked read of the width config for the whole answer, so the two
        # px fields and the mode fields below cannot describe two different
        # configurations (a POST landing mid-answer would do exactly that).
        _route_width_cfg = _route_width_snapshot()
        # Only a preview/running session with a live synchronous mode has a
        # fixed delta to report; anything else (loading, stopped, lost) has none,
        # so the panel's sync chip has something true to print.
        delta = None
        if not self.sync_lost and self.state in ("preview", "running"):
            delta = self._fixed_delta
        # One pose read for the whole answer: the ego block and the follow camera
        # are the same three RPCs, and asking twice doubled the cost of a poll
        # exactly when the simulator was too slow to afford it.
        ego_pose = self._ego_pose()
        # Read the measurement once and derive both fields below from it: a chip
        # that polls between the two reads must not see `tick_hz` from one
        # measurement and the flag from another.
        measured_hz = self.measured_tick_hz()
        return {
            "id": self.id,
            "state": self.state,
            "error": self.error,
            # Where a failed load stopped and how long it had been running, plus
            # the ceiling in force. Added for the round-13 acceptance defect:
            # `state=error` with a bare CARLA "time-out of 30000ms" could not be
            # told apart from a broken backend, and the *step* is what says
            # whether the map load, the spawn or the settings were slow.
            # getattr: status() is also called on partially built Session objects
            # (unit tests use Session.__new__, and a status read during __init__
            # must not explode on an attribute that is set a few lines later).
            "last_error": getattr(self, "last_error", None),
            "load_timing": getattr(self, "_load_timing", None),
            # Which Traffic Manager port this session bound, and whether it had
            # to move. It is a property of this backend process, not of the
            # simulator, so it belongs in the session status: "the TM is on 8001"
            # is otherwise unanswerable from a /sessions/current read.
            "tm_port": getattr(self, "_tm_port", None),
            "tm_port_report": getattr(self, "_tm_port_report", None),
            "map": self.map_name,
            "tick": self.tick,
            "sim_time": round(self.sim_time, 3),
            "traffic": len(self.traffic),
            "traffic_detail": self._traffic_report,
            "walkers": len(self.walkers),
            "route": {
                "visible": bool(self.show_route and len(self._route_points) >= 2),
                "points": len(self._route_points),
                # True when those points are the run that just ended, kept so the
                # configuration screen can still draw the route (see
                # _release_carla). False while a live session owns the plan, and
                # after a new preset replaced it.
                "from_last_run": bool(getattr(self, "_route_from_last_run", False)),
                "draw_error": self._route_draw_error,
                # The width is screen-fixed; these let a poll show whether the
                # camera pose was real or the assumed fallback was used. The two
                # px fields now report the *live* config (default 26.0 / 12.0,
                # so the panel's readout is unchanged until an override), and
                # the mode block beside them says what the number means.
                "width_px_overview": float(_route_width_cfg["overview_px"]),
                "width_px_follow": float(_route_width_cfg["follow_px"]),
                "width_mode": _route_width_cfg["mode"],
                "width_lane_ratio": float(_route_width_cfg["lane_ratio"]),
                # Mean lane width of this session's plan, None before a plan is
                # cached; the tuner shows it so a lane_ratio setting can be read
                # in metres instead of as a bare fraction.
                "lane_width_m": (round(self._route_lane_width_avg, 3)
                                 if getattr(self, "_route_lane_width_avg", None)
                                 else None),
                "width_assumed": bool(getattr(self, "_route_width_assumed", False)),
                # World width of the racing line, in metres: a physical band on
                # the road, so unlike the px/ratio fields above it does not
                # depend on the camera. The panel turns it into centimetres and
                # renders it as-is (one clamp, in the module).
                "racing_width_m": float(_route_width_cfg.get("racing_width_m", 3.5)),
                # What that number means: "racing_width" (metres, authoritative)
                # or "lane_ratio" (ratio * lane width, opt-in). The module reads
                # this, not the shared width_mode, so a hint-width mode can never
                # silently change the racing line again.
                "racing_width_mode": str(
                    _route_width_cfg.get("racing_width_mode", "racing_width")),
                # Screen-space floor (px) the module lifts the band to in the
                # overview (> 150 m). Beside the world width because it is a
                # *rendering* fallback, not the band's width: the geometry log
                # keeps printing `width N cm` and `overview floor N cm`.
                "racing_overview_floor_px": float(
                    _route_width_cfg.get("racing_overview_floor_px", 10.0)),
                # Which renderer is painting, and whether it can eat the part
                # already driven. The panel shows both, so an operator who
                # switched to the debug line is told why the path stops
                # disappearing behind the car there. "racing" keeps the cut: the
                # racing line's own material does it, from CarProgress.
                "renderer": _route_width_cfg.get("renderer", "mesh"),
                # "The renderer can eat the driven part" -- a finished run has no
                # ego to eat with, and the configuration screen must show the
                # whole line, so this is False for a kept last-run route.
                "pacman": (_route_width_cfg.get("renderer", "mesh") in ("mesh", "racing")
                           and not getattr(self, "_route_from_last_run", False)),
                # Colour of the route, "#RRGGBB": the mesh's band tint and the
                # debug overlay's line colour, so one field covers both.
                "color": str(_route_width_cfg.get("color") or "#00EBFF"),
                # Material asset behind the band, "" for the built-in default.
                "material": str(_route_width_cfg.get("material") or ""),
                # What the agent is following, so the run can be checked against
                # the route that was configured rather than against a guess.
                "plan": {
                    "points": len(self._plan),
                    "length_m": self._plan_stats.get("length_m"),
                    "preset_waypoints": len(self.route_waypoints),
                    "unresolved_waypoints": self._plan_stats.get("unresolved_waypoints"),
                    "hops": self._plan_stats.get("hops"),
                    "walked": self._plan_stats.get("walked"),
                    "traced": self._plan_stats.get("traced"),
                    "failed": self._plan_stats.get("failed"),
                },
                "spawn": self.spawn_pose,
            },
            "preview_degraded": self.preview_degraded,
            # Slowdowns are per phase, so the status has to name which one fell
            # back; `preview_degraded` alone could not say a run had too.
            "run_degraded": self.run_degraded,
            # What the backend actually received for the algorithm, echoed back
            # verbatim: the panel posts whatever the schema declared, and this is
            # the one place that shows the round trip instead of the panel's own
            # idea of it. (What the *agent* then consumed is in the events, as
            # `agent_params` / `agent_param_unused`.)
            "algorithm": {
                "id": self.config.get("algorithm", {}).get("id"),
                "params": self.config.get("algorithm", {}).get("params") or {},
            },
            # The clock the session is *really* running at, so the panel can show
            # a live sync chip and stop showing one once the simulator has
            # dropped synchronous mode.
            "sync_mode": bool(delta is not None and delta > 0.0),
            "fixed_delta": round(delta, 5) if delta else None,
            # Ticks per wall second the loop was *observed* running at, counted
            # over the last MEASURE_TICK_HZ_WINDOW_S seconds. Not the pacing
            # target: on a host that cannot keep up those differ by 4x, and the
            # chip that printed the target contradicted the fps chip beside it.
            "tick_hz": (measured_hz if measured_hz is not None
                        else self._target_pace_hz()),
            # Is `tick_hz` above a measurement? Until the first window closes it
            # is the target standing in for one, and a reader that prints it as
            # observed (the sync chip did) states 20 Hz for a second and then
            # revises itself. The flag lets such a reader say 「测量中」 instead.
            # Absent on older backends -- those fall back to 1 / fixed_delta.
            "tick_hz_measured": measured_hz is not None,
            # The rate the loop is *aiming* at, always present, so a display can
            # print both and a reader can tell them apart (the chip does exactly
            # that when they disagree). Equal to 1 / fixed_delta for a run; for
            # a preview it is the requested rate, which the host may not reach
            # (see _report_preview_shortfall). After a degraded run the two
            # agree, because the run re-applies its world settings (see
            # _degrade_rate).
            "target_tick_hz": self._target_pace_hz(),
            # Same measurement as `tick_hz`, but None before the first window
            # exists -- `tick_hz` falls back to the target there, and a reader
            # that must not be fooled by a fallback reads this one.
            "measured_tick_hz": measured_hz,
            # Mean wall-clock seconds between two ticks (1 / measured), i.e. how
            # long a tick really took; `fixed_delta` is the *simulated* step and
            # the two are different quantities (0.05 s step, 0.187 s real).
            "actual_tick_interval_seconds": self.actual_tick_interval_seconds(),
            "sync_lost": self.sync_lost,
            "sync_lost_detail": self.sync_lost_detail,
            "sync_reasserts": self.sync_reasserts,
            "ego": ego_pose,
            "cameras": {
                "preview": self.preview_camera,
                "follow": self.follow_camera(ego_pose),
            },
            # Why the overview pose is what it is, and where the route lands in
            # it: "route" means the route's own bounds were fitted inside the
            # panel's reported free rectangle, "network" is the pre-existing
            # whole-map fallback. The projection block is computed with the same
            # function the fit uses, so a capture can be checked against these
            # pixels instead of against a reading of the picture.
            "preview_framing": getattr(self, "_preview_framing", None) or None,
            "events": len(self.events),
            "output_dir": str(self.output_dir),
            # How a run ended by itself, and the limit it was running under: the
            # panel's poll needs the state, an operator needs the reason.
            "stop_reason": self.stop_reason,
            "max_duration_s": self.max_duration_s,
            "arrival_stop_s": self._arrival_stop_s,
            "arrived": self._arrived_reported,
        }


class SessionManager:
    def __init__(self):
        self._sessions: dict[str, Session] = {}
        self._lock = threading.Lock()
        self.current_id: str | None = None

    def create(self, config: dict) -> Session:
        # Validate before the session -- and its output dir -- exists, so a bad
        # map or weather block is a clean 400 with no side effects. This runs
        # before any previous session is retired, so an invalid request never
        # costs the caller their current world.
        validate_new_session_config(config)
        previous = self.current()
        if previous is not None:
            # POST /sessions used to leave the previous record -- and its live
            # client/world/TrafficManager -- dangling while `current` moved on: a
            # zombie only preview_map cleaned up. Retire it explicitly. A running
            # one is stopped and its world resources released, so the old record
            # reads `stopped` (kept as history) with nothing live behind it.
            try:
                previous.destroy()
            except Exception:  # noqa: BLE001  (never block the new session on cleanup)
                pass
            # It ended because it was replaced, not because the operator stopped it
            # or it reached its destination. Keep an arrival/limit reason if the
            # run had already recorded one.
            if previous.stop_reason in (None, "destroyed", "manual"):
                previous.stop_reason = "superseded"
        session_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:6]
        session = Session(session_id, config)
        with self._lock:
            self._sessions[session_id] = session
            self.current_id = session_id
        return session

    def get(self, session_id: str | None = None) -> Session:
        with self._lock:
            key = session_id or self.current_id
            if not key or key not in self._sessions:
                raise SessionError("会话不存在")
            return self._sessions[key]

    def current(self) -> Session | None:
        with self._lock:
            return self._sessions.get(self.current_id) if self.current_id else None

    def all(self) -> list[dict]:
        with self._lock:
            return [s.status() for s in self._sessions.values()]

    def on_simulator_disconnected(self) -> None:
        """Detach live CARLA handles from all sessions when UE closes or restarts."""
        _replace_shared_client(None)
        with self._lock:
            sessions = list(self._sessions.values())
        for session in sessions:
            try:
                if session.state in ("preview", "running", "paused", "stopping"):
                    session.detach_dead_simulator("simulator_disconnected")
            except Exception:  # noqa: BLE001
                pass


manager = SessionManager()






