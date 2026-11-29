#!/usr/bin/env python3
"""生成《外勤来讯》。python3 tools/gen_fallback.py [输出.mp4] 生成待机循环。
另加 --intro 生成开场 MP4 和同名的换片静帧 PNG。

宿主机依赖 Pillow、NumPy、ContourPy 和启用 libx264 的 FFmpeg。
"""

import argparse
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

import contourpy
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont


ROOT = Path(__file__).resolve().parents[1]
SIZE = (720, 1280)
FPS = 60
SECONDS = 8
# 冷启动黑色滑动与自切淡变的遮盖时长不同；末段定格供两条换片路径共用。
INTRO_FRAMES = 264
SCALE = 2
MARGIN = 48
MAP_TOP, MAP_BOTTOM = 155, 1017
ROUTE = [(132, 363), (238, 363), (327, 452), (327, 513),
         (478, 664), (562, 664)]
STOPS = np.r_[0, np.cumsum(np.hypot(*np.diff(ROUTE, axis=0).T))]
BG = (14, 21, 28)
PAPER = (235, 235, 223)
MUTED = (158, 173, 174)
RULE = (65, 81, 86)
AMBER = (246, 174, 78)


def mix(a, b, factor):
    return tuple(round(u + (v - u) * factor) for u, v in zip(a, b))


def ease(value):
    x = max(0, min(value, 1))
    return x * x * (3 - 2 * x)


class Pen:
    def __init__(self, image):
        self.draw = ImageDraw.Draw(image)

    @staticmethod
    def points(coords):
        return [(round(x * SCALE), round(y * SCALE)) for x, y in coords]

    def line(self, coords, color, width=1):
        self.draw.line(self.points(coords), fill=color, width=max(1, round(width * SCALE)),
                       joint="curve")

    def rect(self, box, color):
        self.draw.rectangle([round(x * SCALE) for x in box], fill=color)

    def polygon(self, coords, color):
        self.draw.polygon(self.points(coords), fill=color)

    def ring(self, center, radius, color, width=1, solid=False):
        x, y = center
        bounds = self.points([(x - radius, y - radius), (x + radius, y + radius)])
        self.draw.ellipse(bounds, fill=color if solid else None, outline=color,
                          width=max(1, round(width * SCALE)))


def river_x(y):
    return (404 - 0.20 * (y - 330) + 48 * np.sin(y / 81)
            + 24 * np.cos(y / 37) + 5 * np.sin(y / 13))


def terrain():
    step = 3
    xx = np.arange(0, SIZE[0] + step, step)
    yy = np.arange(MAP_TOP, MAP_BOTTOM + step, step)
    x, y = np.meshgrid(xx, yy)
    u = x + 28 * np.sin(y / 67) + 11 * np.cos((y + x) / 40)
    v = y + 34 * np.sin(x / 106) + 10 * np.sin((x - y) / 43)
    h = (0.65 * np.sin(u / 91 + v / 168) + 0.62 * np.cos(u / 139 - v / 94)
         + 0.22 * np.sin((u - v) / 47) + 0.09 * np.sin(u / 32 + v / 53))
    h += 1.65 - 1.6 * np.exp(-((x - river_x(y)) / 82) ** 2)
    hy, hx = np.gradient(h)
    light = 3 * h + np.clip((hy - hx) * 65, -8, 11)
    rgb = np.uint8(np.stack([19 + light, 35 + light, 40 + light], axis=-1))
    map_size = (SIZE[0] * SCALE, (MAP_BOTTOM - MAP_TOP) * SCALE)
    relief = Image.fromarray(rgb).resize(map_size, Image.Resampling.BILINEAR)
    pen = Pen(relief)
    contour = contourpy.contour_generator(x=xx, y=yy - MAP_TOP, z=h)
    for i in range(-15, 47):
        major = i % 5 == 0
        color = (83, 100, 100) if major else (52, 72, 75)
        for path in contour.lines(i * 0.1):
            if len(path) > 1:
                pen.line(path, color, 1.3 if major else 0.55)
    ys = np.arange(MAP_TOP, MAP_BOTTOM + 2, 2)
    river = list(zip(river_x(ys), ys - MAP_TOP))
    pen.line(river, (20, 41, 47), 6)
    pen.line(river, (69, 108, 117), 2)
    return relief


