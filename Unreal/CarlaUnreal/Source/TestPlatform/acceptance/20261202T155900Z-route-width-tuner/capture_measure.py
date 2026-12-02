"""Capture and measure the route overlay at five width settings.

Not part of the delivery: this is the evidence collector that produced
measurements.md / measurements.json / api_samples.json and the five PNGs in
this directory.

One camera, parked once 120 m above the ego spawn pose looking straight down,
1280x720, fov 45 (CARLA's ``fov`` is the *horizontal* field of view). For each
of the five configurations it POSTs /route/width, waits 1.5 s (the backend
raises a redraw flag that the tick loop consumes), grabs the newest frame,
saves it, and measures the cyan overlay (ROUTE_COLOR_RGB = (0, 235, 255)) out
of ``image.raw_data`` with the standard library only.

Two width numbers are reported per frame:

* ``perpendicular_width_px`` -- ``2*area/perimeter``, direction-independent for
  a ribbon, and validated at run time against synthetic ribbons of known width
  (see ``synthetic_check`` in width_metrics.py);
* ``fixed_row_max_run`` -- the cyan run length on the same set of rows in every
  capture. Same row, same crossing angle, so the numbers scale with the ribbon
  width and can be compared directly between captures.

Reading note that matters: while the session is ``preview`` the backend derives
the overlay width from the *panel's* overview camera pose (``cameras.preview``,
676 m up), not from this sensor. ``pixels`` mode is therefore calibrated to the
panel's screen and shows up larger from a 120 m camera, while ``lane_ratio``
mode produces the same metres for any camera. That is the feature, not an
artefact.

    python capture_measure.py
"""
from __future__ import annotations

import json
import math
import pathlib
import statistics
import threading
import time
import urllib.request

import carla

import width_metrics

EV = pathlib.Path(r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal"
                  r"\Saved\route-width-tuner")
BASE = "http://127.0.0.1:8765"

CAM_W, CAM_H, CAM_FOV = 1280, 720, 45.0
CAM_HEIGHT_M = 120.0          # 12000 cm above the ego pose
SETTLE_S = 1.5
ROUTE_FOCAL_PX = 1604.6       # the backend's calibration focal length

# CARLA's fov is horizontal: ground metres per pixel straight below the camera.
M_PER_PX = 2.0 * CAM_HEIGHT_M * math.tan(math.radians(CAM_FOV / 2.0)) / CAM_W
PX_PER_M = 1.0 / M_PER_PX

STEPS = [
    ("01_pixels_26_12", {"mode": "pixels", "follow_px": 26.0,
                         "overview_px": 12.0}),
    ("02_pixels_8_4", {"mode": "pixels", "follow_px": 8.0,
                       "overview_px": 4.0}),
    ("03_pixels_60_30", {"mode": "pixels", "follow_px": 60.0,
                         "overview_px": 30.0}),
    ("04_lane_ratio_010", {"mode": "lane_ratio", "lane_ratio": 0.10}),
    ("05_lane_ratio_050", {"mode": "lane_ratio", "lane_ratio": 0.50}),
]


def http_json(path: str, payload: dict | None = None, timeout: float = 30.0):
    data = None
    headers = {"Accept": "application/json"}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    request = urllib.request.Request(
        f"{BASE}{path}", data=data, headers=headers,
        method="POST" if payload is not None else "GET")
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read().decode("utf-8")


def get_json(path: str) -> dict:
    return json.loads(http_json(path))


