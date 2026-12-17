# -*- coding: utf-8 -*-
# 把人工截好的关卡画面裁成地图卡片要的尺寸。
#
# 卡片图区是 350x197（宽高比 16:9，和游戏窗口一致），所以这里统一：
#   1) 居中裁到 16:9（多余的上/下留白切掉，主体一定保留）
#   2) 缩到 704x396（2 倍，够 1080p 屏上看清楚）
#   3) 存成 <HOLO_ROOT>/shots/T_Map_<MapId>.png，apply_layout.py 按这个名字导入
#
# 用法：把你截的图丢进 Saved/holo/shots_raw/，然后跑：
#   python prep_map_shots.py
# 支持的文件名（大小写不敏感，扩展名 png/jpg/jpeg/bmp/webp 都行）：
#   T_Map_Town10HD.png / Town10HD.png / Town10HD.jpg ...
# 也可以显式指定：
#   python prep_map_shots.py --map Town10HD=D:/tmp/a.png --map Town01=D:/tmp/b.png
#
# 路径全部相对脚本位置 / 环境变量推导，脚本里不写死机器绝对路径。
import argparse, os, sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = None
_cur = HERE
for _ in range(10):
    if os.path.isdir(os.path.join(_cur, 'Source', 'TestPlatform')):
        PROJECT_ROOT = _cur
        break
    parent = os.path.dirname(_cur)
    if parent == _cur:
        break
    _cur = parent
if PROJECT_ROOT is None:
    PROJECT_ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..', '..'))

ROOT = os.path.abspath(os.environ.get('HOLO_ROOT')
                       or os.path.join(PROJECT_ROOT, 'Saved', 'holo'))
RAW_DIR = os.path.abspath(os.environ.get('HOLO_SHOTS_RAW')
                          or os.path.join(ROOT, 'shots_raw'))
OUT_DIR = os.path.abspath(os.environ.get('HOLO_SHOTS_OUT')
                          or os.path.join(ROOT, 'shots'))

# 与座舱卡片图区 350x89 同一比例；输出 2 倍。
TARGET_RATIO = 350.0 / 197.0
OUT_W, OUT_H = 704, 396
MAP_IDS = ['Town10HD', 'Town01', 'Town02', 'Town04', 'Town06', 'Town07']
EXTS = ('.png', '.jpg', '.jpeg', '.bmp', '.webp')


def find_raw(map_id):
    """在 shots_raw 里找这张地图的原图。"""
    if not os.path.isdir(RAW_DIR):
        return None
    names = []
    for fn in sorted(os.listdir(RAW_DIR)):
        stem, ext = os.path.splitext(fn)
        if ext.lower() not in EXTS:
            continue
        s = stem.lower()
        if s in ('t_map_' + map_id.lower(), map_id.lower()):
            names.append(fn)
    if not names:
        return None
    return os.path.join(RAW_DIR, names[0])


def crop_to_ratio(im, ratio):
    """居中裁到目标比例。"""
    w, h = im.size
    cur = float(w) / float(h)
    if abs(cur - ratio) < 1e-3:
        return im
    if cur > ratio:
        # 太宽 -> 裁两侧
        nw = int(round(h * ratio))
        x0 = (w - nw) // 2
        return im.crop((x0, 0, x0 + nw, h))
    # 太高 -> 裁上下（取中间那条，画面主体一般在中段）
    nh = int(round(w / ratio))
    y0 = (h - nh) // 2
    return im.crop((0, y0, w, y0 + nh))


def prep_one(map_id, src):
    im = Image.open(src)
    if im.mode != 'RGB':
        im = im.convert('RGB')
    out = crop_to_ratio(im, TARGET_RATIO).resize((OUT_W, OUT_H), Image.LANCZOS)
    dst = os.path.join(OUT_DIR, 'T_Map_%s.png' % map_id)
    os.makedirs(OUT_DIR, exist_ok=True)
    out.save(dst, format='PNG')
    print('  %-9s <- %s  %s -> %s' % (map_id, os.path.basename(src),
                                     im.size, out.size))
    return dst


def main(argv=None):
    ap = argparse.ArgumentParser(description='裁剪人工截的关卡图，给地图卡片用')
    ap.add_argument('--map', action='append', default=[],
                    help='MapId=图片路径，可重复')
    ap.add_argument('--raw-dir', default=None)
    ap.add_argument('--out-dir', default=None)
    args = ap.parse_args(argv)

    global RAW_DIR, OUT_DIR
    if args.raw_dir:
        RAW_DIR = os.path.abspath(args.raw_dir)
    if args.out_dir:
        OUT_DIR = os.path.abspath(args.out_dir)

    print('raw  ', RAW_DIR)
    print('out  ', OUT_DIR)

    done, missing = [], []
    for map_id in MAP_IDS:
        src = find_raw(map_id)
        if src is None:
            missing.append(map_id)
            continue
        prep_one(map_id, src)
        done.append(map_id)

    for spec in args.map:
        if '=' not in spec:
            print('忽略 --map %s（要用 MapId=路径 的写法）' % spec)
            continue
        map_id, path = spec.split('=', 1)
        map_id = map_id.strip()
        if not os.path.isfile(path):
            print('找不到 %s' % path)
            missing.append(map_id)
            continue
        prep_one(map_id, path)
        if map_id not in done:
            done.append(map_id)

    print('已裁剪 %d 张，缺 %d 张' % (len(done), len(missing)))
    if missing:
        print('还缺：' + ', '.join(missing))
        print('把图放到 %s ，文件名用 T_Map_<MapId>.png' % RAW_DIR)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
