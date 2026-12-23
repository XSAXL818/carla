# -*- coding: utf-8 -*-
"""Capture 6 real CARLA 3D simulation static thumbnails for Runtime HUD.

Replaces the wireframe schematics under:
  Content/TestPlatform/UI/Holo/ViewThumbs/T_ViewThumb_<Key>.png

Matches the exact runtime camera poses in TestPlatformModule.cpp and card
aspect ratio in RuntimeHudWidget.cpp (172x92 -> 2x Retina 344x184 PNGs,
supersampled at 688x368 and LANCZOS-downsampled).

Usage:
  $env:UE_ENGINE_ROOT = "G:\\Epic\\EpicApps\\UE_5.8_Carla"
  & "C:\\SoftWare\\MiniConda\\envs\\chat_carla\\python.exe" render_view_thumbs.py
"""

from __future__ import annotations

import argparse
import math
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageEnhance

import carla


# ------------------------------------------------------------------ paths ----
def find_project_root(start: str) -> str | None:
    cur = os.path.abspath(start)
    for _ in range(10):
        if os.path.isdir(os.path.join(cur, "Source", "TestPlatform")):
            return cur
        parent = os.path.dirname(cur)
        if parent == cur:
            break
        cur = parent
    return None


HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = find_project_root(HERE) or os.path.abspath(
    os.path.join(HERE, "..", "..", "..", "..", "..")
)
WORK_ROOT = os.path.abspath(
    os.environ.get("HOLO_ROOT") or os.path.join(PROJECT_ROOT, "Saved", "holo")
)
DEFAULT_OUT_DIR = os.path.join(
    PROJECT_ROOT, "Content", "TestPlatform", "UI", "Holo", "ViewThumbs"
)


def engine_root() -> str:
    for var in ("UE_ENGINE_ROOT", "TESTPLATFORM_UE_ENGINE"):
        val = os.environ.get(var)
        if val:
            return os.path.abspath(val)
    raise RuntimeError(
        "UE_ENGINE_ROOT (or TESTPLATFORM_UE_ENGINE) is not set. "
        "Pass --engine-root or set UE_ENGINE_ROOT."
    )


# -------------------------------------------------------------- constants ----
DEFAULT_PORT = 2030
DEFAULT_MAP = "Town10HD"
OUT_W, OUT_H = 344, 184   # 2x Retina for 172x92 UMG card
SHOT_W, SHOT_H = 688, 368 # 2x supersample for crisp downsampling
CHAMFER = 10


# ---------------------------------------------------------------- helpers ----
def port_open(port: int, host: str = "127.0.0.1", timeout: float = 1.0) -> bool:
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def project_editor_pids() -> list[int]:
    script = (
        "Get-CimInstance Win32_Process -Filter \"Name='UnrealEditor.exe'\" | "
        f"Where-Object {{ $_.CommandLine -like '*{PROJECT_ROOT}*' }} | "
        "ForEach-Object { $_.ProcessId }"
    )
    for shell in ("pwsh", "powershell"):
        try:
            out = subprocess.run(
                [shell, "-NoProfile", "-Command", script],
                capture_output=True,
                text=True,
                timeout=30,
            )
            pids = [
                int(line.strip())
                for line in (out.stdout or "").splitlines()
                if line.strip().isdigit()
            ]
            return pids
        except (OSError, subprocess.SubprocessError):
            continue
    return []


def kill_tree(pid: int) -> None:
    try:
        subprocess.run(
            ["taskkill", "/F", "/T", "/PID", str(pid)],
            capture_output=True,
            text=True,
            timeout=60,
        )
    except (OSError, subprocess.SubprocessError):
        pass


def wait_world(client: carla.Client, expect: str, timeout: float = 300.0) -> carla.World:
    deadline = time.time() + timeout
    last = -1
    stable = 0
    while time.time() < deadline:
        try:
            world = client.get_world()
            name = world.get_map().name
            count = len(world.get_actors())
        except Exception:
            time.sleep(1.0)
            continue
        if expect.lower() in name.lower():
            if count == last and count > 0:
                stable += 1
                if stable >= 2:
                    return world
            else:
                stable = 0
            last = count
        time.sleep(1.0)
    raise RuntimeError(f"Timed out waiting for map {expect}")


