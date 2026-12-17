# -*- coding: utf-8 -*-
# 给座舱"车辆卡片"渲染车辆旋转 flipbook 素材。
#
# 座舱每台车要有一张能转的卡片，素材是一条横向 flipbook：
# 24 帧首尾相接，每帧 246x98（座舱车辆槽是 123.4x49 设计像素，翻一倍）。
#
# 做法：把模拟器拉起来（和 render_map_shots.py 同一个 UnrealEditor -game 路径），
# 在路面上 spawn 一台车，架一台相机绕车转一圈（车不动、相机转，
# 相对运动等价于车在转台上转），每帧同时抓 RGB + 语义分割两张图，
# 用语义 tag 把车抠出来，非车像素 alpha 置 0（背景透明，座舱自己的深色底透出来），
# 24 格横排拼成 5904x98 的长条。
#
# 语义 tag 用的是本 fork 的 carla.CityObjectLabel —— 老版 CARLA 的
# map.get_tag_info 在这个 fork 里根本没有，tag 值写在语义图的 R 通道里。
#
# 路径全部走环境变量 / 相对脚本位置推导，脚本里不写死任何机器绝对路径：
#   UE_ENGINE_ROOT / TESTPLATFORM_UE_ENGINE  UE 引擎根目录
#   HOLO_ROOT        工作目录，默认 <工程根>/Saved/holo
#   产物目录          <HOLO_ROOT>/shots/vehicles
#
#   & "<conda>/envs/chat_carla/python.exe" render_vehicle_shots.py
import argparse, json, math, os, socket, subprocess, sys, time, traceback

import numpy as np
from PIL import Image, ImageFilter
from scipy import ndimage

import carla

# ---------------------------------------------------------------- paths ----
def find_project_root(start):
    """向上找带 Source/TestPlatform 的目录，那就是工程根（CarlaUnreal）。"""
    cur = os.path.abspath(start)
    for _ in range(10):
        if os.path.isdir(os.path.join(cur, 'Source', 'TestPlatform')):
            return cur
        parent = os.path.dirname(cur)
        if parent == cur:
            break
        cur = parent
    return None

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = find_project_root(HERE) or os.path.abspath(
    os.path.join(HERE, '..', '..', '..', '..', '..'))
ROOT = os.path.abspath(os.environ.get('HOLO_ROOT')
                       or os.path.join(PROJECT_ROOT, 'Saved', 'holo'))

def engine_root():
    """UE 引擎根目录：两个环境变量名都认，都没有就报错（不猜路径）。"""
    for var in ('UE_ENGINE_ROOT', 'TESTPLATFORM_UE_ENGINE'):
        v = os.environ.get(var)
        if v:
            return os.path.abspath(v)
    raise RuntimeError(
        '找不到 UE 引擎根目录。请设置 UE_ENGINE_ROOT（或 TESTPLATFORM_UE_ENGINE）'
        '指向 Unreal Engine 根目录，例如：\n'
        '    $env:UE_ENGINE_ROOT = "<你的 UE 引擎根目录>"')

# ------------------------------------------------------------ constants ----
DEFAULT_VEHICLES = [
    'vehicle.tesla.model3',
    'vehicle.lincoln.mkz',
    'vehicle.ue4.audi.tt',
    'vehicle.ue4.mercedes.ccc',
    'vehicle.nissan.patrol',
    'vehicle.dodge.charger',
    'vehicle.mini.cooper',
    'vehicle.kia.niro',
    'vehicle.fuso.mitsubishi',
    'vehicle.taxi.ford',
    'vehicle.ue4.ford.mustang',
    'vehicle.ue4.chevrolet.impala',
    'vehicle.ue4.ford.crown',
    'vehicle.sprinter.mercedes',
    'vehicle.ambulance.ford',
    'vehicle.dodgecop.charger',
    'vehicle.carlacola.actors',
    'vehicle.firetruck.actors',
]
DEFAULT_PORT = 2031
MAP_NAME = 'Town10HD_Opt'

# 每帧 170x102，48 帧横排总长 8160x102（<= UE5 8192 贴图上限），宽高比 1.667。
FRAME_W, FRAME_H = 170, 102
FRAMES = 48
# 车占画面宽/高的目标比例（同时约束横向与竖向，保证 26° 高俯角也能完整进框）。
FILL_W = 0.84
# 竖向最多占画面的比例（超了就退远一点或降一级俯角）。
FILL_V_MAX = 0.92
# 俯角候选：首选 26° 契合 45° 倾斜的环形底座，同时保留立体感与车轮贴地细节。
ELEVATIONS = (26.0, 24.0, 22.0)
DEFAULT_FOV = 40.0
# 车在画面里的相对朝向：第 0 帧车头正对镜头，+Δ° 车头偏向屏幕右侧，-Δ° 偏向屏幕左侧。
BASE_OFFSET_DEG = 0.0
# 车身像素的平均亮度下限：车停在楼影子里会拍成一团黑，座舱里根本看不清。
BRIGHT_MIN = 95.0
# 遮挡判据：某一帧的车身像素只有相邻两帧均值的这个比例，就算被挡住了。
# 0.78 是在旧素材上量出来的（实测被树干挡住的帧落在 0.47~0.67，
# 正常转角最低约 0.74），留了余量又不会把正常帧误判。
OCCLUSION_RATIO = 0.78
# 每台车固定一个浅色漆。CARLA 里 vehicle.* 蓝图的颜色默认是黑(=随机)，
# spawn 时随机抽，抽到黑车在座舱深色底上就完全看不见了。
VEHICLE_COLORS = {
    'vehicle.tesla.model3':     (240, 240, 244),
    'vehicle.lincoln.mkz':      (206, 210, 220),
    'vehicle.ue4.audi.tt':      (232, 232, 238),
    'vehicle.ue4.mercedes.ccc': (188, 194, 208),
    'vehicle.nissan.patrol':    (236, 238, 242),
    'vehicle.dodge.charger':    (196, 198, 208),
    'vehicle.mini.cooper':      (242, 238, 232),
    'vehicle.kia.niro':         (222, 226, 236),
    'vehicle.fuso.mitsubishi':     (228, 232, 238),
    'vehicle.taxi.ford':           (240, 206, 64),
    'vehicle.ue4.ford.mustang':    (206, 72, 64),
    'vehicle.ue4.chevrolet.impala': (208, 214, 224),
    'vehicle.ue4.ford.crown':      (222, 226, 232),
    'vehicle.sprinter.mercedes':   (238, 240, 244),
    'vehicle.ambulance.ford':      (240, 240, 242),
    'vehicle.dodgecop.charger':    (224, 228, 236),
    'vehicle.carlacola.actors':    (208, 64, 52),
    'vehicle.firetruck.actors':    (214, 62, 54),
}
DEFAULT_COLOR = (225, 225, 230)
# 语义 tag：车辆类。Car=14 Truck=15 Bus=16 Motorcycle=18 Bicycle=19。
VEHICLE_TAGS = (14, 15, 16, 18, 19)
# 抠图时忽略的背景 tag（只用来判定"主 tag"，不参与抠像）。
BACKGROUND_TAGS = (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 22, 24, 25, 28, 29)

