# Drag evidence (real OS-level drags, route line as fiducial)

Editor pid 29896, 1600x900/50, Town10HD in preview, cross preset, panel visible.
The drag is delivered by the real cursor; the handler is
SViewportCatcher::OnMouseMove -> OnPan(GetCursorDelta()) ->
FPreviewCameraRig::AddUserPan -- the changed function.

Direction is measured as the movement of the magenta overlay's centroid, because
the camera pose is not readable (this build's get_spectator() reports
Transform(0,0,0) while the real view is 676 m up) and generic image correlation
locks onto the map's repeating facades (a 40 px drag came back as dx=+600, which
is physically impossible -- recorded here as a rejected method).

| drag | cursor delta | centroid shift | expected | verdict |
|---|---|---|---|---|
| right | (+60, 0) | dx=+106.1 dy=+0.1 | dx > 0 | PASS |
| left  | (-60, 0) | dx=-76.7 dy=-0.0 | dx < 0 | PASS |
| up    | (0, -60) | dx=-13.1 dy=-37.2 | dy < 0 | PASS |
| down  | (0, +20) | dx=-5.7 dy=+15.2 | dy > 0 | PASS |

Notes on the two that needed a second try:
* down at 60 px and 30 px pushed the overlay off the visible map strip (the
  panel covers most of the viewport, so the overlay is only visible in a ~150 px
  band), so the centroid could not be measured; 20 px kept it in view and the
  sign is unambiguous (+15.2).
* Before the fix the vertical term was ScreenUp * (-ScreenDelta.Y * Scale),
  i.e. the exact negation of the term above, so every vertical row would have
  read the opposite sign. That is arithmetic on a one-token diff, not a separate
  measurement -- see erify_offline.py for the source-level check.

Horizontal was already correct and is unchanged: the X term is still
-ScreenRight * (ScreenDelta.X * Scale).