def stationery():
    sheet = Image.new("RGB", tuple(x * SCALE for x in SIZE), BG)
    pen = Pen(sheet)
    with Image.open(ROOT / "assets/epass-logo-2x.png") as source:
        logo = source.crop(source.getbbox())
    logo_width = 172 * SCALE
    logo = logo.resize((logo_width, round(logo.height * logo_width / logo.width)),
                       Image.Resampling.LANCZOS)
    sheet.paste(logo, (MARGIN * SCALE, 43 * SCALE), logo)
    pen.line([(541, 88), (578, 88), (595, 71), (664, 71)], MUTED, 1.5)
    pen.line([(563, 96), (582, 96), (599, 79), (633, 79)], RULE, 1.2)
    pen.ring((668, 71), 4, AMBER, 1.6)
    for x, color in ((640, RULE), (649, RULE), (658, AMBER)):
        pen.polygon([(x, 93), (x + 6, 84), (x + 10, 84), (x + 4, 93)], color)

    sheet.paste(terrain(), (0, MAP_TOP * SCALE))
    for x in range(48, 673, 52):
        for y in range(MAP_TOP + 34, MAP_BOTTOM, 52):
            pen.line([(x - 2, y), (x + 2, y)], (87, 104, 101), 0.8)
            pen.line([(x, y - 2), (x, y + 2)], (87, 104, 101), 0.8)
    for y in (MAP_TOP, MAP_BOTTOM):
        pen.line([(0, y), (720, y)], RULE, 1.2)
        direction = 1 if y == MAP_TOP else -1
        for x in range(48, 673, 26):
            length = 9 if (x - 48) % 104 == 0 else 4
            pen.line([(x, y), (x, y + direction * length)], MUTED)

    pen.polygon([(648, 204), (638, 231), (648, 224)], PAPER)
    pen.line([(648, 204), (658, 231), (648, 224), (648, 204)], PAPER)
    label_font = ImageFont.truetype(str(ROOT / "font/BebasNeue.otf"), 26 * SCALE)
    label_x = MARGIN * SCALE
    for letter in "STANDBY":
        pen.draw.text((round(label_x), 1083 * SCALE), letter, font=label_font,
                      fill=AMBER, anchor="ls")
        label_x += label_font.getlength(letter) + 2.5 * SCALE
    font = ImageFont.truetype(str(ROOT / "font/SourceHanSansSC-Regular.otf"), 64 * SCALE)
    pen.draw.text(((MARGIN - 2) * SCALE, 1166 * SCALE), "等待素材",
                  font=font, fill=PAPER, anchor="ls")
    x, y = 643, 1143
    for i, length in enumerate((8, 15, 23, 15, 8)):
        pen.line([(x + i * 6, y - length / 2), (x + i * 6, y + length / 2)],
                 AMBER if i == 2 else RULE, 2)
    pen.line([(MARGIN, 1212), (672, 1212)], RULE)
    pen.rect((MARGIN, 1211, 92, 1213), AMBER)
    return sheet


def station(pen, point, receiving=False):
    x, y = point
    pen.ring(point, 24, (26, 42, 46), solid=True)
    if receiving:
        crosshair(pen, x, y, 13, PAPER)
        pen.rect((x - 3.5, y - 3.5, x + 3.5, y + 3.5), PAPER)
    else:
        pen.ring(point, 19, MUTED, width=1.3)
        pen.line([(x - 8, y + 8), (x + 8, y + 8), (x, y + 1),
                  (x - 8, y + 8)], PAPER, 1.7)
        pen.line([(x, y + 2), (x, y - 7)], PAPER, 1.7)
        pen.ring((x, y - 9), 2.7, AMBER, solid=True)


def subroute(start, end):
    lengths = [start, *(s for s in STOPS if start < s < end), end]
    xs, ys = np.asarray(ROUTE).T
    return list(zip(np.interp(lengths, STOPS, xs), np.interp(lengths, STOPS, ys)))


def crosshair(pen, x, y, side, color):
    for dx in (-1, 1):
        for dy in (-1, 1):
            cx, cy = x + dx * side, y + dy * side
            pen.line([(cx - dx * 5, cy), (cx, cy), (cx, cy - dy * 5)], color, 1.5)


