"""车辆 flipbook 的质量闸门：逐帧检查遮挡。

判据：某一帧的车身像素（alpha>8 的像素数）塌到左右两帧均值的 OCCLUSION_RATIO
以下，就算被场景物体挡住 —— 车转一圈是连续的，相邻帧的机位几乎一样，
车身像素数不该突然塌掉。这个判据与 render_vehicle_shots.py 里的一致。
"""
import json, os, sys
import numpy as np
from PIL import Image

OCCLUSION_RATIO = 0.78

def frame_areas(path, frames, fw, fh):
    im = Image.open(path).convert('RGBA')
    a = np.array(im)[:, :, 3]
    out = []
    for i in range(frames):
        out.append(int((a[:, i * fw:(i + 1) * fw] > 8).sum()))
    return out

def occluded(areas, ratio=OCCLUSION_RATIO):
    n = len(areas)
    bad = []
    for i in range(n):
        base = 0.5 * (areas[(i - 1) % n] + areas[(i + 1) % n])
        if base > 0 and areas[i] < ratio * base:
            bad.append((i, round(areas[i] / base, 2)))
    return bad

def main(manifest_path):
    man = json.load(open(manifest_path, encoding='utf-8'))
    base = os.path.dirname(manifest_path)
    bad_total = 0
    for it in man:
        path = os.path.join(base, it['file'])
        if not os.path.isfile(path):
            print('%-26s MISSING %s' % (it['id'], it['file']))
            bad_total += 1
            continue
        areas = frame_areas(path, it['frames'], it['fw'], it['fh'])
        bad = occluded(areas)
        bad_total += len(bad)
        print('%-26s frames=%d occluded=%s' % (it['id'], it['frames'], bad))
    print('TOTAL occluded frames:', bad_total)
    return 0 if bad_total == 0 else 1

if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
