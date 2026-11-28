"""Render vehicle turntables + stills with a transparent background.

Every car card gets a genuine render: spawn the blueprint, park a camera at a
three-quarter front angle, spin the car through 16 yaw steps and save a frame
per step. Frames land in data/vehicle_art_raw/vehicle_spin/<id>/NN.png with the
still at data/vehicle_art_raw/vehicle_thumbs/<id>.png. This tool does not write
the served images - postprocess_vehicle_art.py turns the raw set into
data/vehicle_spin/<id>/NN.png and data/vehicle_thumbs/<id>.png, which the backend
serves at /vehicle_spin/<blueprint>/NN.png and /vehicles/<blueprint>/thumb.png.

Three things are deliberate, because getting them wrong produced unusable art
(see Docs/BUGS-PENDING.md, B9):

* **The camera is fitted per vehicle.** The fleet spans a 4.7 m Tesla to an
  8.6 m firetruck, so one fixed distance cannot fill the frame for both - it
  crops the big ones. `fit_distance()` binary-searches the distance at which the
  car's oriented bounding box (an outer bound of its silhouette) reaches the
  target fraction of the frame across all 16 angles.

* **The camera is low and three-quarter front, not high oblique.** A high
  angle spends most of the frame on asphalt and flattens the car. The camera
  sits at ~35% of the car's height above its centre, 38 degrees off the nose.

* **Frames are only taken after auto-exposure has settled.** This build's
  `sensor.camera.rgb` has no `exposure_compensation` attribute (setting it is a
  silent no-op), so exposure is whatever eye adaptation converges to. A brand
  new camera starts from a default exposure and overshoots for the first frames:
  capturing immediately produced the blown-out white Tesla and the crushed-plus-
  blown Charger. `WARMUP_FRAMES` captures are discarded first, and the still is
  taken after that warm-up rather than from the first raw frame.

The camera pose and the per-vehicle envelope are written to
data/vehicle_art_raw/framing.json, which postprocess_vehicle_art.py reads to
prove its mask never covers a car pixel.

    python tools/render_vehicle_turntable.py --frames 16
"""
from __future__ import annotations

import argparse
import io
import json
import math
import sys
import time
from pathlib import Path

import carla
import numpy as np
from PIL import Image

# The mask geometry lives in the postprocessor; import it so the renderer fits
# the car inside exactly the area that tool will make fully opaque. Keeping one
# definition is what makes "nothing is clipped" a guarantee rather than a hope.
import postprocess_vehicle_art as art

OUT_ROOT = Path(__file__).resolve().parents[1] / "backend" / "data" / "vehicle_spin"
STILL_DIR = Path(__file__).resolve().parents[1] / "backend" / "data" / "vehicle_thumbs"
RAW_DIR = Path(__file__).resolve().parents[1] / "backend" / "data" / "vehicle_art_raw"
FRAMING_FILE = RAW_DIR / "framing.json"

# The renderer writes the pristine frames into the raw tree and never into the
# served paths: postprocess_vehicle_art.py is the only thing that produces the
# served images, so the whole pipeline stays reproducible from the raw set.
RAW_SPIN = RAW_DIR / "vehicle_spin"
RAW_STILLS = RAW_DIR / "vehicle_thumbs"

DEFAULT_VEHICLES = [
    "vehicle.tesla.model3",
    "vehicle.lincoln.mkz",
    "vehicle.ue4.audi.tt",
    "vehicle.ue4.mercedes.ccc",
    "vehicle.nissan.patrol",
    "vehicle.dodge.charger",
    "vehicle.mini.cooper",
    "vehicle.kia.niro",
    "vehicle.fuso.mitsubishi",
    "vehicle.taxi.ford",
    "vehicle.ue4.ford.mustang",
    "vehicle.ue4.chevrolet.impala",
    "vehicle.ue4.ford.crown",
    "vehicle.sprinter.mercedes",
    "vehicle.ambulance.ford",
    "vehicle.dodgecop.charger",
    "vehicle.carlacola.actors",
    "vehicle.firetruck.actors",
]

# Camera geometry, in the car's own frame.
BEARING_DEG = 38.0        # off the nose: a three-quarter front view
HEIGHT_FRACTION = 0.35    # camera height above the car's centre, x body height
FOV = 36.0