def rel_transform(
    base_tf: carla.Transform,
    forward: float = 0.0,
    right: float = 0.0,
    up: float = 0.0,
    pitch: float = 0.0,
    yaw: float = 0.0,
    roll: float = 0.0,
) -> carla.Transform:
    fwd = base_tf.get_forward_vector()
    rgt = base_tf.get_right_vector()
    upv = base_tf.get_up_vector()
    loc = carla.Location(
        x=base_tf.location.x + fwd.x * forward + rgt.x * right + upv.x * up,
        y=base_tf.location.y + fwd.y * forward + rgt.y * right + upv.y * up,
        z=base_tf.location.z + fwd.z * forward + rgt.z * right + upv.z * up,
    )
    rot = carla.Rotation(
        pitch=pitch,
        yaw=base_tf.rotation.yaw + yaw,
        roll=roll,
    )
    return carla.Transform(loc, rot)


def chamfer_polygon(w: int, h: int, c: int) -> list[tuple[int, int]]:
    return [
        (c, 0),
        (w - 1 - c, 0),
        (w - 1, c),
        (w - 1, h - 1 - c),
        (w - 1 - c, h - 1),
        (c, h - 1),
        (0, h - 1 - c),
        (0, c),
    ]


def apply_holo_finish(img: Image.Image, chamfer: int = CHAMFER) -> Image.Image:
    """Resize to 344x184, add subtle scanlines, bottom veil, chamfer & border."""
    if img.size != (OUT_W, OUT_H):
        img = img.resize((OUT_W, OUT_H), Image.LANCZOS)
    rgba = img.convert("RGBA")

    # Gentle bottom fade veil (UMG LabelVeil handles the darkest text bar)
    veil = Image.new("RGBA", (OUT_W, OUT_H), (0, 0, 0, 0))
    vpx = veil.load()
    start_y = int(OUT_H * 0.56)
    for y in range(start_y, OUT_H):
        t = (y - start_y) / max(1, OUT_H - 1 - start_y)
        alpha = int(135 * (t ** 1.35))
        scan = 12 if (y % 4 == 0) else 0
        val = min(165, alpha + scan)
        for x in range(OUT_W):
            vpx[x, y] = (4, 11, 22, val)
    # Very faint tactical scanlines across upper scene
    for y in range(0, start_y, 4):
        for x in range(OUT_W):
            vpx[x, y] = (34, 211, 238, 9)
    rgba = Image.alpha_composite(rgba, veil)

    # Apply subtle 45-degree chamfer mask
    mask = Image.new("L", (OUT_W, OUT_H), 0)
    ImageDraw.Draw(mask).polygon(chamfer_polygon(OUT_W, OUT_H, chamfer), fill=255)
    out = Image.new("RGBA", (OUT_W, OUT_H), (0, 0, 0, 0))
    out.paste(rgba, (0, 0), mask)

    # Crisp 1px cyan inner hairline border
    ImageDraw.Draw(out).polygon(
        chamfer_polygon(OUT_W, OUT_H, chamfer),
        outline=(34, 211, 238, 120),
    )
    return out


def image_luma(img: Image.Image) -> float:
    arr = np.asarray(img.convert("RGB"), dtype=np.float32)
    return float((0.299 * arr[:, :, 0] + 0.587 * arr[:, :, 1] + 0.114 * arr[:, :, 2]).mean())


def bgra_to_rgb_image(carla_img: carla.Image) -> Image.Image:
    raw = np.frombuffer(bytes(carla_img.raw_data), dtype=np.uint8)
    arr = raw.reshape((carla_img.height, carla_img.width, 4))
    return Image.fromarray(arr[:, :, 2::-1].copy(), mode="RGB")


def tick_wait(world: carla.World, count: int = 1) -> None:
    for _ in range(count):
        world.tick()


