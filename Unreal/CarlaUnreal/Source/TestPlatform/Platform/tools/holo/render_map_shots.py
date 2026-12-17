# -*- coding: utf-8 -*-
# 给座舱的地图卡片渲染"真实关卡"的航拍截图。
#
# 卡片里要放的不是线框艺术，而是关卡自己的画面：模拟器跑起来，客户端逐张
# load_world，在建成区上空架一台 RGB 相机俯拍一张，裁成卡片的宽高比存成 PNG。
#
# 脚本自己拉起模拟器、自己收尾：起一个 -game 进程，等 RPC 口起来，取完图
# 一定要把它关掉（不留后台进程占着端口和显存）。
#
# 路径全部走环境变量 / 相对脚本位置推导，脚本里不写死任何机器绝对路径：
#   UE_ENGINE_ROOT / TESTPLATFORM_UE_ENGINE  UE 引擎根目录
#   HOLO_ROOT        工作目录，默认 <工程根>/Saved/holo
#   HOLO_SHOTS_OUT   截图输出目录，默认 <HOLO_ROOT>/shots
# 解释器必须带 carla 模块（本项目用 <conda>/envs/chat_carla/python.exe）。
#
#   & "<conda>/envs/chat_carla/python.exe" render_map_shots.py
import argparse, math, os, socket, subprocess, sys, time

import numpy as np
from PIL import Image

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
DEFAULT_MAPS = ['Town10HD', 'Town01', 'Town02', 'Town04', 'Town06', 'Town07']
DEFAULT_PORT = 2030
# 卡片图区 362x92 的 2 倍：宽高比 3.9348，整数取 1448x368，输出 724x184。
# 卡片图区 350x197 的 2 倍，和游戏窗口同比例（16:9）。
OUT_W, OUT_H = 704, 396
SHOT_W, SHOT_H = 1408, 792

# 俯拍参数。俯角太大只剩屋顶，太小会把地平线/天空带进画面，所以留 65~80 度。
DEFAULT_PITCH = 70.0
DEFAULT_FOV = 90.0
# 画面留白比例：0.94 = 内容占画面 94%。
FILL = 0.94
# 参与取景的高度：地面 z=0，加上一点楼顶，免得楼顶被裁掉。
ROOF_Z = 25.0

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

def project_bbox(world):
    """建成区（可行驶路网）的包围盒，来自地图拓扑。"""
    topo = world.get_map().get_topology()
    xs, ys = [], []
    for w1, _w2 in topo:
        loc = w1.transform.location
        xs.append(loc.x)
        ys.append(loc.y)
    if not xs:
        raise RuntimeError('地图拓扑为空，算不出建成区范围')
    return min(xs), min(ys), max(xs), max(ys)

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


def frame_metrics(pts, width, height):
    """画面里内容的包围盒：中心偏移 + 占画面的比例。"""
    us = [p[0] for p in pts]
    vs = [p[1] for p in pts]
    u0, v0, u1, v1 = min(us), min(vs), max(us), max(vs)
    uc, vc = width * 0.5, height * 0.5
    off = (0.5 * (u0 + u1) - uc, 0.5 * (v0 + v1) - vc)
    ratio = max((u1 - u0) * 0.5 / uc, (v1 - v0) * 0.5 / vc)
    return off, ratio


def solve_camera(points, height, width, height_px, fov, pitch_deg):
    """找一台俯拍相机：位置定死，解 (yaw, pitch) 让建成区居中。

    之前这个函数有两个错，渲出来的全是墙面：
      1) 俯仰符号反了，相机在朝天看；
      2) 摆正时拿"瞄准点"当雅可比的基准，可瞄准点一动相机也跟着平移，
         雅可比退化成噪声，解出几千像素的偏移。
    现在相机位置只由建成区中心和高度决定，摆正只动 (yaw, pitch)，
    雅可比是对这两个角求的，有界、可收敛。
    """
    us = [p[0] for p in points]
    vs = [p[1] for p in points]
    cx = 0.5 * (min(us) + max(us))
    cy = 0.5 * (min(vs) + max(vs))
    span_x = max(us) - min(us)
    span_y = max(vs) - min(vs)
    # 长边摆成画面的横边
    yaw = 90.0 if span_x >= span_y else 0.0
    back = height / max(1e-3, math.tan(math.radians(pitch_deg)))
    fx, fy = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    cam = (cx - fx * back, cy - fy * back, float(height))

    pitch = -pitch_deg
    focal = (width * 0.5) / math.tan(math.radians(fov) * 0.5)

    def off_at(y2, p2):
        q = project_points(points, cam, y2, p2, width, height_px, focal)
        if q is None:
            return None
        return frame_metrics(q, width, height_px)[0]

    for _ in range(40):
        pts = project_points(points, cam, yaw, pitch, width, height_px, focal)
        if pts is None:
            return None
        off, ratio = frame_metrics(pts, width, height_px)
        if abs(off[0]) < 0.5 and abs(off[1]) < 0.5:
            break
        eps = 0.25
        o_y = off_at(yaw + eps, pitch)
        o_p = off_at(yaw, pitch + eps)
        if o_y is None or o_p is None:
            break
        j = np.array([[(o_y[0] - off[0]) / eps, (o_p[0] - off[0]) / eps],
                      [(o_y[1] - off[1]) / eps, (o_p[1] - off[1]) / eps]])
        try:
            step = np.linalg.solve(j, -np.array(off))
        except np.linalg.LinAlgError:
            break
        yaw += float(np.clip(step[0], -20.0, 20.0))
        pitch += float(np.clip(step[1], -20.0, 20.0))

    pts = project_points(points, cam, yaw, pitch, width, height_px, focal)
    if pts is None:
        return None
    off, ratio = frame_metrics(pts, width, height_px)
    return dict(cam=cam, yaw=yaw, pitch=pitch, off=off, ratio=ratio)