# The car may occupy at most this much of the frame, over every yaw angle. Kept
# below 1.0 so the silhouette always keeps clear of the mask edge.
TARGET_WIDTH = 0.68
TARGET_HEIGHT = 0.78

# Extra clearance between the car's envelope and the mask's opaque edge, in
# pixels. The envelope is the car's oriented box, so this covers the corners the
# box rounds off as well as any mask feathering.
MASK_CLEARANCE_PX = 4

# Frames thrown away before the first kept capture: auto-exposure overshoots for
# the first few captures of a new camera (carla.Camera.SpawnCameraCuts).
WARMUP_FRAMES = 14


class Grabber:
    def __init__(self) -> None:
        self.image = None
        self.serial = 0

    def __call__(self, image) -> None:
        self.image = image
        self.serial += 1


def wait_frame(grabber: Grabber, previous: int, timeout: float = 5.0) -> int:
    deadline = time.time() + timeout
    while grabber.serial <= previous and time.time() < deadline:
        time.sleep(0.02)
    return grabber.serial


def spawn_points_for(world, preferred, limit: int = 8):
    """Preferred spawn point first, then outward - leftovers can block one."""
    points = world.get_map().get_spawn_points()
    if not points:
        return [preferred]
    ordered = sorted(points, key=lambda p: p.location.distance(preferred.location))
    return ordered[:limit]


def camera_local(bb, distance: float) -> carla.Location:
    """Camera offset in the car's frame: low, three-quarter front."""
    bearing = math.radians(BEARING_DEG)
    height = bb.location.z + HEIGHT_FRACTION * 2.0 * bb.extent.z
    return carla.Location(
        x=bb.location.x + distance * math.cos(bearing),
        y=bb.location.y - distance * math.sin(bearing),
        z=height,
    )


def camera_view(spot, bb, distance: float):
    """Camera transform in world space, aimed at the box centre."""
    local = camera_local(bb, distance)
    cam_world = spot.transform(local)
    target = spot.transform(carla.Location(x=bb.location.x, y=bb.location.y, z=bb.location.z))
    direction = target - cam_world
    yaw = math.degrees(math.atan2(direction.y, direction.x))
    pitch = math.degrees(math.atan2(direction.z, math.hypot(direction.x, direction.y)))
    return carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0)), local, yaw, pitch


def projected_obb(bb, view, car_transform, width: int, height: int):
    """Frame bounds of the car's oriented box, at one turntable angle.

    `view` is the camera transform and `car_transform` the car's world transform
    for that angle, so this projects exactly the box the camera will render.
    Returns (x0, y0, x1, y1) in pixels, or None if a corner is behind the camera.
    """
    focal = (width * 0.5) / math.tan(math.radians(FOV) * 0.5)
    inv = np.array(view.get_inverse_matrix(), dtype=np.float64).reshape(4, 4)
    us, vs = [], []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                corner = carla.Location(
                    x=bb.location.x + sx * bb.extent.x,
                    y=bb.location.y + sy * bb.extent.y,
                    z=bb.location.z + sz * bb.extent.z)
                world = car_transform.transform(corner)
                v = inv @ np.array([world.x, world.y, world.z, 1.0])
                if v[0] <= 1e-3:
                    return None
                us.append(width * 0.5 + focal * (v[1] / v[0]))
                vs.append(height * 0.5 - focal * (v[2] / v[0]))
    return min(us), min(vs), max(us), max(vs)


def envelope(bb, view, spot, frames: int, width: int, height: int):
    """Worst-case frame bounds over every turntable angle."""
    x0 = y0 = float("inf")
    x1 = y1 = float("-inf")
    for i in range(frames):
        angle = 360.0 * i / frames
        car_tf = carla.Transform(
            spot.location,
            carla.Rotation(pitch=0.0, yaw=spot.rotation.yaw + angle, roll=0.0))
        box = projected_obb(bb, view, car_tf, width, height)
        if box is None:
            return None
        x0 = min(x0, box[0]); y0 = min(y0, box[1])
        x1 = max(x1, box[2]); y1 = max(y1, box[3])
    return x0, y0, x1, y1