# --------------------------------------------------------------- helpers ----
def port_open(port, host='127.0.0.1', timeout=1.0):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False

def project_editor_pids():
    """本工程已经在跑的 UnrealEditor 进程（别的工程的不算）。"""
    script = (
        "Get-CimInstance Win32_Process -Filter \"Name='UnrealEditor.exe'\" | "
        "Where-Object { $_.CommandLine -like '*%s*' } | "
        "ForEach-Object { $_.ProcessId }" % PROJECT_ROOT)
    try:
        out = subprocess.run(
            ['pwsh', '-NoProfile', '-Command', script],
            capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return []
    pids = []
    for line in (out.stdout or '').splitlines():
        line = line.strip()
        if line.isdigit():
            pids.append(int(line))
    return pids

def kill_tree(pid):
    """连同子进程（shader 编译器等）一起结束。"""
    try:
        subprocess.run(['taskkill', '/F', '/T', '/PID', str(pid)],
                       capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        pass

def save_png(img, path):
    """先写临时文件再改名，跑到一半崩了也不会留半成品。"""
    tmp = path + '.tmp.png'
    img.save(tmp, format='PNG')
    os.replace(tmp, path)

# ------------------------------------------------------------ projection ----
def project_points(points, cam, yaw, pitch, width, height, focal):
    """世界点 -> 像素。返回 None 表示有点在相机背后。"""
    tf = carla.Transform(carla.Location(x=cam[0], y=cam[1], z=cam[2]),
                         carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))
    inv = np.array(tf.get_inverse_matrix(), dtype=np.float64).reshape(4, 4)
    out = []
    for p in points:
        v = inv @ np.array([p[0], p[1], p[2], 1.0])
        if v[0] <= 1e-3:
            return None
        out.append((width * 0.5 + focal * (v[1] / v[0]),
                    height * 0.5 - focal * (v[2] / v[0])))
    return out

def extent_of(pts):
    us = [p[0] for p in pts]
    vs = [p[1] for p in pts]
    return min(us), min(vs), max(us), max(vs)

def car_corners(vehicle):
    """车体包围盒 8 个角的世界坐标 + 包围盒中心 + 车头朝向角。

    本地轴用 CARLA 的约定：X 前进、Y 向右、Z 向上。
    本地 -> 世界直接用 Transform.get_matrix()，不自己推旋转矩阵，
    免得左右手系搞反。
    """
    bb = vehicle.bounding_box          # 这个 fork 里 bounding_box 是属性
    tf = vehicle.get_transform()
    m = np.array(tf.get_matrix(), dtype=np.float64).reshape(4, 4)
    ex, ey, ez = bb.extent.x, bb.extent.y, bb.extent.z
    pts = []
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            for sz in (-1.0, 1.0):
                # bb.location 是包围盒中心相对 actor 原点的偏移，
                # 角点要在它基础上再张开。
                local = np.array([bb.location.x + sx * ex,
                                  bb.location.y + sy * ey,
                                  bb.location.z + sz * ez, 1.0])
                w = m @ local
                pts.append((float(w[0]), float(w[1]), float(w[2])))
    center = m @ np.array([bb.location.x, bb.location.y, bb.location.z, 1.0])
    # 车头 = 本地 +X 轴在世界里的方向
    fwd = (float(m[0, 0]), float(m[1, 0]))
    front_az = math.degrees(math.atan2(fwd[1], fwd[0])) % 360.0
    return pts, (float(center[0]), float(center[1]), float(center[2])), front_az

def cam_pose(center, az_deg, dist, elev):
    """相机位置：水平方向绕车 dist，抬高 dist*tan(elev)；朝车看 = 方位角+180。"""
    a = math.radians(az_deg)
    cam = (center[0] + dist * math.cos(a),
           center[1] + dist * math.sin(a),
           center[2] + dist * math.tan(math.radians(elev)))
    return cam, (az_deg + 180.0) % 360.0

def aim_camera(points, cam, yaw, pitch, width, height, focal):
    """转镜头（yaw/pitch），让车在画面里横竖都居中。

    相机位置不动，只调朝向。近处的车头会被透视放大，光瞄车心的话
    车在画面里其实是偏的，所以直接对着"投影包围盒的中心"求解。
    """
    for _ in range(15):
        pts = project_points(points, cam, yaw, pitch, width, height, focal)
        if pts is None:
            return None
        u0, v0, u1, v1 = extent_of(pts)
        off = np.array([0.5 * (u0 + u1) - width * 0.5,
                        0.5 * (v0 + v1) - height * 0.5])
        if abs(off[0]) < 0.2 and abs(off[1]) < 0.2:
            break
        eps = 0.2
        qy = project_points(points, cam, yaw + eps, pitch, width, height, focal)
        qp = project_points(points, cam, yaw, pitch + eps, width, height, focal)
        if qy is None or qp is None:
            break
        ey = extent_of(qy)
        ep = extent_of(qp)
        off_y = np.array([0.5 * (ey[0] + ey[2]) - width * 0.5,
                           0.5 * (ey[1] + ey[3]) - height * 0.5])
        off_p = np.array([0.5 * (ep[0] + ep[2]) - width * 0.5,
                          0.5 * (ep[1] + ep[3]) - height * 0.5])
        jac = np.array([[(off_y[0] - off[0]) / eps, (off_p[0] - off[0]) / eps],
                        [(off_y[1] - off[1]) / eps, (off_p[1] - off[1]) / eps]])
        try:
            step = np.linalg.solve(jac, -off)
        except np.linalg.LinAlgError:
            break
        yaw += float(np.clip(step[0], -10.0, 10.0))
        pitch += float(np.clip(step[1], -10.0, 10.0))
    pts = project_points(points, cam, yaw, pitch, width, height, focal)
    if pts is None:
        return None
    u0, v0, u1, v1 = extent_of(pts)
    off = (0.5 * (u0 + u1) - width * 0.5, 0.5 * (v0 + v1) - height * 0.5)
    return yaw, pitch, off

def plan_shot(points, center, front_az, fov, frames):
    """定下相机距离 / 俯角 / 俯仰角。

    1) 二分水平距离 dist，使 24 帧里最宽的那帧正好占画面宽度的 FILL_W；
    2) 再解一个俯角，让车在画面里竖直居中；
    3) 竖向超框就换一个更低的俯角重来。
    """
    focal = (FRAME_W * 0.5) / math.tan(math.radians(fov) * 0.5)
    target_w = FILL_W * FRAME_W
    target_v = FILL_V_MAX * FRAME_H
    best = None
    for elev in ELEVATIONS:
        def max_extents(dist):
            """全帧最大横向与竖向跨度（像素）。"""
            wmax = 0.0
            vmax0 = 0.0
            for i in range(frames):
                az = front_az + BASE_OFFSET_DEG + i * 360.0 / frames
                cam, yaw = cam_pose(center, az, dist, elev)
                pts = project_points(points, cam, yaw, -elev, FRAME_W, FRAME_H, focal)
                if pts is None:
                    return None
                u0, v0, u1, v1 = extent_of(pts)
                wmax = max(wmax, u1 - u0)
                vmax0 = max(vmax0, v1 - v0)
            return wmax, vmax0
        lo, hi = 3.0, 40.0
        for _ in range(40):
            mid = 0.5 * (lo + hi)
            ext = max_extents(mid)
            if ext is None:
                lo = mid
                continue
            mw, mv = ext
            if mw > target_w or mv > target_v:
                lo = mid
            else:
                hi = mid
        dist = hi
        ext = max_extents(dist)
        if ext is None:
            continue
        w = ext[0]
        # 逐帧把车摆正，再看竖向占多少（相机的位置始终不动，只转镜头）。
        vmax = 0.0
        offmax = 0.0
        for i in range(frames):
            a = front_az + BASE_OFFSET_DEG + i * 360.0 / frames
            c, y = cam_pose(center, a, dist, elev)
            aimed = aim_camera(points, c, y, -elev, FRAME_W, FRAME_H, focal)
            if aimed is None:
                vmax = 1e9
                break
            _ay, _ap, off = aimed
            offmax = max(offmax, abs(off[0]), abs(off[1]))
            q = project_points(points, c, _ay, _ap, FRAME_W, FRAME_H, focal)
            _, v0, _, v1 = extent_of(q)
            vmax = max(vmax, v1 - v0)
        vfill = vmax / FRAME_H
        cand = dict(dist=dist, elev=elev, focal=focal, vfill=vfill,
                    offmax=offmax, wfill=w / FRAME_W)
        if best is None or vfill < best['vfill']:
            best = cand
        if vfill <= FILL_V_MAX:
            best = cand
            break
    if best is None:
        raise RuntimeError('这台车算不出相机机位')
    return best

# ---------------------------------------------------------------- sensors ----
class Grabber:
    def __init__(self):
        self.image = None
        self.serial = 0

    def __call__(self, image):
        self.image = image
        self.serial += 1

def wait_n(grabber, target, timeout=15.0):
    """等到相机真的出了 target 帧（不能拿旧帧凑数）。"""
    deadline = time.time() + timeout
    while grabber.serial < target and time.time() < deadline:
        time.sleep(0.005)
    return grabber.serial

def spawn_camera(world, kind, tf, fov):
    library = world.get_blueprint_library()
    bp = library.find(kind)
    if bp is None:
        raise RuntimeError('蓝图 %s 不存在' % kind)
    bp.set_attribute('image_size_x', str(FRAME_W))
    bp.set_attribute('image_size_y', str(FRAME_H))
    bp.set_attribute('fov', '%.3f' % fov)
    cam = world.try_spawn_actor(bp, tf)
    if cam is None:
        raise RuntimeError('%s 相机生成失败' % kind)
    grabber = Grabber()
    cam.listen(grabber)
    return cam, grabber

def grab_bgr(image):
    """CARLA 给的是 BGRA，取出 BGR 数组。"""
    arr = np.frombuffer(bytes(image.raw_data), dtype=np.uint8)
    return arr.reshape((image.height, image.width, 4))

def detect_tags(tag, roi):
    """roi 矩形内出现最多的、非背景类的 tag —— 那就是这台车的 tag。"""
    x0, y0, x1, y1 = roi
    sub = tag[y0:y1, x0:x1].ravel()
    vals, counts = np.unique(sub, return_counts=True)
    hist = []
    for v, c in zip(vals.tolist(), counts.tolist()):
        hist.append((int(v), int(c)))
    hist.sort(key=lambda kv: -kv[1])
    veh = [(v, c) for v, c in hist if v in VEHICLE_TAGS]
    if veh:
        return veh[0][0], hist
    # 不是已知车辆 tag，就把 roi 里出现最多的非背景 tag 当成车的 tag。
    other = [(v, c) for v, c in hist if v not in BACKGROUND_TAGS]
    if other:
        return other[0][0], hist
    return None, hist

def build_mask(tag, vtags, roi):
    """在 roi 内取车辆 tag 的像素，清掉碎块并填洞。"""
    x0, y0, x1, y1 = roi
    sub = tag[y0:y1, x0:x1]
    m = np.isin(sub, list(vtags))
    if not m.any():
        return np.zeros(tag.shape, bool)
    lab, n = ndimage.label(m)
    if n > 1:
        sizes = ndimage.sum(m, lab, range(1, n + 1))
        keep = np.where(sizes >= 0.15 * float(sizes.max()))[0] + 1
        m = np.isin(lab, keep)
    m = ndimage.binary_fill_holes(m)
    out = np.zeros(tag.shape, bool)
    out[y0:y1, x0:x1] = m
    return out

def chroma_mask(rgb, roi):
    """退路：语义 tag 用不了时，按"和背景色不一样"抠。

    只在 roi 里取和 roi 边缘众数颜色差别大的像素。抠不干净，
    只能当最后手段用（会在日志里明确标成降级）。
    """
    x0, y0, x1, y1 = roi
    h, w = rgb.shape[:2]
    sub = rgb[y0:y1, x0:x1].reshape(-1, 3)
    border = np.concatenate([
        rgb[y0:y1, x0:x0 + 3].reshape(-1, 3),
        rgb[y0:y1, x1 - 3:x1].reshape(-1, 3),
        rgb[y0:y0 + 3, x0:x1].reshape(-1, 3),
        rgb[y1 - 3:y1, x0:x1].reshape(-1, 3)])
    bg = np.median(border.astype(np.float32), axis=0)
    diff = np.abs(sub.astype(np.float32) - bg).sum(axis=1)
    thr = max(30.0, float(np.percentile(diff, 55)))
    m = np.zeros((h, w), bool)
    m[y0:y1, x0:x1] = (diff > thr).reshape(y1 - y0, x1 - x0)
    m = ndimage.binary_fill_holes(m)
    return m

def dump_debug(path, rgb, tag):
    """出问题的帧留证：左边 RGB，右边语义 tag 染色。"""
    sem = np.zeros(tag.shape + (3,), np.uint8)
    sem[:, :, 0] = np.clip(tag.astype(np.int32) * 4, 0, 255)
    sem[:, :, 1] = np.clip(tag.astype(np.int32) * 2, 0, 255)
    Image.fromarray(np.concatenate([rgb, sem], axis=1)).save(path)

def compose(rgb, mask):
    """RGB + 掩膜 -> RGBA，边缘轻微羽化，去锯齿。"""
    h, w = mask.shape
    rgba = np.zeros((h, w, 4), np.uint8)
    rgba[:, :, :3] = rgb
    alpha = Image.fromarray((mask * 255).astype(np.uint8))
    alpha = alpha.filter(ImageFilter.GaussianBlur(0.6))
    rgba[:, :, 3] = np.array(alpha)
    return rgba

# ----------------------------------------------------------------- helpers ----
def actor_vehicle_tags(actor):
    """actor 自带的语义 tag（Tagger 写在 actor 上），只留车辆类。"""
    try:
        tags = set(int(t) for t in (getattr(actor, 'semantic_tags', None) or []))
    except (TypeError, ValueError):
        return ()
    return tuple(sorted(t for t in tags if t in VEHICLE_TAGS))

def roi_of(points, cam, yaw, pitch, focal):
    """车辆在画面里的投影包围盒（带余量），用来圈定抠图范围。"""
    pts = project_points(points, cam, yaw, pitch, FRAME_W, FRAME_H, focal)
    if pts is None:
        return None
    u0, v0, u1, v1 = extent_of(pts)
    roi = (max(0, int(u0) - 3), max(0, int(v0) - 3),
           min(FRAME_W, int(u1) + 4), min(FRAME_H, int(v1) + 4))
    if roi[2] <= roi[0] or roi[3] <= roi[1]:
        return None
    return roi

def probe_views(cam_rgb, g_rgb, cam_sem, g_sem, points, center, plan,
                frames, vtags, idxs=None):
    """把 frames 个方位实拍一遍，返回拍不到车的方位列表和车身亮度。

    射线检测挡不住所有东西（有些墙体没有碰撞体，射线直接穿过去），
    最后还是得看画面：投影框里一个车辆 tag 的像素都没有，这个方位就废了。
    顺便量一下车身亮度，挑车得挑个不在阴影里的。
    """
    bad = []
    vtag = None
    lums = []
    counts = []
    full_sweep = idxs is None
    if idxs is None:
        idxs = range(frames)
    for i in idxs:
        az = plan['az0'] + i * 360.0 / frames
        cam, yaw = cam_pose(center, az, plan['dist'], plan['elev'])
        aimed = aim_camera(points, cam, yaw, -plan['elev'],
                           FRAME_W, FRAME_H, plan['focal'])
        if aimed is None:
            bad.append(i)
            continue
        yaw, pitch, _off = aimed
        tf = carla.Transform(carla.Location(x=cam[0], y=cam[1], z=cam[2]),
                             carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))
        prev_r, prev_s = g_rgb.serial, g_sem.serial
        cam_rgb.set_transform(tf)
        cam_sem.set_transform(tf)
        wait_n(g_rgb, prev_r + 3, timeout=15.0)
        wait_n(g_sem, prev_s + 3, timeout=15.0)
        if g_rgb.image is None or g_sem.image is None:
            bad.append(i)
            continue
        tag = grab_bgr(g_sem.image)[:, :, 2]
        roi = roi_of(points, cam, yaw, pitch, plan['focal'])
        if roi is None:
            bad.append(i)
            continue
        use = vtags
        if not use:
            vtag, hist = detect_tags(tag, roi)
            use = tuple(sorted(set(v for v, c in hist if v in VEHICLE_TAGS)))
            if not use and vtag is not None:
                use = (vtag,)
        sub = tag[roi[1]:roi[3], roi[0]:roi[2]]
        if not use or not np.isin(sub, list(use)).any():
            bad.append(i)
            continue
        m = np.isin(sub, list(use))
        counts.append((i, int(m.sum())))
        rgb = grab_bgr(g_rgb.image)[:, :, 2::-1]
        body = rgb[roi[1]:roi[3], roi[0]:roi[2]]
        lums.append(float(body[m].mean()))
    # 车身像素明显偏少的方位：车被挡了大半（树、栏杆、路灯杆）。
    # 这种方位拍出来是残的，整个机位换地方。
    if len(counts) > 3:
        med = float(np.median([c for _i, c in counts]))
        for i, c in counts:
            if c < 0.5 * med and i not in bad:
                bad.append(i)
    # 只比全局中位数不够：车转到一个角度本来就窄（正前/正后），
    # 像素数天然低，那不是遮挡。真遮挡是**局部**塌陷 —— 某个方位的
    # 车身只有左右邻居的一半，树干正好挡在那个角度上。
    # 用相邻两帧的均值做基准（车转一圈是连续的，相邻帧的机位几乎一样），
    # 塌到基准的 78% 以下就算这一帧被挡了。
    if full_sweep and len(counts) > 3:
        seq = [c for _i, c in counts]
        n = len(seq)
        for i in range(n):
            base = 0.5 * (seq[(i - 1) % n] + seq[(i + 1) % n])
            if base > 0 and seq[i] < OCCLUSION_RATIO * base and i not in bad:
                bad.append(i)
    bright = float(np.mean(lums)) if lums else 0.0
    return bad, vtag, bright, counts