def dossier_card():
    card = Image.new("RGBA", (338 * SCALE, 207 * SCALE))
    pen = Pen(card)
    ink = (43, 58, 60)
    rule = (136, 144, 135)
    pen.polygon([(3, 18), (215, 18), (225, 7), (315, 7), (333, 25),
                 (333, 201), (3, 201)], (144, 124, 85))
    pen.polygon([(0, 13), (208, 13), (219, 2), (311, 2), (326, 17),
                 (326, 195), (0, 195)], (225, 218, 194))
    pen.rect((230, 8, 288, 12), (168, 124, 61))
    pen.line([(15, 29), (309, 29)], rule)

    # 证件照用两层侧影刻出鼻梁、下颌和衣领，小屏上仍能认出人像。
    pen.rect((19, 42, 120, 163), ink)
    pen.rect((23, 46, 116, 159), (165, 176, 166))
    pen.polygon([(23, 135), (116, 82), (116, 159), (23, 159)], (149, 162, 154))
    pen.polygon([(31, 159), (33, 145), (40, 137), (53, 132), (60, 124),
                 (60, 113), (53, 106), (49, 96), (48, 84), (51, 72),
                 (60, 64), (76, 62), (85, 66), (91, 75), (91, 86),
                 (98, 96), (92, 99), (91, 108), (86, 113), (78, 114),
                 (80, 125), (89, 131), (101, 137), (109, 147), (112, 159)], ink)
    pen.polygon([(49, 92), (46, 84), (49, 70), (59, 61), (69, 57),
                 (82, 59), (90, 65), (93, 74), (85, 73), (77, 76),
                 (67, 87), (61, 89), (59, 101), (55, 104)], (31, 44, 48))
    pen.line([(59, 126), (68, 139), (81, 127)], (143, 155, 145), 2)
    pen.line([(68, 139), (68, 158)], (106, 122, 118), 1)
    pen.line([(25, 52), (25, 48), (29, 48)], PAPER)
    pen.line([(114, 153), (114, 157), (110, 157)], PAPER)

    pen.rect((141, 49, 226, 56), ink)
    pen.rect((141, 65, 194, 68), rule)
    pen.line([(141, 84), (304, 84)], rule)
    for y, length in ((100, 134), (122, 107), (144, 145)):
        pen.rect((142, y, 146, y + 4), (168, 124, 61))
        pen.rect((155, y + 1, 155 + length, y + 3), (100, 114, 108))
    pen.ring((291, 55), 10, ink, width=1.5)
    pen.line([(286, 55), (290, 59), (297, 51)], ink, 2)
    pen.line([(16, 175), (309, 175)], rule)
    pen.rect((19, 181, 50, 184), ink)
    return card


def show_dossier(frame, pen, card, opened):
    left, top = 326, 731
    rx, ry = ROUTE[-1]
    pen.line([(rx, ry + 26), (rx, top - 23), (rx - 18, top - 5)], AMBER, 1.5)
    # 遮罩逐行放出原尺寸卡片，避免展开时把证件照压扁。
    height = round(card.height * opened)
    if height == 0:
        return
    visible = card.crop((0, 0, card.width, height))
    frame.paste(visible, (left * SCALE, top * SCALE), visible)
    if opened < 1:
        scan_y = top + height / SCALE
        pen.line([(left - 3, scan_y), (left + 334, scan_y)], AMBER, 1.5)


def draw_frame(base, card, index):
    time = index / FPS
    frame = base.copy()
    pen = Pen(frame)
    length = STOPS[-1]
    head = ease((time - 0.67) / 1.33) * length
    tail = ease((time - 6.58) / 1.2) * length
    if head > max(tail, 23):
        pen.line(subroute(max(tail, 23), head), (205, 146, 76), 2.8)
    if 0.67 < time < 2:
        point = subroute(head, head)[0]
        pen.line(subroute(max(0, head - 18), head), AMBER, 3)
        pen.ring(point, 7, AMBER, 1.3)
        pen.ring(point, 3, (255, 225, 164), solid=True)
    for start in (0.08, 0.38):
        pulse = (time - start) / 0.33
        if 0 < pulse < 1:
            pen.ring(ROUTE[0], 19 + 22 * pulse,
                     mix(AMBER, (52, 68, 71), ease(pulse)), 1.6)

    active = ease((time - 1.93) / 0.19) * (1 - ease((time - 7.25) / 0.43))
    if active > 0:
        x, y = ROUTE[-1]
        crosshair(pen, x, y, 13 + 9 * active, mix(RULE, AMBER, active))
        pen.rect((x - 3.5, y - 3.5, x + 3.5, y + 3.5), mix(PAPER, AMBER, active))

    opened = ease((time - 2.04) / 0.55) * (1 - ease((time - 6.38) / 0.46))
    if opened > 0.01:
        show_dossier(frame, pen, card, opened)
    return frame.resize(SIZE, Image.Resampling.LANCZOS)


def idle_scene():
    base = stationery()
    pen = Pen(base)
    pen.line(ROUTE, (34, 48, 47), 5)
    pen.line(ROUTE, (110, 120, 107), 1.2)
    station(pen, ROUTE[0])
    station(pen, ROUTE[-1], receiving=True)
    return base


