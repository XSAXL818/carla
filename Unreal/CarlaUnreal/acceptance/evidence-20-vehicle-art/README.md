# Evidence — vehicle card art re-render (B9)

Before/after, measurements, and the scripts used to produce them.

## What was wrong (three separate defects, all in the capture path)

1. **Exposure was never actually controlled.** `render_vehicle_turntable.py`
   set `exposure_compensation`, `exposure_max_bright` and `exposure_min_bright`
   behind `if camera_bp.has_attribute(...)` guards. In this build
   `sensor.camera.rgb` exposes **none** of those attributes, so every guard was
   false and the settings were silent no-ops. Exposure was whatever eye
   adaptation did on its own.

2. **The still was captured before exposure converged.** The old loop spawned a
   camera and took a frame immediately per angle, so spin frame `00` — which is
   *also* the card's still — came from the first, un-settled capture. Measured
   on a live server, frame 00 is 2.5x darker than the settled frames and its
   histogram is split (p50 43.8, p95 194.5: crushed shadows and blown
   highlights at once). Frames 04+ are settled and well exposed. This is exactly
   the reported symptom — white Tesla with no paint detail, crushed-and-blown
   Charger — and it is why only the stills looked wrong while the hover spin
   looked acceptable.

3. **The camera was too high, too far, and one-size-fits-all.** The fixed
   offset `(6.6, -5.2, 2.6)` put the camera 2.6 m up and 8.4 m out at a 12°
   down-angle: a high oblique view with the car at ~1/3 of the frame width and
   most of the frame spent on asphalt.

4. **The ellipse mask was smaller than the car.** `ELLIPSE_RADII=(0.42, 0.40)`
   at `ELLIPSE_CENTER=(0.47, 0.62)` allows only ~38 px of half-height at the
   car's front/rear wheel line, while a car filling the card needs ~57 px — so
   it cut the nose and tail off.

## The fixes

* `tools/render_vehicle_turntable.py`
  * Discards `WARMUP_FRAMES = 14` captures before the first kept frame, and two
    more per angle, so every saved frame is in the settled exposure regime.
  * `fit_distance()` binary-searches a **per-vehicle** camera distance (the
    fleet spans a 4.7 m Tesla to an 8.6 m firetruck; one fixed distance either
    crops the big ones or shrinks the small ones).
  * Camera is now low and three-quarter front: 38° off the nose, at ~35% of body
    height above the car's centre, aimed at the box centre.
  * Writes the pristine frames into `data/vehicle_art_raw/` only, plus
    `framing.json` recording each car's measured worst-case envelope.
  * The containment test uses the **actual mask** (not an axis-aligned inset),
    so rounded corners cannot clip a car.

* `tools/postprocess_vehicle_art.py`
  * Replaces the ellipse with a **soft rounded rectangle** (signed-distance
    mask: exactly 255 across the plate, 0 at the frame edge).
  * Reads `framing.json` and **refuses to write** an image whose car envelope is
    not fully opaque — the guarantee is enforced, not asserted.
  * Derives everything from `vehicle_art_raw/`, so the served set is
    reproducible from the raw set alone.
  * Zeroes colour where alpha is 0 (invisible on the card) — this is what keeps
    files in the 34–67 KB band instead of ~76 KB.

* `tools/verify_art.py` (new) — independent numeric re-check, the same criterion
  the renderer fits to.

## Numbers

| check | result |
|---|---|
| stills | 18 files, 1,117,996 bytes (59–63 KB each) |
| spin frames | 288 files, 17,698,378 bytes |
| alpha == 255 across every car's measured envelope | 18/18, min 255 |
| still identical to spin frame 00 | 18/18 |
| silhouette centre drift across 16 frames | 0.0 px (x and y) for all 18 |
| blown-out pixels inside the car (worst frame) | 1.39 % (Tesla), all others < 1.1 % |
| crushed pixels inside the car (worst frame) | 2.86 % (Charger), all others < 2.2 % |

Car envelopes (worst case over all 16 angles, in 288x162 px). The mask's
fully-opaque region begins 18 px from each edge, but its corners are rounded, so
the authoritative check is per-pixel alpha over the envelope, not a rectangle
comparison — that is what `verify_art.py` does, and it reports min alpha **255**
for all 18 vehicles:

```
vehicle                        envelope x        y       min px to opaque edge
vehicle.carlacola.actors       [ 54, 233]  [ 36,139]    5  (bottom; alpha still 255)
vehicle.sprinter.mercedes      [ 49, 239]  [ 37,139]    5  (bottom; alpha still 255)
vehicle.firetruck.actors       [ 44, 239]  [ 39,137]    7
vehicle.fuso.mitsubishi        [ 38, 234]  [ 46,129]   15
vehicle.ambulance.ford         [ 41, 237]  [ 47,127]   17
vehicle.kia.niro               [ 46, 242]  [ 47,127]   17
...                            (the rest have >= 21 px)
vehicle.ue4.chevrolet.impala   [ 46, 242]  [ 56,115]   28
```

For the three tall vehicles the envelope comes within 5–7 px of the nominal
inset, at its bottom edge where the silhouette is narrow; at those pixels the
mask is still fully opaque (the rounded corners are far away in x), which is why
the per-pixel check passes. No car pixel anywhere sits on alpha < 255.

## Files here

* `before/` — the shipped art as it was (stills, spin, and the old raw set).
* `after/compare-vehicle.tesla.model3.png`, `after/compare-vehicle.dodge.charger.png`
  — stacked before/after on the card's plate colour.
* `after/final-stills-on-plate.png` — four final stills composited on the plate.
* `after/verify.json` — the full per-vehicle numeric report.
* `after/new-*.png` — 4-frame montages of the new renders.
* `after/cal-*-grid.png` — the camera/pose candidates that were measured before
  one was chosen.
* `probe_framing.py`, `probe_loop.py`, `probe_silhouette.py`, `probe_isolate.py`,
  `calibrate.py`, `sweep_angles.py`, `fit_camera.py` — the measurement scripts.