# ------------------------------------------------------------------ main ----
def set_bright_weather(world):
    """把天气定成大晴天。

    默认时段不少路段正好在楼影子里，车拍出来是一团黑（实测车身亮度 60），
    座舱深色底上根本看不清。太阳角调高一点、光照拉满才拍得出车的质感。
    """
    world.set_weather(carla.WeatherParameters(
        cloudiness=0.0, precipitation=0.0, precipitation_deposits=0.0,
        wind_intensity=0.0, sun_azimuth_angle=35.0, sun_altitude_angle=60.0,
        fog_density=0.0, fog_distance=0.0, fog_falloff=0.0, wetness=0.0))

def render_vehicle(world, bp_id, out_dir, fov, frames, log,
                   survey_limit=26, probe_stride=1,
                   max_candidates=6, allow_partial=False):
    """渲一台车的 flipbook，返回一条统计记录。"""
    library = world.get_blueprint_library()
    bp = library.find(bp_id)
    if bp is None:
        raise RuntimeError('蓝图 %s 不存在' % bp_id)
    # 固定车漆颜色（见 VEHICLE_COLORS 的说明）：默认是随机色，
    # 抽到黑车在座舱深色底上就看不见了。
    color = VEHICLE_COLORS.get(bp_id, DEFAULT_COLOR)
    if bp.has_attribute('color'):
        bp.set_attribute('color', '%d,%d,%d' % color)
    spawns = world.get_map().get_spawn_points()
    if not spawns:
        raise RuntimeError('地图没有 spawn 点')

    plan = None
    vehicle = None
    cam_rgb, g_rgb = None, None
    cam_sem, g_sem = None, None
    keep = None

    def spawn_vehicle(tf):
        """只关物理：不碰 autopilot。

        set_autopilot 会在**客户端进程**里起一个 Traffic Manager（默认端口
        8000），本工程的 backend (run.py) 已经占着那个口，一调就报
        "trying to create rpc server for traffic manager ... bind error"。
        车默认就是不开 autopilot 的。
        """
        v = world.try_spawn_actor(bp, tf)
        if v is None:
            return None
        v.set_simulate_physics(False)
        time.sleep(0.15)
        return v

    def make_cameras(cand, center):
        """两台相机起一次就够，后面所有 spawn 点共用。"""
        nonlocal cam_rgb, g_rgb, cam_sem, g_sem
        if cam_sem is not None:
            return
        cam0, yaw0 = cam_pose(center, cand['az0'], cand['dist'], cand['elev'])
        tfp = carla.Transform(
            carla.Location(x=cam0[0], y=cam0[1], z=cam0[2]),
            carla.Rotation(pitch=-cand['elev'], yaw=yaw0, roll=0.0))
        cam_sem, g_sem = spawn_camera(
            world, 'sensor.camera.semantic_segmentation', tfp, fov)
        cam_rgb, g_rgb = spawn_camera(world, 'sensor.camera.rgb', tfp, fov)
        wait_n(g_sem, g_sem.serial + 8, timeout=30.0)
        wait_n(g_rgb, g_rgb.serial + 8, timeout=30.0)

    # 第一步：每个 spawn 点只拍第 0 帧看一眼——看得见车吗、亮不亮，
    #         然后按亮度排序。拍不清的当场淘汰，别浪费 24 帧的工夫。
    survey = []
    for attempt in range(min(survey_limit, len(spawns))):
        # 步长取 37（和 spawn 点个数互质）：把候选摊到全地图，
        # 别老在一个停车场里打转（那儿整天在楼影子里）。
        tf = spawns[(attempt * 37 + 3) % len(spawns)]
        v = spawn_vehicle(tf)
        if v is None:
            continue
        try:
            pts, center, front_az = car_corners(v)
            cand = plan_shot(pts, center, front_az, fov, frames)
            cand['az0'] = front_az + BASE_OFFSET_DEG
            make_cameras(cand, center)
            bad, _vtag, bright, _counts = probe_views(
                cam_rgb, g_rgb, cam_sem, g_sem, pts, center, cand, frames,
                actor_vehicle_tags(v), idxs=[0])
            if not bad:
                survey.append((bright, tf))
        except Exception as exc:
            log('  %s spawn #%d 失败: %s' % (bp_id, attempt, exc))
        finally:
            v.destroy()
    survey.sort(key=lambda kv: -kv[0])

    # 第二步：从最亮的开始，挨个做完整 24 方位验证。
    #         24 个方位都得看得见车，才算这个机位能用。
    fallback = None
    partial = None
    for bright, tf in survey[:max_candidates]:
        v = spawn_vehicle(tf)
        if v is None:
            continue
        try:
            pts, center, front_az = car_corners(v)
            cand = plan_shot(pts, center, front_az, fov, frames)
            cand['az0'] = front_az + BASE_OFFSET_DEG
            bad, _vtag, bright2, counts = probe_views(
                cam_rgb, g_rgb, cam_sem, g_sem, pts, center, cand, frames,
                actor_vehicle_tags(v),
                idxs=range(0, frames, max(1, probe_stride)))
            if counts:
                # 每帧车身像素数的中间值：拍的时候拿它当"这一帧该有多少像素"的
                # 基准，明显偏少就是这帧没拍全（传感器错帧或车被挡）。
                cand['car_px'] = float(np.median([c for _i, c in counts]))
            if bad:
                log('  %s 候选点: %d/%d 个方位拍不到车 %s'
                    % (bp_id, len(bad), frames, bad[:8]))
                if allow_partial:
                    cand['bright'] = bright2
                    if partial is None or len(bad) < partial[0]:
                        partial = (len(bad), cand, tf, bright2)
                continue
            cand['bright'] = bright2
            if bright2 >= BRIGHT_MIN:
                if fallback is not None and fallback[1] is not v:
                    fallback[1].destroy()
                plan, vehicle = cand, v
                break
            if fallback is None:
                fallback = (cand, v, bright2)
                keep = v
        except Exception as exc:
            log('  %s 候选点失败: %s' % (bp_id, exc))
        finally:
            if vehicle is not v and v is not keep:
                v.destroy()
    if vehicle is None and partial is not None:
        vehicle = spawn_vehicle(partial[2])
        if vehicle is not None:
            plan = partial[1]
            log('  %s 没有全角度清晰的机位，接受最佳候选（%d 个抽查方位偏遮挡）'
                % (bp_id, partial[0]))
    if vehicle is None and fallback is not None:
        # 一处够亮的都没有，就用验证过但偏暗的那处（会记进日志）。
        plan, vehicle = fallback[0], fallback[1]
        log('  %s 没有够亮的地方，用验证过最亮的一处（亮度 %.0f）'
            % (bp_id, fallback[2]))
    if vehicle is None:
        for cam in (cam_rgb, cam_sem):
            if cam is not None:
                try:
                    cam.stop()
                    cam.destroy()
                except Exception:
                    pass
        raise RuntimeError('%s 找不到 24 个方位都拍得到车的机位' % bp_id)

    log('  机位: dist=%.2f elev=%.1f 宽占比=%.3f 竖占比=%.3f 居中偏差=%.2fpx 亮度=%.0f'
        % (plan['dist'], plan['elev'], plan['wfill'], plan['vfill'], plan['offmax'],
           plan.get('bright', -1)))

    points, center, front_az = car_corners(vehicle)
    az0 = plan['az0']
    cam0, yaw0 = cam_pose(center, az0, plan['dist'], plan['elev'])
    aim0 = aim_camera(points, cam0, yaw0, -plan['elev'],
                      FRAME_W, FRAME_H, plan['focal'])
    if aim0 is None:
        raise RuntimeError('算不出第 0 帧的机位')
    yaw0, pitch0, _off0 = aim0
    tf0 = carla.Transform(carla.Location(x=cam0[0], y=cam0[1], z=cam0[2]),
                           carla.Rotation(pitch=pitch0, yaw=yaw0, roll=0.0))

    try:
        # 两台相机挑机位的时候就已经起好了，直接开拍。
        wait_n(g_rgb, g_rgb.serial + 4, timeout=30.0)
        wait_n(g_sem, g_sem.serial + 4, timeout=30.0)

        frames_rgba = []
        covers = []
        wfills = []
        offs = []
        vtag = None
        hist = []
        degraded = False
        for i in range(frames):
            az = az0 + i * 360.0 / frames
            cam, yaw = cam_pose(center, az, plan['dist'], plan['elev'])
            # 每帧都重新对准车（相机位置不动，只转镜头）
            aimed = aim_camera(points, cam, yaw, -plan['elev'],
                               FRAME_W, FRAME_H, plan['focal'])
            if aimed is None:
                raise RuntimeError('第 %d 帧算不出机位' % i)
            yaw, pitch, off = aimed
            offs.append(max(abs(off[0]), abs(off[1])))
            tf = carla.Transform(carla.Location(x=cam[0], y=cam[1], z=cam[2]),
                                 carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))
            prev_rgb, prev_sem = g_rgb.serial, g_sem.serial
            cam_rgb.set_transform(tf)
            cam_sem.set_transform(tf)
            wait_n(g_rgb, prev_rgb + 4, timeout=20.0)
            wait_n(g_sem, prev_sem + 4, timeout=20.0)
            if g_rgb.image is None or g_sem.image is None:
                raise RuntimeError('第 %d 帧相机没有回帧' % i)

            # 车在画面里的投影包围盒（带余量），用来圈定抠图范围
            pts = project_points(points, cam, yaw, pitch,
                                 FRAME_W, FRAME_H, plan['focal'])
            if pts is None:
                raise RuntimeError('第 %d 帧车在相机背后' % i)
            u0, v0, u1, v1 = extent_of(pts)
            roi = (max(0, int(u0) - 3), max(0, int(v0) - 3),
                   min(FRAME_W, int(u1) + 4), min(FRAME_H, int(v1) + 4))
            if roi[2] <= roi[0] or roi[3] <= roi[1]:
                raise RuntimeError('第 %d 帧车辆投影为空' % i)

            # RGB 和语义是两台传感器，各回各的帧，偶尔会错开一帧
            # （一张旧机位、一张新机位）。语义掩膜和投影框对不上就是错帧了，
            # 多等几帧重抓。
            rgb = None
            mask = None
            want = plan.get('car_px', 0.0)
            for attempt in range(6):
                bgr = grab_bgr(g_rgb.image)
                rgb = bgr[:, :, 2::-1]
                sem = grab_bgr(g_sem.image)
                tag = sem[:, :, 2]      # 语义 tag 在 R 通道
                if i == 0 and attempt == 0:
                    log('  rgb %s  semantic %s' % (rgb.shape, sem.shape))
                if vtag is None:
                    # actor 自带的 semantic_tags 最准（Tagger 写在 actor 上），
                    # 拿不到再从画面里猜。
                    own = actor_vehicle_tags(vehicle)
                    vtag, hist = detect_tags(tag, roi)
                    if own:
                        vtag = own[0]
                    log('  车辆 tag=%s（actor semantic_tags=%s，roi 内直方图 %s）'
                        % (vtag, own, hist[:6]))
                vtags = actor_vehicle_tags(vehicle)
                if not vtags:
                    vtags = tuple(sorted(set([v for v, c in hist
                                              if v in VEHICLE_TAGS])))
                if not vtags and vtag is not None:
                    vtags = (vtag,)
                mask = build_mask(tag, vtags, roi) if vtags else None
                npix = int(mask.sum()) if mask is not None else 0
                # 车身像素明显偏少：要么两台传感器错帧了，要么车被挡了半边。
                # 先按"空掩膜"处理那套逻辑重抓几帧。
                if npix > 0 and (not want or npix >= 0.5 * want):
                    break
                log('  第 %d 帧车身只拍到 %d px（应约 %.0f），重抓 %d'
                    % (i, npix, want, attempt))
                wait_n(g_rgb, g_rgb.serial + 3, timeout=10.0)
                wait_n(g_sem, g_sem.serial + 3, timeout=10.0)
            if mask is None or not mask.any():
                # 退路：语义抠不出来就按色度抠，日志里会标明是降级。
                degraded = True
                mask = chroma_mask(rgb, roi)
            elif vtag not in VEHICLE_TAGS:
                degraded = True
            if want and int(mask.sum()) < 0.5 * want:
                # 还是没拍全：留个证据（RGB | 语义 tag 染色）便于事后查。
                degraded = True
                dbg = os.path.join(out_dir, '%s_debug_frame%d.png' % (bp_id, i))
                dump_debug(dbg, rgb, tag)
                log('  %s 第 %d 帧车身没拍全（%d px），证据存 %s'
                    % (bp_id, i, int(mask.sum()), os.path.basename(dbg)))
            frames_rgba.append(compose(rgb, mask))
            covers.append(float(mask.sum()) / (FRAME_W * FRAME_H))
            wfills.append((u1 - u0) / FRAME_W)
            if i in (0, 6, 42):
                save_png(Image.fromarray(frames_rgba[-1]),
                         os.path.join(out_dir, '%s_frame%d.png' % (bp_id, i)))
        strip = np.concatenate(frames_rgba, axis=1)
        path = os.path.join(out_dir, '%s.png' % bp_id)
        save_png(Image.fromarray(strip), path)
        return dict(id=bp_id, file=os.path.basename(path), frames=frames,
                    fw=FRAME_W, fh=FRAME_H, tag=vtag, degraded=degraded,
                    cover=float(np.mean(covers)), wfill=float(np.mean(wfills)),
                    offmax=float(max(offs)) if offs else -1.0,
                    bytes=os.path.getsize(path))
    finally:
        for cam in (cam_rgb, cam_sem):
            if cam is not None:
                try:
                    cam.stop()
                    cam.destroy()
                except Exception:
                    pass
        try:
            vehicle.destroy()
        except Exception:
            pass