def fit_distance(bb, spot, frames: int, width: int, height: int) -> float:
    """Closest distance at which the car sits inside the mask's opaque area.

    Size alone is not enough: a car can be the right width yet sit off-centre
    and run out of the plate on one side (that is how the Coca-Cola truck ended
    up clipped). Nor is an axis-aligned inset enough, because the mask's corners
    are rounded. So this tests the actual mask: the car's whole measured
    envelope, over all 16 angles, must land on pixels whose alpha is a full 255.

    That is the same criterion tools/verify_art.py re-checks afterwards, so the
    renderer and the verifier cannot disagree about what "not clipped" means.
    """
    mask = np.asarray(art.rounded_rect_mask((width, height)))
    pad = MASK_CLEARANCE_PX

    lo, hi = 2.0, 80.0
    best = hi
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        view, _, _, _ = camera_view(spot, bb, mid)
        box = envelope(bb, view, spot, frames, width, height)
        if box is None:
            lo = mid
            continue
        x0 = max(0, int(np.floor(box[0])) - pad)
        y0 = max(0, int(np.floor(box[1])) - pad)
        x1 = min(width - 1, int(np.ceil(box[2])) + pad)
        y1 = min(height - 1, int(np.ceil(box[3])) + pad)
        opaque = bool((mask[y0:y1 + 1, x0:x1 + 1] == 255).all())
        fits = (opaque and
                (box[2] - box[0]) / width <= TARGET_WIDTH and
                (box[3] - box[1]) / height <= TARGET_HEIGHT)
        if fits:
            best = mid
            hi = mid
        else:
            lo = mid
    return best


