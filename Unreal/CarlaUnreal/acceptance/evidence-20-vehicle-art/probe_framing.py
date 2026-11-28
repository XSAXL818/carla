"""Measure how a candidate camera frames a vehicle, without guessing.

Spawns one vehicle, puts an RGB + instance-segmentation camera at a candidate
pose, grabs frames, and reports:

  * the car's pixel bounding box, from the segmentation mask when that works and
    from the projected oriented bounding box otherwise
  * how much of the frame width / height the car covers
  * luminance stats inside the car mask (blown-out / crushed detection)
  * the projected oriented bounding-box corners (a guaranteed outer bound of
    the silhouette, mirrors aside) for mask-clipping checks

    python probe_framing.py --vehicle vehicle.tesla.model3 --save out.png
"""
from __future__ import annotations

import argparse
import math
import time

import carla
import numpy as np


class Grabber:
    def __init__(self) -> None:
        self.image = None
        self.serial = 0

    def __call__(self, image) -> None:
        self.image = image
        self.serial += 1


def wait_frames(grabber: Grabber, count: int, timeout: float = 8.0) -> int:
    target = grabber.serial + count
    deadline = time.time() + timeout
    while grabber.serial < target and time.time() < deadline:
        time.sleep(0.02)
    return grabber.serial


def rgb_array(image) -> np.ndarray:
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    bgra = raw.reshape(image.height, image.width, 4)
    return bgra[:, :, 2::-1].astype(np.float32)


def seg_mask(image, actor_id: int) -> np.ndarray | None:
    """Instance-segmentation mask for one actor id, or None if undecodable."""
    raw = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    bgra = raw.reshape(image.height, image.width, 4).astype(np.uint32)
    # CARLA packs the object id in the first two channels (little endian)
    packed = bgra[:, :, 0] | (bgra[:, :, 1] << 8)
    mask = packed == actor_id
    if mask.sum() < 32:
        # try the R/G pair instead (channel order differs between builds)
        packed = bgra[:, :, 2] | (bgra[:, :, 1] << 8)
        alt = packed == actor_id
        if alt.sum() > mask.sum():
            mask = alt
    return mask if mask.sum() >= 32 else None


def project_box(corners_world, width, height, fov, cam_transform):
    """Project world points into pixel coordinates for a pinhole camera."""
    inv = np.array(cam_transform.get_inverse_matrix(), dtype=np.float64).reshape(4, 4)
    pts = []
    focal = (width * 0.5) / math.tan(math.radians(fov) * 0.5)
    for p in corners_world:
        v = inv @ np.array([p[0], p[1], p[2], 1.0], dtype=np.float64)
        qx, qy, qz = v[0], v[1], v[2]
        # CARLA camera looks down +X, +Y right, +Z up
        if qx <= 1e-3:
            continue
        u = width * 0.5 + focal * (qy / qx)
        vp = height * 0.5 - focal * (qz / qx)
        pts.append((u, vp))
    return pts