def capture_rgb(
    world: carla.World,
    tf: carla.Transform,
    fov: float,
    width: int = SHOT_W,
    height: int = SHOT_H,
    warmup: int = 24,
) -> Image.Image:
    bp = world.get_blueprint_library().find("sensor.camera.rgb")
    bp.set_attribute("image_size_x", str(width))
    bp.set_attribute("image_size_y", str(height))
    bp.set_attribute("fov", str(fov))
    if bp.has_attribute("enable_postprocess_effects"):
        bp.set_attribute("enable_postprocess_effects", "true")
    if bp.has_attribute("motion_blur_intensity"):
        bp.set_attribute("motion_blur_intensity", "0.0")
    cam = world.spawn_actor(bp, tf)
    latest: dict[str, carla.Image | None] = {"img": None}

    def _on_img(frame: carla.Image) -> None:
        latest["img"] = frame

    cam.listen(_on_img)
    try:
        for _ in range(warmup):
            world.tick()
        deadline = time.time() + 10.0
        while latest["img"] is None and time.time() < deadline:
            world.tick()
            time.sleep(0.02)
        if latest["img"] is None:
            raise RuntimeError("RGB camera produced no frame")
        return bgra_to_rgb_image(latest["img"])
    finally:
        cam.stop()
        cam.destroy()
        world.tick()


def capture_seg(
    world: carla.World,
    tf: carla.Transform,
    fov: float = 100.0,
    width: int = SHOT_W,
    height: int = SHOT_H,
    warmup: int = 6,
) -> Image.Image:
    bp = world.get_blueprint_library().find("sensor.camera.semantic_segmentation")
    bp.set_attribute("image_size_x", str(width))
    bp.set_attribute("image_size_y", str(height))
    bp.set_attribute("fov", str(fov))
    cam = world.spawn_actor(bp, tf)
    latest: dict[str, carla.Image | None] = {"img": None}

    def _on_img(frame: carla.Image) -> None:
        latest["img"] = frame

    cam.listen(_on_img)
    try:
        for _ in range(warmup):
            world.tick()
        deadline = time.time() + 10.0
        while latest["img"] is None and time.time() < deadline:
            world.tick()
            time.sleep(0.02)
        if latest["img"] is None:
            raise RuntimeError("Semantic segmentation camera produced no frame")
        frame = latest["img"]
        frame.convert(carla.ColorConverter.CityScapesPalette)
        img = bgra_to_rgb_image(frame)
        return ImageEnhance.Contrast(img).enhance(1.06)
    finally:
        cam.stop()
        cam.destroy()
        world.tick()