class FrameGrabber:
    def __init__(self, camera):
        self._camera = camera
        self._lock = threading.Lock()
        self._frames: list = []
        self._camera.listen(self._on_image)

    def _on_image(self, image) -> None:
        with self._lock:
            self._frames.append(image)

    def newest(self, want: int = 2, timeout: float = 12.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self._lock:
                if len(self._frames) >= want:
                    return self._frames[-1]
            time.sleep(0.05)
        with self._lock:
            return self._frames[-1] if self._frames else None

    def clear(self) -> None:
        with self._lock:
            self._frames.clear()

    def stop(self) -> None:
        try:
            self._camera.stop()
        except Exception:  # noqa: BLE001
            pass
        try:
            self._camera.destroy()
        except Exception:  # noqa: BLE001
            pass


def main() -> int:
    EV.mkdir(parents=True, exist_ok=True)
    log_lines: list[str] = []

    def log(message: str) -> None:
        line = f"{time.strftime('%H:%M:%S')} {message}"
        print(line, flush=True)
        log_lines.append(line)
        with (EV / "capture.log").open("a", encoding="utf-8") as handle:
            handle.write(line + "\n")

    session = get_json("/sessions/current")
    log(f"session {session.get('id')} state={session.get('state')}")
    ego = session.get("ego") or {}
    preview = (session.get("cameras") or {}).get("preview") or {}
    if ego.get("x") is not None:
        base_x, base_y = float(ego["x"]), float(ego["y"])
        base_z = float(ego.get("z") or 0.0)
        anchor = "ego"
    else:
        base_x = float(preview["x"]) / 100.0
        base_y = float(preview["y"]) / 100.0
        base_z = 0.0
        anchor = "cameras.preview"
    preview_h = float(preview["z"]) / 100.0 if preview.get("z") else None
    log(f"anchor={anchor} x={base_x:.3f} y={base_y:.3f} z={base_z:.3f}"
        f" panel_overview_height={preview_h}")
    log(f"fov {CAM_FOV:g} is horizontal -> {M_PER_PX:.5f} m/px"
        f" ({PX_PER_M:.3f} px/m) at {CAM_HEIGHT_M:g} m")

    synthetics = width_metrics.synthetic_check()
    for item in synthetics:
        log(f"synthetic ribbon {item['true_px']}px {item['orientation']}: "
            f"estimate {item['estimate_px']}px ({item['error_pct']:+}%)")

    client = carla.Client("127.0.0.1", 2000)
    client.set_timeout(20.0)
    world = client.get_world()
    log(f"connected: map={world.get_map().name}")

    blueprint = world.get_blueprint_library().find("sensor.camera.rgb")
    blueprint.set_attribute("image_size_x", str(CAM_W))
    blueprint.set_attribute("image_size_y", str(CAM_H))
    blueprint.set_attribute("fov", str(CAM_FOV))
    transform = carla.Transform(
        carla.Location(x=base_x, y=base_y, z=base_z + CAM_HEIGHT_M),
        carla.Rotation(pitch=-90.0, yaw=0.0, roll=0.0))
    camera = world.spawn_actor(blueprint, transform)
    log(f"camera spawned id={camera.id} z={base_z + CAM_HEIGHT_M:.2f} m")
    grabber = FrameGrabber(camera)

    results: list[dict] = []
    api_samples: dict = {
        "GET /route/width (before)": json.loads(http_json("/route/width"))}
    try:
        if grabber.newest(want=2, timeout=20.0) is None:
            log("FATAL: no camera frame within 20 s")
            return 2
        log("camera streaming")

        for name, body in STEPS:
            grabber.clear()
            post_doc = json.loads(http_json("/route/width", body))
            api_samples[f"POST /route/width {name}"] = post_doc
            get_doc = get_json("/route/width")
            api_samples[f"GET /route/width after {name}"] = get_doc
            log(f"{name}: POST -> mode={post_doc['mode']}"
                f" follow={post_doc['follow_px']}"
                f" overview={post_doc['overview_px']}"
                f" ratio={post_doc['lane_ratio']}"
                f" lane_width={post_doc['lane_width_m']}")

            time.sleep(SETTLE_S)
            image = grabber.newest(want=2, timeout=12.0)
            if image is None:
                log(f"{name}: FATAL no frame after POST")
                return 3
            png = EV / f"{name}.png"
            image.save_to_disk(str(png))

            mask = width_metrics.build_mask(image)
            stats = width_metrics.measure(mask)

            lane = float(get_doc.get("lane_width_m") or 3.5)
            if get_doc["mode"] == "pixels":
                thickness_m = float(get_doc["overview_px"]) * (preview_h or 0.0) \
                    / ROUTE_FOCAL_PX
                rule = "overview_px * panel_height / 1604.6"
            else:
                thickness_m = lane * float(get_doc["lane_ratio"])
                rule = "lane_width * lane_ratio"
            fixed_rows = stats.pop("fixed_row_runs")
            row_scalar = {}
            for row, runs in fixed_rows.items():
                row_scalar[row] = max(runs) if runs else 0
            stats.update({
                "step": name,
                "request": body,
                "config_mode": get_doc["mode"],
                "follow_px": get_doc["follow_px"],
                "overview_px": get_doc["overview_px"],
                "lane_ratio": get_doc["lane_ratio"],
                "lane_width_m": lane,
                "width_rule": rule,
                "drawn_thickness_m": round(thickness_m, 4),
                "expected_screen_px": round(thickness_m * PX_PER_M, 2),
                "fixed_row_max_run": row_scalar,
                "png": str(png),
                "png_bytes": png.stat().st_size,
            })
            results.append(stats)
            log(f"{name}: cyan={stats['cyan_pixels']}"
                f" perp={stats['perpendicular_width_px']}px"
                f" (expected {stats['expected_screen_px']}px)"
                f" rows={row_scalar}"
                f" thickness={thickness_m:.3f} m png={png.stat().st_size}B")
    finally:
        grabber.stop()
        time.sleep(0.5)
        api_samples["GET /route/width (after)"] = get_json("/route/width")

    by_name = {r["step"]: r for r in results}
    pixels_order = ["02_pixels_8_4", "01_pixels_26_12", "03_pixels_60_30"]
    ratio_order = ["04_lane_ratio_010", "05_lane_ratio_050"]

    def non_decreasing(seq: list[float]) -> bool:
        return all(b >= a for a, b in zip(seq, seq[1:]))

    checks = {}
    for metric in ("cyan_pixels", "perpendicular_width_px"):
        px = [by_name[n][metric] for n in pixels_order]
        rp = [by_name[n][metric] for n in ratio_order]
        checks[metric] = {
            "pixels_mode_values": px,
            "pixels_mode_monotonic": non_decreasing(px),
            "lane_ratio_values": rp,
            "lane_ratio_monotonic": non_decreasing(rp),
        }
    rows = sorted(by_name[pixels_order[0]]["fixed_row_max_run"])
    for row in rows:
        px = [by_name[n]["fixed_row_max_run"][row] for n in pixels_order]
        rp = [by_name[n]["fixed_row_max_run"][row] for n in ratio_order]
        checks[f"fixed_row_{row}_max_run"] = {
            "pixels_mode_values": px,
            "pixels_mode_monotonic": non_decreasing(px),
            "lane_ratio_values": rp,
            "lane_ratio_monotonic": non_decreasing(rp),
        }

    payload = {
        "camera": {"width": CAM_W, "height": CAM_H, "fov_horizontal": CAM_FOV,
                   "anchor": anchor, "x": round(base_x, 3),
                   "y": round(base_y, 3),
                   "z_m": round(base_z + CAM_HEIGHT_M, 3),
                   "m_per_px": round(M_PER_PX, 5),
                   "px_per_m": round(PX_PER_M, 3)},
        "panel_overview_camera_height_m": preview_h,
        "route_focal_px": ROUTE_FOCAL_PX,
        "synthetic_validations": synthetics,
        "steps": results,
        "checks": checks,
    }
    (EV / "measurements.json").write_text(
        json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    (EV / "api_samples.json").write_text(
        json.dumps(api_samples, ensure_ascii=False, indent=2), encoding="utf-8")

    table = [
        "| 档位 | 模式 | 设定 | 后端画出的厚度 m | 该厚度在 120m 相机上的预期屏宽 px "
        "| 实测垂直线宽 px (2A/P) | 青色像素数 | 固定行 y=590 最长 run px "
        "| 固定行 y=660 最长 run px |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    for r in results:
        setting = (f"{r['follow_px']:.0f}/{r['overview_px']:.0f} px"
                   if r["config_mode"] == "pixels"
                   else f"ratio {r['lane_ratio']:.2f}")
        table.append(
            f"| {r['step']} | {r['config_mode']} | {setting} "
            f"| {r['drawn_thickness_m']:.3f} "
            f"| {r['expected_screen_px']:.1f} "
            f"| {r['perpendicular_width_px']} "
            f"| {r['cyan_pixels']} "
            f"| {r['fixed_row_max_run'].get('590', '-')} "
            f"| {r['fixed_row_max_run'].get('660', '-')} |")

    lines = [
        "# 路线线宽实拍测量",
        "",
        f"- 相机：{CAM_W}x{CAM_H}，fov {CAM_FOV:g}（CARLA 的 fov 是水平视场），"
        f"锚点 {anchor}，ego 上方 {CAM_HEIGHT_M * 100:.0f} cm，pitch -90，"
        f"五档全程同一台相机",
        f"- 地面比例：{M_PER_PX:.5f} m/px（{PX_PER_M:.3f} px/m）",
        f"- 面板 overview 相机高度：{preview_h:.2f} m；pixels 模式以它为标尺"
        f"（thickness = overview_px × 676.18 / 1604.6）",
        "",
        *table,
        "",
        "## 测量方法自检（合成色带，已知宽度 37 px）",
        "",
    ]
    for item in synthetics:
        lines.append(f"- {item['orientation']}: 估计 {item['estimate_px']} px"
                     f"（误差 {item['error_pct']:+}%）")
    lines += ["", "## 单调性", ""]
    for metric, result in checks.items():
        lines.append(
            f"- {metric}: pixels 组 {result['pixels_mode_values']} -> "
            f"单调不减={result['pixels_mode_monotonic']}；"
            f"lane_ratio 组 {result['lane_ratio_values']} -> "
            f"单调不减={result['lane_ratio_monotonic']}")
    lines += [
        "",
        "青色判定：r<=90 且 g>=170 且 b>=170 且 b>=g（抗锯齿削值，故留容差）。",
        "",
        "说明：竖直线宽用 2*面积/边界计数 估计（对方向不敏感）；固定行 run "
        "长度在同一行上跨档位比较，交叉角相同，因此可直接对照。",
    ]
    (EV / "measurements.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