def png_bytes(image: Image.Image) -> bytes:
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def render_vehicle(world, blueprint_id: str, spot, frames: int, size, framing: dict,
                   stills_only: bool = False) -> int:
    library = world.get_blueprint_library()
    try:
        blueprint = library.find(blueprint_id)
    except IndexError:
        return 0
    vehicle = None
    used_spot = spot
    for candidate in spawn_points_for(world, spot):
        vehicle = world.try_spawn_actor(blueprint, candidate)
        if vehicle is not None:
            used_spot = candidate
            break
    if vehicle is None:
        return 0
    spot = used_spot
    vehicle.set_simulate_physics(False)
    time.sleep(0.25)

    bb = vehicle.bounding_box
    width, height = size
    distance = fit_distance(bb, spot, frames, width, height)
    view, local, yaw, pitch = camera_view(spot, bb, distance)

    camera_bp = library.find("sensor.camera.rgb")
    camera_bp.set_attribute("image_size_x", str(width))
    camera_bp.set_attribute("image_size_y", str(height))
    camera_bp.set_attribute("fov", str(FOV))
    # NB: this build's sensor.camera.rgb exposes no exposure_compensation
    # attribute, so exposure cannot be biased from here. It is left to eye
    # adaptation and simply allowed to settle before anything is saved.
    camera = world.try_spawn_actor(camera_bp, view)
    if camera is None:
        vehicle.destroy()
        return 0

    grabber = Grabber()
    camera.listen(grabber)

    out_dir = RAW_SPIN / blueprint_id
    out_dir.mkdir(parents=True, exist_ok=True)
    RAW_STILLS.mkdir(parents=True, exist_ok=True)
    if not stills_only:
        # stills_only must not touch the spin tree: the still is angle 0, so a
        # stills-only run cannot produce the other 15 frames and would leave a
        # half-written spin set behind
        for old in out_dir.glob("*.png"):
            old.unlink()

    serial = 0
    boxes = []
    try:
        # Let eye adaptation converge on this camera before the first kept frame.
        serial = wait_frame(grabber, serial)
        for _ in range(WARMUP_FRAMES):
            serial = wait_frame(grabber, serial)

        written = 0
        for index in range(frames):
            angle = 360.0 * index / frames
            car_tf = carla.Transform(
                spot.location,
                carla.Rotation(pitch=0.0, yaw=spot.rotation.yaw + angle, roll=0.0))
            vehicle.set_transform(car_tf)
            # the visible paint area changes with the angle, so let exposure
            # re-settle instead of keeping a frame from the transition
            serial = wait_frame(grabber, serial)
            serial = wait_frame(grabber, serial)
            if grabber.image is None:
                continue
            frame = grabber.image
            raw = bytes(frame.raw_data)
            if len(raw) < frame.width * frame.height * 4:
                continue
            photo = Image.frombytes("RGBA", (frame.width, frame.height), raw).convert("RGB")
            if not stills_only:
                (out_dir / f"{index:02d}.png").write_bytes(png_bytes(photo))
            if index == 0:
                (RAW_STILLS / f"{blueprint_id}.png").write_bytes(png_bytes(photo))
            boxes.append(list(projected_obb(bb, view, car_tf, width, height) or []))
            written += 1
    finally:
        camera.stop()
        camera.destroy()
        vehicle.destroy()

    if boxes:
        xs0 = [b[0] for b in boxes if b]
        ys0 = [b[1] for b in boxes if b]
        xs1 = [b[2] for b in boxes if b]
        ys1 = [b[3] for b in boxes if b]
        framing[blueprint_id] = {
            "distance_m": round(distance, 3),
            "camera_local": [round(local.x, 3), round(local.y, 3), round(local.z, 3)],
            "yaw_deg": round(yaw, 2),
            "pitch_deg": round(pitch, 2),
            "fov": FOV,
            "width": width,
            "height": height,
            "envelope_px": [round(min(xs0), 2), round(min(ys0), 2),
                            round(max(xs1), 2), round(max(ys1), 2)],
            "frames": boxes,
        }
    return written


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=2000)
    parser.add_argument("--frames", type=int, default=16)
    parser.add_argument("--width", type=int, default=288)
    parser.add_argument("--height", type=int, default=162)
    parser.add_argument("--vehicles", nargs="*", default=None)
    parser.add_argument("--framing-out", default=None,
                        help="write framing.json here instead of beside the raw art")
    parser.add_argument("--stills-only", action="store_true",
                        help="write only the raw stills; leave the spin frames alone")
    args = parser.parse_args(argv)

    client = carla.Client(args.host, args.port)
    client.set_timeout(30.0)
    world = client.get_world()
    # A test session may have left the world in synchronous mode; nobody ticks it
    # then, so sensors never deliver. Rendering needs a free-running world.
    settings = world.get_settings()
    if settings.synchronous_mode or settings.fixed_delta_seconds:
        print("world was synchronous - switching to asynchronous for the shoot")
        settings.synchronous_mode = False
        settings.fixed_delta_seconds = 0.0
        world.apply_settings(settings)
        time.sleep(0.5)

    previous = world.get_weather()
    shoot = carla.WeatherParameters()
    # overcast-but-sunlit: enough directional light to shape the body, enough
    # cloud to keep white paint off the highlight shoulder
    shoot.sun_altitude_angle = 26.0
    shoot.sun_azimuth_angle = 130.0
    shoot.cloudiness = 55.0
    shoot.fog_density = 0.0
    shoot.fog_distance = 0.0
    shoot.fog_falloff = 0.0
    shoot.wetness = 0.0
    shoot.precipitation = 0.0
    shoot.precipitation_deposits = 0.0
    shoot.mie_scattering_scale = 0.03
    shoot.rayleigh_scattering_scale = 0.02
    world.set_weather(shoot)
    time.sleep(0.8)

    OUT_ROOT.mkdir(parents=True, exist_ok=True)
    RAW_SPIN.mkdir(parents=True, exist_ok=True)
    spawn_points = world.get_map().get_spawn_points()
    if not spawn_points:
        print("no spawn points", file=sys.stderr)
        return 3
    spot = spawn_points[len(spawn_points) // 2]

    vehicles = args.vehicles or DEFAULT_VEHICLES
    framing: dict = {}
    total = 0
    for blueprint_id in vehicles:
        count = render_vehicle(world, blueprint_id, spot, args.frames,
                               (args.width, args.height), framing,
                               stills_only=args.stills_only)
        total += count
        info = framing.get(blueprint_id)
        if info:
            env = info["envelope_px"]
            print(f"  {blueprint_id}: {count} frames, d={info['distance_m']:.2f} m, "
                  f"envelope x[{env[0]:.0f},{env[2]:.0f}] y[{env[1]:.0f},{env[3]:.0f}]")
        else:
            print(f"  {blueprint_id}: {count} frames")

    world.set_weather(previous)

    target = Path(args.framing_out) if args.framing_out else FRAMING_FILE
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(framing, indent=2, sort_keys=True), encoding="utf-8")
    print(f"{total} frames into {RAW_SPIN}")
    print(f"framing written to {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