def intro_frames(idle):
    black = Image.new("RGB", SIZE)
    paper = Image.new("RGB", SIZE, BG)
    map_box = (0, MAP_TOP, SIZE[0], MAP_BOTTOM)
    terrain_map = idle.crop(map_box)
    relief = terrain_map.filter(ImageFilter.GaussianBlur(6))
    # 边缘只在显影波经过时短暂提亮，随后还原循环的等高线原色。
    pixels = np.asarray(terrain_map, dtype=np.int16)
    edges = np.clip((pixels[:, :, 1] - np.asarray(relief)[:, :, 1]) / 34, 0, 1)
    etched = Image.fromarray(np.uint8(np.minimum(255, pixels + edges[:, :, None] * [48, 30, 10])))
    y, x = np.ogrid[MAP_TOP:MAP_BOTTOM, :SIZE[0]]
    tx, ty = ROUTE[0]
    distance = np.hypot((x - tx) * 0.85, y - ty)
    arrival = (distance / distance.max() + 0.018 * np.sin(y / 62 + x / 95)).astype(np.float32)

    def wave(front, width):
        alpha = np.clip((front - arrival) / width, 0, 1)
        return Image.fromarray(np.uint8(255 * alpha * alpha * (3 - 2 * alpha)))

    header = idle.crop((0, 0, SIZE[0], MAP_TOP))
    footer = idle.crop((0, MAP_BOTTOM, SIZE[0], SIZE[1]))
    for index in range(INTRO_FRAMES):
        t = index / FPS
        if t < 1.05:
            yield black
            continue
        if t >= 3.0:
            yield idle
            continue
        frame = Image.blend(black, paper, ease((t - 1.05) / 0.52))
        front = (t - 1.16) / 1.16
        frame.paste(relief, (0, MAP_TOP), wave(front, 0.34))
        frame.paste(etched, (0, MAP_TOP), wave(front - 0.15, 0.19))
        frame.paste(terrain_map, (0, MAP_TOP), wave(front - 0.31, 0.22))
        frame.paste(header, (0, 0), Image.new("L", header.size, round(255 * ease((t - 1.48) / 0.74))))
        frame.paste(footer, (0, MAP_BOTTOM), Image.new("L", footer.size, round(255 * ease((t - 2.06) / 0.78))))
        yield frame


def encode(output, intro):
    scene = idle_scene()
    poster = None
    if intro:
        poster = scene.resize(SIZE, Image.Resampling.LANCZOS)
        frames = intro_frames(poster)
        frame_count = INTRO_FRAMES
    else:
        card = dossier_card()
        frame_count = FPS * SECONDS
        frames = (draw_frame(scene, card, i) for i in range(frame_count))
    # 构建会整体复制 fallback，编码中的文件必须放在素材目录外。
    scratch_parent = output.parent
    if scratch_parent.resolve() == ROOT / "assets/fallback":
        scratch_parent = ROOT / "tools"
    with TemporaryDirectory(dir=scratch_parent) as scratch:
        temp = Path(scratch) / "video.mp4"
        command = ["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
                   "-s", "720x1280", "-r", str(FPS), "-i", "pipe:0", "-an",
                   "-vf", "scale=out_color_matrix=bt709:out_range=tv",
                   "-c:v", "libx264", "-preset", "slow", "-crf", "19", "-threads", "4",
                   "-pix_fmt", "yuv420p", "-color_primaries", "bt709", "-colorspace", "bt709",
                   "-color_trc", "bt709", "-color_range", "tv", "-bf", "0", "-refs", "1",
                   "-g", str(frame_count), "-sc_threshold", "0", "-movflags", "+faststart",
                   str(temp)]
        with subprocess.Popen(command, stdin=subprocess.PIPE) as encoder:
            for frame in frames:
                encoder.stdin.write(frame.tobytes())
            encoder.stdin.close()
            if encoder.wait():
                raise SystemExit("FFmpeg 编码失败")
        if poster is not None:
            still = Path(scratch) / "poster.png"
            poster.quantize(colors=128).save(still, optimize=True)
            still.replace(output.with_suffix(".png"))
        temp.replace(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--intro", action="store_true", help="生成黑场显影开场及其换片图")
    parser.add_argument("output", nargs="?", type=Path)
    args = parser.parse_args()
    name = "intro.mp4" if args.intro else "loop_1.mp4"
    encode(args.output or ROOT / "assets/fallback" / name, args.intro)