def capture_lidar_image(
    world: carla.World,
    ego_tf: carla.Transform,
    width: int = SHOT_W,
    height: int = SHOT_H,
    cam_back: float = 16.0,
    cam_up: float = 14.0,
    cam_pitch: float = -38.0,
    cam_fov: float = 90.0,
) -> Image.Image:
    """Capture real CARLA ray_cast LiDAR and project onto a dark tactical view."""
    sensor_up = 2.1
    sensor_tf = rel_transform(ego_tf, forward=0.0, up=sensor_up)

    bp = world.get_blueprint_library().find("sensor.lidar.ray_cast")
    for attr, val in [
        ("channels", "32"),
        ("range", "50.0"),
        ("points_per_second", "180000"),
        ("rotation_frequency", "10.0"),
        ("upper_fov", "10.0"),
        ("lower_fov", "-30.0"),
        ("noise_stddev", "0.0"),
    ]:
        if bp.has_attribute(attr):
            bp.set_attribute(attr, val)
    lidar = world.spawn_actor(bp, sensor_tf)

    chunks: list[np.ndarray] = []

    def _on_lidar(meas: carla.LidarMeasurement) -> None:
        pts = np.frombuffer(bytes(meas.raw_data), dtype=np.float32).reshape((-1, 4))
        if pts.shape[0] > 0:
            chunks.append(pts.copy())

    lidar.listen(_on_lidar)
    try:
        # fixed_delta_seconds=0.05 & rotation_frequency=10 Hz -> 2 ticks = 1 sweep.
        # Accumulate ~6 ticks for a lush, dense 360-degree scan cloud.
        for _ in range(7):
            world.tick()
            time.sleep(0.01)
    finally:
        lidar.stop()
        lidar.destroy()
        world.tick()

    if not chunks:
        raise RuntimeError("LiDAR produced no points")
    all_pts = np.concatenate(chunks, axis=0)
    print(f"[LiDAR] collected {all_pts.shape[0]} raw points", flush=True)

    # Convert LiDAR sensor-local points (x=fwd, y=right, z=up) to ego-local coords
    # where road ground is ~z=0.
    ego_pts = all_pts[:, :3].copy()
    ego_pts[:, 2] += sensor_up
    # Slight vertical offset so we can ignore ego-roof self-hits near origin
    dist_xy = np.hypot(ego_pts[:, 0], ego_pts[:, 1])
    keep = dist_xy > 1.8
    ego_pts = ego_pts[keep]

    # Projection camera in ego-local space: (-cam_back, 0, cam_up), pitch=-38 deg
    cam_pos = np.array([-cam_back, 0.0, cam_up], dtype=np.float64)
    pitch_rad = math.radians(cam_pitch)
    cp, sp = math.cos(pitch_rad), math.sin(pitch_rad)
    # Camera basis vectors in ego-local coords (x=fwd, y=right, z=up)
    c_fwd = np.array([cp, 0.0, sp], dtype=np.float64)
    c_rgt = np.array([0.0, 1.0, 0.0], dtype=np.float64)
    c_up = np.array([-sp, 0.0, cp], dtype=np.float64)
    focal = (width * 0.5) / math.tan(math.radians(cam_fov) * 0.5)

    def proj(pts_xyz: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        rel = pts_xyz - cam_pos[None, :]
        depth = rel @ c_fwd
        u = width * 0.5 + focal * ((rel @ c_rgt) / np.maximum(depth, 1e-3))
        v = height * 0.5 - focal * ((rel @ c_up) / np.maximum(depth, 1e-3))
        return u, v, depth

    # Deep obsidian tactical canvas with faint radial glow near ego
    canvas = Image.new("RGB", (width, height), (4, 11, 22))
    arr = np.asarray(canvas, dtype=np.uint8).copy()
    draw_bg = ImageDraw.Draw(canvas)

    # Project subtle ground range rings (10, 20, 30, 40 m) on z=0.05
    angles = np.linspace(0.0, 2.0 * math.pi, 145)
    for r, alpha_rgb in [
        (10.0, (20, 96, 128)),
        (20.0, (16, 76, 108)),
        (30.0, (12, 56, 84)),
        (40.0, (9, 40, 62)),
    ]:
        ring = np.stack(
            [r * np.cos(angles), r * np.sin(angles), np.full_like(angles, 0.05)],
            axis=1,
        )
        ru, rv, rd = proj(ring)
        seg: list[tuple[float, float]] = []
        for i in range(len(angles)):
            if rd[i] > 0.5 and -200 <= ru[i] <= width + 200 and -200 <= rv[i] <= height + 200:
                seg.append((float(ru[i]), float(rv[i])))
            else:
                if len(seg) > 1:
                    draw_bg.line(seg, fill=alpha_rgb, width=1)
                seg = []
        if len(seg) > 1:
            draw_bg.line(seg, fill=alpha_rgb, width=1)

    # Subtle forward heading ray
    ray_pts = np.array([[0.0, 0.0, 0.05], [38.0, 0.0, 0.05]], dtype=np.float64)
    ru, rv, rd = proj(ray_pts)
    if rd[0] > 0.5 and rd[1] > 0.5:
        draw_bg.line([(ru[0], rv[0]), (ru[1], rv[1])], fill=(24, 118, 150), width=1)

    arr = np.asarray(canvas, dtype=np.uint8).copy()

    # Project points and sort back-to-front so foreground structures win
    u, v, depth = proj(ego_pts.astype(np.float64))
    z_vals = ego_pts[:, 2]
    valid = (depth > 1.0) & (u >= 0) & (u < width) & (v >= 0) & (v < height)
    u = u[valid].astype(np.int32)
    v = v[valid].astype(np.int32)
    depth = depth[valid]
    z_vals = z_vals[valid]

    order = np.argsort(-depth)
    u, v, z_vals, depth = u[order], v[order], z_vals[order], depth[order]

    # Color ramp by height above ground (matches tactical holo palette)
    colors = np.zeros((z_vals.shape[0], 3), dtype=np.uint8)
    m_ground = z_vals < 0.35
    m_low = (z_vals >= 0.35) & (z_vals < 2.2)
    m_mid = (z_vals >= 2.2) & (z_vals < 5.5)
    m_high = z_vals >= 5.5
    colors[m_ground] = (28, 128, 224)  # deep electric blue ground rings
    colors[m_low] = (72, 232, 255)     # vivid cyan vehicles/curbs
    colors[m_mid] = (45, 212, 185)     # mint-teal facades/trees
    colors[m_high] = (245, 168, 32)    # warm amber tall buildings

    # Subtle depth brightening for near points
    atten = np.clip(1.18 - depth / 75.0, 0.45, 1.0)[:, None]
    colors = np.clip(colors.astype(np.float32) * atten, 0, 255).astype(np.uint8)

    # Splatter 2x2 pixels (or 3x3 for mid-high structures) for crisp visibility after 2x downsample
    for dx in (0, 1):
        for dy in (0, 1):
            uu = np.clip(u + dx, 0, width - 1)
            vv = np.clip(v + dy, 0, height - 1)
            arr[vv, uu] = colors
    # Emphasize vehicle / obstacle returns
    hi_mask = m_low | m_high
    uh, vh, ch = u[hi_mask], v[hi_mask], colors[hi_mask]
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            if dx == 0 and dy == 0:
                continue
            uu = np.clip(uh + dx, 0, width - 1)
            vv = np.clip(vh + dy, 0, height - 1)
            arr[vv, uu] = ch

    out = Image.fromarray(arr, mode="RGB")
    draw_fg = ImageDraw.Draw(out)

    # Draw crisp glowing ego vehicle bounding box at origin
    ego_box = np.array(
        [
            [2.3, -1.0, 0.25],
            [2.3, 1.0, 0.25],
            [-2.3, 1.0, 0.25],
            [-2.3, -1.0, 0.25],
        ],
        dtype=np.float64,
    )
    bu, bv, bd = proj(ego_box)
    if np.all(bd > 0.5):
        poly = [(float(bu[i]), float(bv[i])) for i in range(4)]
        draw_fg.polygon(poly, fill=(14, 72, 104), outline=(224, 248, 255))
        # Forward chevron nose highlight
        draw_fg.line([poly[0], poly[1]], fill=(103, 232, 249), width=3)

    return out


def pick_best_spawn(world: carla.World) -> carla.Transform:
    """Pick an urban avenue spawn point with clear 3RD and BEV sightlines."""
    carla_map = world.get_map()
    spawns = carla_map.get_spawn_points()
    best_tf = spawns[0]
    best_score = -1e9
    for idx, tf in enumerate(spawns):
        wp = carla_map.get_waypoint(tf.location, project_to_road=True)
        if wp is None or wp.is_junction:
            continue
        # Require unobstructed rays from 3RD (back 19m, up 16m) and BEV (up 58m)
        cam_3rd = rel_transform(tf, forward=-19.0, up=16.0).location
        cam_bev = rel_transform(tf, up=58.0).location
        target = tf.location + carla.Location(z=1.2)
        if world.cast_ray(cam_3rd, target):
            continue
        if world.cast_ray(cam_bev, target):
            continue
        # Prefer straight road with clear forward sightline and adjacent lane
        nxts = wp.next(25.0)
        if not nxts:
            continue
        yaw_diff = abs((nxts[0].transform.rotation.yaw - tf.rotation.yaw + 180.0) % 360.0 - 180.0)
        score = 100.0 - yaw_diff * 2.0
        if wp.get_left_lane() is not None and wp.get_left_lane().lane_type == carla.LaneType.Driving:
            score += 20.0
        if wp.get_right_lane() is not None and wp.get_right_lane().lane_type == carla.LaneType.Driving:
            score += 20.0
        # Check if junction lies 25-60m ahead (makes SEG/1ST/BEV much richer)
        far_wp = wp.next(42.0)
        if far_wp and far_wp[0].is_junction:
            score += 25.0
        # Slight preference for Town10HD downtown avenue (mid indices)
        if score > best_score:
            best_score = score
            best_tf = tf
            print(f"[spawn] candidate #{idx} score={score:.1f} loc=({tf.location.x:.1f},{tf.location.y:.1f})", flush=True)
    print(f"[spawn] selected score={best_score:.1f} loc=({best_tf.location.x:.1f},{best_tf.location.y:.1f}) yaw={best_tf.rotation.yaw:.1f}", flush=True)
    return best_tf


def spawn_traffic(world: carla.World, ego_tf: carla.Transform) -> list[carla.Actor]:
    """Spawn 4 nearby parked/cruising-pose vehicles for rich, realistic framing."""
    bp_lib = world.get_blueprint_library()
    carla_map = world.get_map()
    ego_wp = carla_map.get_waypoint(ego_tf.location, project_to_road=True)

    specs = [
        # (model, paint_rgb, lane_rel, dist_ahead)
        ("vehicle.audi.a2", "220,226,232", "same", 14.0),
        ("vehicle.lincoln.mkz_2020", "185,36,42", "left", 9.0),
        ("vehicle.bmw.grandtourer", "32,88,168", "right", -7.0),
        ("vehicle.dodge.charger_2020", "232,168,28", "left", -12.0),
    ]
    # Alternative models in case a blueprint isn't present in this build
    fallback_models = [
        "vehicle.tesla.model3",
        "vehicle.nissan.patrol",
        "vehicle.mini.cooper_s",
        "vehicle.mercedes.coupe",
    ]
    spawned: list[carla.Actor] = []
    for i, (model, paint, lane_rel, dist) in enumerate(specs):
        wp = ego_wp
        if lane_rel == "left":
            cand = ego_wp.get_left_lane()
            if cand and cand.lane_type == carla.LaneType.Driving:
                wp = cand
        elif lane_rel == "right":
            cand = ego_wp.get_right_lane()
            if cand and cand.lane_type == carla.LaneType.Driving:
                wp = cand
        nxt_list = wp.next(dist) if dist >= 0 else wp.previous(-dist)
        if not nxt_list:
            continue
        tf = nxt_list[0].transform
        tf.location.z += 0.35
        # Keep vehicles facing same traffic direction if we hopped into an oncoming lane
        yaw_diff = abs((tf.rotation.yaw - ego_tf.rotation.yaw + 180.0) % 360.0 - 180.0)
        if lane_rel in ("left", "right") and yaw_diff > 90.0:
            # Fine for oncoming traffic, leave its native direction!
            pass

        bp = None
        for m in (model, fallback_models[i % len(fallback_models)]):
            matches = bp_lib.filter(m)
            if matches:
                bp = matches[0]
                break
        if bp is None:
            continue
        if bp.has_attribute("color"):
            bp.set_attribute("color", paint)
        actor = world.try_spawn_actor(bp, tf)
        if actor is not None:
            spawned.append(actor)
            print(f"[traffic] spawned {actor.type_id} at ({tf.location.x:.1f},{tf.location.y:.1f})", flush=True)
    return spawned


def build_4ch_composite(world: carla.World, ego_tf: carla.Transform) -> Image.Image:
    """Capture 4 real surround RGB cameras and stitch into a 2x2 grid."""
    tile_w, tile_h = SHOT_W // 2, SHOT_H // 2
    cam_specs = [
        ("FRONT", rel_transform(ego_tf, forward=2.2, up=1.45, pitch=-6.0, yaw=0.0), 105.0),
        ("REAR",  rel_transform(ego_tf, forward=-2.2, up=1.45, pitch=-8.0, yaw=180.0), 105.0),
        ("LEFT",  rel_transform(ego_tf, forward=0.2, right=-1.1, up=1.35, pitch=-8.0, yaw=-90.0), 105.0),
        ("RIGHT", rel_transform(ego_tf, forward=0.2, right=1.1, up=1.35, pitch=-8.0, yaw=90.0), 105.0),
    ]
    grid = Image.new("RGB", (SHOT_W, SHOT_H), (4, 11, 22))
    coords = [(0, 0), (tile_w, 0), (0, tile_h), (tile_w, tile_h)]
    for (label, tf, fov), (ox, oy) in zip(cam_specs, coords):
        tile = capture_rgb(world, tf, fov=fov, width=tile_w, height=tile_h, warmup=22)
        print(f"[4CH:{label}] luma={image_luma(tile):.1f}", flush=True)
        grid.paste(tile, (ox, oy))
    # Crisp 2px cyan cross dividers
    d = ImageDraw.Draw(grid)
    d.line([(tile_w, 0), (tile_w, SHOT_H)], fill=(34, 211, 238), width=3)
    d.line([(0, tile_h), (SHOT_W, tile_h)], fill=(34, 211, 238), width=3)
    return grid


# -------------------------------------------------------------------- main ----
def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Capture 6 real CARLA 3D view thumbnails")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--map", default=DEFAULT_MAP)
    ap.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    ap.add_argument("--scratch-dir", default=None)
    ap.add_argument("--engine-root", default=None)
    ap.add_argument("--timeout", type=float, default=300.0)
    ap.add_argument("--attach", action="store_true")
    args = ap.parse_args(argv)

    os.makedirs(args.out_dir, exist_ok=True)
    os.makedirs(WORK_ROOT, exist_ok=True)
    if args.scratch_dir:
        os.makedirs(args.scratch_dir, exist_ok=True)

    eng = args.engine_root or engine_root()
    exe = os.path.join(eng, "Engine", "Binaries", "Win64", "UnrealEditor.exe")
    uproject = os.path.join(PROJECT_ROOT, "CarlaUnreal.uproject")
    log = os.path.join(WORK_ROOT, "view_thumbs.log")

    proc = None
    spawned: list[carla.Actor] = []
    world: carla.World | None = None
    orig_settings = None

    try:
        if not args.attach:
            running = project_editor_pids()
            if running:
                print(f"UnrealEditor already running for this project: {running}", file=sys.stderr)
                return 4
            cmd = [
                exe,
                uproject,
                f"/Game/Carla/Maps/{args.map}_Opt",
                "-game",
                "-windowed",
                "-ResX=480",
                "-ResY=270",
                "-nosound",
                f"-carla-rpc-port={args.port}",
                f"-ABSLOG={log}",
            ]
            print("launching simulator:", " ".join(cmd), flush=True)
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            deadline = time.time() + args.timeout
            while time.time() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError(f"Simulator exited early ({proc.returncode}), log={log}")
                if port_open(args.port):
                    break
                time.sleep(1.0)
            else:
                raise RuntimeError(f"Timed out waiting for RPC port {args.port}, log={log}")
            print(f"simulator rpc port {args.port} is up", flush=True)

        client = carla.Client("127.0.0.1", args.port)
        client.set_timeout(120.0)
        deadline = time.time() + args.timeout
        while True:
            try:
                ver = client.get_server_version()
                print(f"connected to CARLA server {ver}", flush=True)
                break
            except Exception:
                if time.time() > deadline:
                    raise
                time.sleep(1.0)

        world_name = f"{args.map}_Opt"
        world = wait_world(client, world_name, timeout=args.timeout)
        orig_settings = world.get_settings()
        settings = world.get_settings()
        settings.synchronous_mode = True
        settings.fixed_delta_seconds = 0.05
        world.apply_settings(settings)

        # Bright crisp noon lighting
        weather = carla.WeatherParameters.ClearNoon
        weather.sun_altitude_angle = 55.0
        weather.cloudiness = 10.0
        world.set_weather(weather)
        tick_wait(world, 6)

        # Spawn ego vehicle (vibrant emerald-cyan Tesla matching live cockpit aesthetic)
        ego_tf = pick_best_spawn(world)
        ego_tf.location.z += 0.35
        bp_lib = world.get_blueprint_library()
        ego_bp = bp_lib.find("vehicle.tesla.model3")
        if ego_bp.has_attribute("color"):
            ego_bp.set_attribute("color", "32,212,132")
        ego = world.spawn_actor(ego_bp, ego_tf)
        spawned.append(ego)

        # Spawn surrounding traffic vehicles
        spawned.extend(spawn_traffic(world, ego_tf))

        # Let vehicles settle on asphalt, then freeze physics for rock-steady shots
        tick_wait(world, 12)
        for act in spawned:
            act.set_simulate_physics(False)
        tick_wait(world, 2)
        ego_tf = ego.get_transform()
        print(
            f"[ego] settled at ({ego_tf.location.x:.2f},{ego_tf.location.y:.2f},{ego_tf.location.z:.2f}) "
            f"yaw={ego_tf.rotation.yaw:.2f}",
            flush=True,
        )

        # 1) 3RD Chase View (matches TestPlatformModule.cpp case 0)
        tf_3rd = rel_transform(ego_tf, forward=-19.0, up=16.0, pitch=-36.0)
        raw_3rd = capture_rgb(world, tf_3rd, fov=95.0, warmup=24)
        print(f"[3RD] luma={image_luma(raw_3rd):.1f}", flush=True)
        apply_holo_finish(raw_3rd).save(os.path.join(args.out_dir, "T_ViewThumb_3RD.png"))

        # 2) 1ST Driver View (matches case 1 cabin interior; also save windshield fallback to scratch)
        tf_1st = rel_transform(ego_tf, forward=0.15, right=-0.36, up=1.22, pitch=-4.0)
        raw_1st = capture_rgb(world, tf_1st, fov=95.0, warmup=24)
        print(f"[1ST] luma={image_luma(raw_1st):.1f}", flush=True)
        apply_holo_finish(raw_1st).save(os.path.join(args.out_dir, "T_ViewThumb_1ST.png"))

        if args.scratch_dir:
            tf_1st_fb = rel_transform(ego_tf, forward=2.05, up=1.40, pitch=-4.0)
            raw_1st_fb = capture_rgb(world, tf_1st_fb, fov=95.0, warmup=24)
            print(f"[1ST_fallback] luma={image_luma(raw_1st_fb):.1f}", flush=True)
            apply_holo_finish(raw_1st_fb).save(
                os.path.join(args.scratch_dir, "T_ViewThumb_1ST_windshield_fallback.png")
            )

        # 3) BEV Top-Down View (matches case 2; also save closer 38m fallback in scratch)
        tf_bev = rel_transform(ego_tf, up=58.0, pitch=-89.5, yaw=0.0)
        raw_bev = capture_rgb(world, tf_bev, fov=75.0, warmup=24)
        print(f"[BEV] luma={image_luma(raw_bev):.1f}", flush=True)
        apply_holo_finish(raw_bev).save(os.path.join(args.out_dir, "T_ViewThumb_BEV.png"))

        if args.scratch_dir:
            tf_bev_fb = rel_transform(ego_tf, up=36.0, pitch=-89.5, yaw=0.0)
            raw_bev_fb = capture_rgb(world, tf_bev_fb, fov=75.0, warmup=22)
            print(f"[BEV_36m_fallback] luma={image_luma(raw_bev_fb):.1f}", flush=True)
            apply_holo_finish(raw_bev_fb).save(
                os.path.join(args.scratch_dir, "T_ViewThumb_BEV_36m_fallback.png")
            )

        # 4) 4CH Surround 2x2 Composite
        raw_4ch = build_4ch_composite(world, ego_tf)
        apply_holo_finish(raw_4ch).save(os.path.join(args.out_dir, "T_ViewThumb_PIP.png"))

        # 5) LiDAR real sensor.lidar.ray_cast tactical overview
        raw_lidar = capture_lidar_image(world, ego_tf)
        print(f"[LiDAR] luma={image_luma(raw_lidar):.1f}", flush=True)
        apply_holo_finish(raw_lidar).save(os.path.join(args.out_dir, "T_ViewThumb_LiDAR.png"))

        # 6) SEG Semantic Segmentation (CityScapesPalette, matches case 5)
        tf_seg = rel_transform(ego_tf, forward=2.1, up=1.6, pitch=-6.0)
        raw_seg = capture_seg(world, tf_seg, fov=100.0)
        print(f"[SEG] luma={image_luma(raw_seg):.1f}", flush=True)
        apply_holo_finish(raw_seg).save(os.path.join(args.out_dir, "T_ViewThumb_SEG.png"))

        print(f"DONE: wrote 6 thumbnails to {args.out_dir}", flush=True)
        return 0
    finally:
        for act in spawned:
            try:
                act.destroy()
            except Exception:
                pass
        if world is not None and orig_settings is not None:
            try:
                world.apply_settings(orig_settings)
            except Exception:
                pass
        if proc is not None:
            print(f"stopping simulator (pid {proc.pid})", flush=True)
            kill_tree(proc.pid)
            try:
                proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    sys.exit(main())
