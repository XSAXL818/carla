# 路线线宽实拍测量

- 相机：1280x720，fov 45（CARLA 的 fov 是水平视场），锚点 ego，ego 上方 12000 cm，pitch -90，五档全程同一台相机
- 地面比例：0.07767 m/px（12.876 px/m）
- 面板 overview 相机高度：676.18 m；pixels 模式以它为标尺（thickness = overview_px × 676.18 / 1604.6）

| 档位 | 模式 | 设定 | 后端画出的厚度 m | 该厚度在 120m 相机上的预期屏宽 px | 实测垂直线宽 px (2A/P) | 青色像素数 | 固定行 y=590 最长 run px | 固定行 y=660 最长 run px |
|---|---|---|---|---|---|---|---|---|
| 01_pixels_26_12 | pixels | 26/12 px | 5.057 | 65.1 | 75.17 | 54948 | 170 | 199 |
| 02_pixels_8_4 | pixels | 8/4 px | 1.686 | 21.7 | 20.83 | 23729 | 39 | 47 |
| 03_pixels_60_30 | pixels | 60/30 px | 12.642 | 162.8 | 93.94 | 124374 | 262 | 411 |
| 04_lane_ratio_010 | lane_ratio | ratio 0.10 | 0.350 | 4.5 | 4.49 | 4765 | 8 | 10 |
| 05_lane_ratio_050 | lane_ratio | ratio 0.50 | 1.750 | 22.5 | 21.29 | 24289 | 39 | 47 |

## 测量方法自检（合成色带，已知宽度 37 px）

- horizontal: 估计 35.36 px（误差 -4.4%）
- 45deg: 估计 18.17 px（误差 -50.9%）

## 单调性

- cyan_pixels: pixels 组 [23729, 54948, 124374] -> 单调不减=True；lane_ratio 组 [4765, 24289] -> 单调不减=True
- perpendicular_width_px: pixels 组 [20.83, 75.17, 93.94] -> 单调不减=True；lane_ratio 组 [4.49, 21.29] -> 单调不减=True
- fixed_row_380_max_run: pixels 组 [0, 0, 230] -> 单调不减=True；lane_ratio 组 [0, 0] -> 单调不减=True
- fixed_row_450_max_run: pixels 组 [30, 138, 263] -> 单调不减=True；lane_ratio 组 [6, 31] -> 单调不减=True
- fixed_row_520_max_run: pixels 组 [34, 152, 295] -> 单调不减=True；lane_ratio 组 [6, 35] -> 单调不减=True
- fixed_row_590_max_run: pixels 组 [39, 170, 262] -> 单调不减=True；lane_ratio 组 [8, 39] -> 单调不减=True
- fixed_row_660_max_run: pixels 组 [47, 199, 411] -> 单调不减=True；lane_ratio 组 [10, 47] -> 单调不减=True
- fixed_row_715_max_run: pixels 组 [56, 235, 357] -> 单调不减=True；lane_ratio 组 [11, 57] -> 单调不减=True

青色判定：r<=90 且 g>=170 且 b>=170 且 b>=g（抗锯齿削值，故留容差）。

说明：竖直线宽用 2*面积/边界计数 估计（对方向不敏感）；固定行 run 长度在同一行上跨档位比较，交叉角相同，因此可直接对照。