def main(argv=None):
    ap = argparse.ArgumentParser(description='渲染车辆旋转 flipbook 给座舱车辆卡片')
    ap.add_argument('--port', type=int, default=DEFAULT_PORT)
    ap.add_argument('--vehicles', nargs='*', default=DEFAULT_VEHICLES,
                    help='车辆蓝图 id，默认 %s' % ' '.join(DEFAULT_VEHICLES))
    ap.add_argument('--frames', type=int, default=FRAMES)
    ap.add_argument('--survey-limit', type=int, default=26,
                    help='最多抽查多少个 spawn 点寻找亮处（默认 26）')
    ap.add_argument('--probe-stride', type=int, default=1,
                    help='验证机位时每隔多少个方位抽查一次（默认 1 = 全部）')
    ap.add_argument('--max-candidates', type=int, default=6,
                    help='第二步最多验证多少个候选机位（默认 6）')
    ap.add_argument('--allow-partial', action='store_true',
                    help='所有候选都有个别遮挡方位时，接受遮挡最少的候选')
    ap.add_argument('--out-dir', default=None,
                    help='输出目录，默认 <HOLO_ROOT>/shots/vehicles')
    ap.add_argument('--engine-root', default=None)
    ap.add_argument('--fov', type=float, default=DEFAULT_FOV)
    ap.add_argument('--timeout', type=float, default=300.0,
                    help='等模拟器 RPC 口就绪的秒数')
    ap.add_argument('--attach', action='store_true',
                    help='不自己起模拟器，直接连已经在跑的 --port')
    args = ap.parse_args(argv)

    def log(msg):
        print(msg, flush=True)

    out_dir = os.path.abspath(args.out_dir or os.path.join(ROOT, 'shots', 'vehicles'))
    os.makedirs(out_dir, exist_ok=True)

    # 本 fork 没有 map.get_tag_info，等价 API 是 carla.CityObjectLabel。
    if not hasattr(carla, 'CityObjectLabel'):
        print('这个 carla 模块没有 CityObjectLabel，语义抠图用不了。', file=sys.stderr)
        return 5
    if int(carla.CityObjectLabel.Car) != 14:
        print('CityObjectLabel.Car 不是 14，和预期不符。', file=sys.stderr)
        return 5
    log('语义 API: carla.CityObjectLabel.Car=%d（无 map.get_tag_info）'
        % int(carla.CityObjectLabel.Car))

    eng = args.engine_root or engine_root()
    exe = os.path.join(eng, 'Engine', 'Binaries', 'Win64', 'UnrealEditor.exe')
    uproject = os.path.join(PROJECT_ROOT, 'CarlaUnreal.uproject')
    log_path = os.path.join(ROOT, 'sim_vehicle_shots.log')

    proc = None
    results = []
    try:
        if not args.attach:
            running = project_editor_pids()
            if running:
                print('本工程已有 UnrealEditor 在跑: %s' % running, file=sys.stderr)
                print('请先结束它们再跑（端口和 DLL 会被占着）。', file=sys.stderr)
                return 4
            cmd = [exe, uproject, '/Game/Carla/Maps/%s' % MAP_NAME,
                   '-game', '-windowed', '-ResX=480', '-ResY=270', '-nosound',
                   '-carla-rpc-port=%d' % args.port, '-ABSLOG=%s' % log_path]
            log('launching simulator: %s' % ' '.join(cmd))
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL)
            deadline = time.time() + args.timeout
            while time.time() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError('模拟器进程退出了，代码 %s，日志 %s'
                                       % (proc.returncode, log_path))
                if port_open(args.port):
                    break
                time.sleep(1.0)
            else:
                raise RuntimeError('等 RPC 口 %d 超时，日志 %s' % (args.port, log_path))
            log('simulator rpc port %d is up' % args.port)

        client = carla.Client('127.0.0.1', args.port)
        client.set_timeout(600.0)
        deadline = time.time() + args.timeout
        while True:
            try:
                client.get_server_version()
                break
            except Exception:
                if time.time() > deadline:
                    raise
                time.sleep(1.0)

        world = client.get_world()
        if MAP_NAME.lower() not in world.get_map().name.lower():
            client.load_world(MAP_NAME)
            world = client.get_world()
        log('world: %s' % world.get_map().name)

        settings = world.get_settings()
        if settings.synchronous_mode or settings.fixed_delta_seconds:
            settings.synchronous_mode = False
            settings.fixed_delta_seconds = 0.0
            world.apply_settings(settings)
            time.sleep(0.5)
        log('sync=%s fixed_delta=%s'
            % (world.get_settings().synchronous_mode,
               world.get_settings().fixed_delta_seconds))

        set_bright_weather(world)
        log('weather: 晴天（sun 60°）')

        for bp_id in args.vehicles:
            log('--- %s ---' % bp_id)
            t0 = time.time()
            try:
                rec = render_vehicle(world, bp_id, out_dir, args.fov,
                                     args.frames, log,
                                     survey_limit=args.survey_limit,
                                     probe_stride=args.probe_stride,
                                     max_candidates=args.max_candidates,
                                     allow_partial=args.allow_partial)
                results.append(rec)
                log('  %s: %d 帧 覆盖 %.1f%% 用时 %.1fs'
                    % (bp_id, rec['frames'], rec['cover'] * 100.0, time.time() - t0))
            except Exception as exc:
                log('  %s 失败: %s' % (bp_id, exc))
                traceback.print_exc()
                results.append(dict(id=bp_id, file=None, frames=0, fw=FRAME_W,
                                    fh=FRAME_H, tag=None, degraded=True,
                                    cover=0.0, wfill=0.0, bytes=0, error=str(exc)))

        manifest = [dict(id=r['id'], file=r['file'], frames=r['frames'],
                         fw=r['fw'], fh=r['fh'])
                    for r in results if r.get('file')]
        mpath = os.path.join(out_dir, 'manifest.json')
        # 只渲了一部分车型时，manifest 不能只写这几台：没渲的那些车旧的长图
        # 还在目录里，丢掉它们的条目，下一次导入就会漏车。所以先把 manifest
        # 里已有的条目读回来，再让这次重渲的覆盖同名条目。
        if os.path.isfile(mpath):
            try:
                with open(mpath, encoding='utf-8') as fh:
                    previous = json.load(fh)
            except (OSError, ValueError):
                previous = []
            fresh = {r['id']: r for r in manifest}
            merged = []
            for entry in previous:
                eid = entry.get('id')
                if eid in fresh:
                    merged.append(fresh.pop(eid))
                elif os.path.isfile(os.path.join(out_dir, entry.get('file') or '')):
                    merged.append(entry)
            merged.extend(fresh.values())
            manifest = merged
        tmp = mpath + '.tmp'
        with open(tmp, 'w', encoding='utf-8') as fh:
            json.dump(manifest, fh, ensure_ascii=False, indent=2)
        os.replace(tmp, mpath)
        log('wrote %s' % mpath)

        log('')
        log('%-26s %5s %-11s %9s %9s %10s'
            % ('vehicle', 'frames', 'strip', 'cover', 'width', 'bytes'))
        for r in results:
            if not r.get('file'):
                log('%-26s %5s %-11s %9s %9s %10s  (%s)'
                    % (r['id'], '-', '-', '-', '-', '-', r.get('error', '失败')))
                continue
            log('%-26s %5d %-11s %8.1f%% %8.1f%% %10d%s'
                % (r['id'], r['frames'],
                   '%dx%d' % (r['frames'] * r['fw'], r['fh']),
                   r['cover'] * 100.0, r['wfill'] * 100.0, r['bytes'],
                   '  [降级]' if r['degraded'] else ''))
        return 0 if manifest else 6
    finally:
        if proc is not None:
            log('stopping simulator (pid %s)' % proc.pid)
            kill_tree(proc.pid)
            try:
                proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == '__main__':
    sys.exit(main())