def fit_camera(world, bbox, width, height, fov, pitch_deg):
    """找一台能把这张图整张建成区装进画面的俯拍相机。

    先把城市长边摆成画面的横边（横轴装得下、长边才有意义），再二分高度：
    太高 -> 城市缩成一个小点，太低 -> 装不下。最后按像素把内容摆正。
    """
    x0, y0, x1, y1 = bbox
    points = []
    for z in (0.0, ROOF_Z):
        for px in (x0, x1):
            for py in (y0, y1):
                points.append((px, py, z))
    # 中间再补一批点，模拟真实的建成区形状（不是光一个空矩形）
    for i in range(5):
        for j in range(5):
            points.append((x0 + (x1 - x0) * i / 4.0,
                           y0 + (y1 - y0) * j / 4.0, 0.0))

    lo, hi = 30.0, 20000.0
    for _ in range(50):
        mid = math.sqrt(lo * hi)
        r = solve_camera(points, mid, width, height, fov, pitch_deg)
        if r is None or r['ratio'] > FILL:
            lo = mid
        else:
            hi = mid
    r = solve_camera(points, hi, width, height, fov, pitch_deg)
    if r is None:
        raise RuntimeError('这张地图找不到俯拍机位')
    return r


class Grabber:
    def __init__(self):
        self.image = None
        self.serial = 0

    def __call__(self, image):
        self.image = image
        self.serial += 1

def wait_frames(grabber, previous, timeout=10.0):
    deadline = time.time() + timeout
    while grabber.serial <= previous and time.time() < deadline:
        time.sleep(0.02)
    return grabber.serial

def capture(world, cam, yaw, pitch, fov, warmup=12):
    """在服务器世界里建一台 RGB 相机，抓一张帧。"""
    library = world.get_blueprint_library()
    bp = library.find('sensor.camera.rgb')
    bp.set_attribute('image_size_x', str(SHOT_W))
    bp.set_attribute('image_size_y', str(SHOT_H))
    bp.set_attribute('fov', str(fov))
    tf = carla.Transform(
        carla.Location(x=cam[0], y=cam[1], z=cam[2]),
        carla.Rotation(pitch=pitch, yaw=yaw, roll=0.0))
    camera = world.try_spawn_actor(bp, tf)
    if camera is None:
        raise RuntimeError('RGB 相机生成失败')
    grabber = Grabber()
    camera.listen(grabber)
    try:
        serial = 0
        # 头几帧曝光还在收敛（新建相机的头几帧会过曝），先扔掉。
        for _ in range(warmup):
            serial = wait_frame(grabber, serial)
        serial = wait_frame(grabber, serial)
        if grabber.image is None:
            raise RuntimeError('相机没有回帧')
        frame = grabber.image
        raw = np.frombuffer(bytes(frame.raw_data), dtype=np.uint8)
        arr = raw.reshape((frame.height, frame.width, 4))
        # CARLA 给的是 BGRA
        return Image.fromarray(arr[:, :, 2::-1])
    finally:
        camera.stop()
        camera.destroy()

def wait_frame(grabber, previous, timeout=10.0):
    deadline = time.time() + timeout
    while grabber.serial <= previous and time.time() < deadline:
        time.sleep(0.02)
    return grabber.serial

def wait_world(client, expect, timeout=300.0):
    """等地图真的换好了：地图名对上、actor 数量稳定下来。"""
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
        if expect in name:
            if count == last and count > 0:
                stable += 1
                if stable >= 2:
                    return world
            else:
                stable = 0
            last = count
        time.sleep(1.0)
    raise RuntimeError('等待地图 %s 超时' % expect)