def main(argv=None) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2000)
    ap.add_argument("--vehicle", default="vehicle.tesla.model3")
    ap.add_argument("--distance", type=float, default=7.0)
    ap.add_argument("--height", type=float, default=1.6)
    ap.add_argument("--lateral", type=float, default=-4.0)
    ap.add_argument("--pitch", type=float, default=0.0)
    ap.add_argument("--target-z", type=float, default=0.8)
    ap.add_argument("--fov", type=float, default=32.0)
    ap.add_argument("--exposure", default=None, help="exposure_compensation, or 'none'")
    ap.add_argument("--warm", type=int, default=6, help="frames to discard before measuring")
    ap.add_argument("--width", type=int, default=288)
    ap.add_argument("--height-px", type=int, default=162)
    ap.add_argument("--save", default=None)
    args = ap.parse_args(argv)

    client = carla.Client(args.host, args.port)
    client.set_timeout(30.0)
    world = client.get_world()

    settings = world.get_settings()
    if settings.synchronous_mode:
        settings.synchronous_mode = False
        settings.fixed_delta_seconds = 0.0
        world.apply_settings(settings)
        time.sleep(0.5)

    lib = world.get_blueprint_library()
    spots = world.get_map().get_spawn_points()
    spot = spots[len(spots) // 2]

    bp = lib.find(args.vehicle)
    vehicle = None
    for cand in sorted(spots, key=lambda p: p.location.distance(spot.location))[:6]:
        vehicle = world.try_spawn_actor(bp, cand)
        if vehicle is not None:
            spot = cand
            break
    if vehicle is None:
        print("spawn failed")
        return 2

    cams = []
    try:
        vehicle.set_simulate_physics(False)
        time.sleep(0.3)

        local = carla.Location(x=args.distance, y=args.lateral, z=args.height)
        cam_world = spot.transform(local)
        target = spot.transform(carla.Location(x=0.0, z=args.target_z))
        d = target - cam_world
        yaw = math.degrees(math.atan2(d.y, d.x))
        pitch = math.degrees(math.atan2(d.z, math.hypot(d.x, d.y))) + args.pitch
        pose = carla.Transform(cam_world, carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))

        def make(kind):
            b = lib.find(kind)
            b.set_attribute("image_size_x", str(args.width))
            b.set_attribute("image_size_y", str(args.height_px))
            if kind == "sensor.camera.rgb":
                b.set_attribute("fov", str(args.fov))
                if args.exposure and args.exposure != "none" and b.has_attribute("exposure_compensation"):
                    b.set_attribute("exposure_compensation", args.exposure)
            c = world.try_spawn_actor(b, pose)
            if c is not None:
                cams.append(c)
            return c

        rgb_cam = make("sensor.camera.rgb")
        seg_cam = make("sensor.camera.instance_segmentation")
        if rgb_cam is None:
            print("rgb spawn failed")
            return 3
        rg = Grabber()
        rgb_cam.listen(rg)
        sg = None
        if seg_cam is not None:
            sg = Grabber()
            seg_cam.listen(sg)

        wait_frames(rg, args.warm)
        if sg:
            wait_frames(sg, args.warm)
        wait_frames(rg, 2)
        if sg:
            wait_frames(sg, 2)

        if rg.image is None:
            print("no image")
            return 4

        rgb = rgb_array(rg.image)
        mask = seg_mask(sg.image, vehicle.id) if (sg and sg.image) else None

        # projected oriented bounding box (outer bound of the silhouette)
        bb = vehicle.bounding_box
        vt = vehicle.get_transform()
        corners = []
        for sx in (-1, 1):
            for sy in (-1, 1):
                for sz in (-1, 1):
                    p = bb.location + carla.Location(x=sx * bb.extent.x, y=sy * bb.extent.y, z=sz * bb.extent.z)
                    w = vt.transform(p)
                    corners.append((w.x, w.y, w.z))
        proj = project_box(corners, args.width, args.height_px, args.fov, rgb_cam.get_transform())
        pu = [p[0] for p in proj]
        pv = [p[1] for p in proj]

        print(f"vehicle {args.vehicle}  map {world.get_map().name}")
        print(f"  pose   d={args.distance} h={args.height} lat={args.lateral} "
              f"pitch+={args.pitch} fov={args.fov} exposure={args.exposure}")
        print(f"  proj   bbox x[{min(pu):.1f},{max(pu):.1f}] y[{min(pv):.1f},{max(pv):.1f}] "
              f"w={(max(pu)-min(pu))/args.width*100:.1f}% h={(max(pv)-min(pv))/args.height_px*100:.1f}%")
        print(f"  proj   centre ({(min(pu)+max(pu))/2/args.width*100:.1f}%, "
              f"{(min(pv)+max(pv))/2/args.height_px*100:.1f}%)")

        lum = 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]
        if mask is not None:
            inside = lum[mask]
            ys, xs = np.nonzero(mask)
            print(f"  seg    {int(mask.sum())} px bbox x[{xs.min()},{xs.max()}] y[{ys.min()},{ys.max()}] "
                  f"w={(xs.max()-xs.min()+1)/args.width*100:.1f}% h={(ys.max()-ys.min()+1)/args.height_px*100:.1f}%")
            print(f"  lum    mean {inside.mean():.1f} p50 {np.percentile(inside,50):.1f} "
                  f"p95 {np.percentile(inside,95):.1f} blown {(inside>=250).mean()*100:.1f}% "
                  f"crushed {(inside<=5).mean()*100:.1f}%")
        else:
            print("  seg    undecodable - using projected box only")
            print(f"  lum    frame mean {lum.mean():.1f} p50 {np.percentile(lum,50):.1f} "
                  f"blown {(rgb>=250).mean()*100:.1f}%")

        if args.save:
            from PIL import Image
            Image.fromarray(rgb.astype(np.uint8)).save(args.save)
            if mask is not None:
                over = rgb.astype(np.uint8).copy()
                over[mask] = (over[mask] * 0.35 + np.array([255, 40, 40]) * 0.65).astype(np.uint8)
                Image.fromarray(over).save(args.save.replace(".png", "-seg.png"))
            print("  saved  ", args.save)
    finally:
        for c in cams:
            try:
                c.stop()
                c.destroy()
            except Exception:
                pass
        try:
            vehicle.destroy()
        except Exception:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