# ------------------------------------------------------------------ main ----
def main(argv=None):
    ap = argparse.ArgumentParser(description='渲染关卡航拍截图给座舱的地图卡片')
    ap.add_argument('--port', type=int, default=DEFAULT_PORT)
    ap.add_argument('--maps', nargs='*', default=DEFAULT_MAPS,
                    help='地图 id（不含 _Opt），默认 %s' % ' '.join(DEFAULT_MAPS))
    ap.add_argument('--out-dir', default=None,
                    help='截图输出目录，默认 <HOLO_ROOT>/shots')
    ap.add_argument('--engine-root', default=None)
    ap.add_argument('--fov', type=float, default=DEFAULT_FOV)
    ap.add_argument('--pitch', type=float, default=DEFAULT_PITCH)
    ap.add_argument('--timeout', type=float, default=300.0,
                    help='等模拟器 RPC 口 / 等地图就绪的秒数')
    ap.add_argument('--attach', action='store_true',
                    help='不自己起模拟器，直接连已经在跑的 --port')
    args = ap.parse_args(argv)

    out_dir = os.path.abspath(args.out_dir or os.path.join(ROOT, 'shots'))
    os.makedirs(out_dir, exist_ok=True)

    eng = args.engine_root or engine_root()
    exe = os.path.join(eng, 'Engine', 'Binaries', 'Win64', 'UnrealEditor.exe')
    uproject = os.path.join(PROJECT_ROOT, 'CarlaUnreal.uproject')
    log = os.path.join(ROOT, 'sim_shots.log')

    proc = None
    try:
        if not args.attach:
            running = project_editor_pids()
            if running:
                print('本工程已有 UnrealEditor 在跑: %s' % running, file=sys.stderr)
                print('请先结束它们再跑（端口和 DLL 会被占着）。', file=sys.stderr)
                return 4
            cmd = [exe, uproject, '/Game/Carla/Maps/%s_Opt' % (args.maps[0]),
                   '-game', '-windowed', '-ResX=480', '-ResY=270', '-nosound',
                   '-carla-rpc-port=%d' % args.port, '-ABSLOG=%s' % log]
            print('launching simulator:', ' '.join(cmd))
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL)
            deadline = time.time() + args.timeout
            while time.time() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError('模拟器进程退出了，代码 %s，日志 %s'
                                       % (proc.returncode, log))
                if port_open(args.port):
                    break
                time.sleep(1.0)
            else:
                raise RuntimeError('等 RPC 口 %d 超时，日志 %s' % (args.port, log))
            print('simulator rpc port %d is up' % args.port)

        client = carla.Client('127.0.0.1', args.port)
        # load_world 要重载整张关卡，默认的 120 s 超时不够用。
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

        for map_id in args.maps:
            world_name = '%s_Opt' % map_id
            print('--- %s ---' % world_name, flush=True)
            # 已经在目标图上了就别再 load_world：重载同一张图会白等一次超时。
            try:
                current = client.get_world().get_map().name
            except Exception:
                current = ''
            if world_name.lower() not in current.lower():
                client.load_world(world_name)
            world = wait_world(client, world_name, timeout=args.timeout)

            settings = world.get_settings()
            if settings.synchronous_mode or settings.fixed_delta_seconds:
                settings.synchronous_mode = False
                settings.fixed_delta_seconds = 0.0
                world.apply_settings(settings)
                time.sleep(0.5)

            bbox = project_bbox(world)
            print('built-up bbox: %.1f %.1f -> %.1f %.1f' % bbox, flush=True)

            r = fit_camera(world, bbox, SHOT_W, SHOT_H, args.fov, args.pitch)
            print('camera: height=%.1f yaw=%.2f pitch=%.2f off=(%.2f,%.2f) fill=%.3f'
                  % (r['cam'][2], r['yaw'], r['pitch'], r['off'][0], r['off'][1],
                     r['ratio']), flush=True)

            img = capture(world, r['cam'], r['yaw'], r['pitch'], args.fov)
            img = img.convert('RGB').resize((OUT_W, OUT_H), Image.LANCZOS)
            path = os.path.join(out_dir, 'T_Map_%s.png' % map_id)
            img.save(path, format='PNG')
            print('wrote %s %s' % (path, img.size), flush=True)

        return 0
    finally:
        if proc is not None:
            print('stopping simulator (pid %s)' % proc.pid, flush=True)
            kill_tree(proc.pid)
            try:
                proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()

if __name__ == '__main__':
    sys.exit(main())
