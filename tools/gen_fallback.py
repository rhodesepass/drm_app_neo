#!/usr/bin/env python3
"""生成《外勤来讯》。python3 tools/gen_fallback.py [输出.mp4] 生成待机循环。
另加 --intro 生成开场 MP4 和同名的换片静帧 PNG。

宿主机依赖 Pillow、NumPy、ContourPy 和启用 libx264 的 FFmpeg。
"""

import argparse
import subprocess
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
from tempfile import TemporaryDirectory

import contourpy
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont


ROOT = Path(__file__).resolve().parents[1]
SIZE = (720, 1280)
FPS = 60
SECONDS = 8
# 末段保留换片余量，定时切片时不会先回绕到黑场。
INTRO_FRAMES = 339
SURVEY_DELAY = 1.2
SCALE = 2
MARGIN = 48
MAP_TOP_EDGE = ((0, 153), (319, 153), (403, 69), (720, 69))
MAP_BOTTOM_EDGE = ((0, 1208), (371, 1208), (465, 1114), (720, 1114))
MAP_TOP = min(y for _, y in MAP_TOP_EDGE)
MAP_BOTTOM = max(y for _, y in MAP_BOTTOM_EDGE) + 1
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


def map_aperture(scale=1):
    matte = Image.new("L", (SIZE[0] * scale, SIZE[1] * scale))
    outline = MAP_TOP_EDGE + MAP_BOTTOM_EDGE[::-1]
    ImageDraw.Draw(matte).polygon([(x * scale, y * scale) for x, y in outline], fill=255)
    return matte


@lru_cache(maxsize=1)
def terrain_field():
    step = 3
    xx = np.arange(0, SIZE[0] + step, step)
    yy = np.arange(MAP_TOP, MAP_BOTTOM + step, step)
    x, y = np.meshgrid(xx, yy)
    u = x + 28 * np.sin(y / 67) + 11 * np.cos((y + x) / 40)
    v = y + 34 * np.sin(x / 106) + 10 * np.sin((x - y) / 43)
    h = (0.65 * np.sin(u / 91 + v / 168) + 0.62 * np.cos(u / 139 - v / 94)
         + 0.22 * np.sin((u - v) / 47) + 0.09 * np.sin(u / 32 + v / 53))
    h += 1.65 - 1.6 * np.exp(-((x - river_x(y)) / 82) ** 2)
    return xx, yy, h


def terrain_contours():
    xx, yy, h = terrain_field()
    contour = contourpy.contour_generator(x=xx, y=yy, z=h)
    for level in range(-15, 47):
        for path in contour.lines(level * 0.1):
            if len(path) > 1:
                yield level, path


def terrain():
    _, _, h = terrain_field()
    hy, hx = np.gradient(h)
    light = 3 * h + np.clip((hy - hx) * 65, -8, 11)
    rgb = np.uint8(np.stack([19 + light, 35 + light, 40 + light], axis=-1))
    map_size = (SIZE[0] * SCALE, (MAP_BOTTOM - MAP_TOP) * SCALE)
    relief = Image.fromarray(rgb).resize(map_size, Image.Resampling.BILINEAR)
    pen = Pen(relief)
    for level, path in terrain_contours():
        major = level % 5 == 0
        color = (83, 100, 100) if major else (52, 72, 75)
        pen.line(path - (0, MAP_TOP), color, 1.3 if major else 0.55)
    ys = np.arange(MAP_TOP, MAP_BOTTOM + 2, 2)
    river = list(zip(river_x(ys), ys - MAP_TOP))
    pen.line(river, (20, 41, 47), 6)
    pen.line(river, (69, 108, 117), 2)
    return relief


def survey_edge(pen, edge, inward):
    pen.line(edge, (100, 121, 119), 1.5)
    for (x1, y1), (x2, y2) in zip(edge, edge[1:]):
        length = np.hypot(x2 - x1, y2 - y1)
        dx, dy = (x2 - x1) / length, (y2 - y1) / length
        for i, step in enumerate(range(20, int(length) - 10, 27)):
            x, y = x1 + step * dx, y1 + step * dy
            tick = (7 if i % 4 == 0 else 3) * inward
            pen.line([(x, y), (x - tick * dy, y + tick * dx)], (111, 130, 127))


def stationery():
    sheet = Image.new("RGB", tuple(x * SCALE for x in SIZE), BG)
    pen = Pen(sheet)
    with Image.open(ROOT / "assets/epass-logo-2x.png") as source:
        logo = source.crop(source.getbbox())
    logo_width = 220 * SCALE
    logo = logo.resize((logo_width, round(logo.height * logo_width / logo.width)),
                       Image.Resampling.LANCZOS)
    sheet.paste(logo, (MARGIN * SCALE, 29 * SCALE), logo)
    pen.line([(541, 43), (578, 43), (595, 26), (664, 26)], MUTED, 1.5)
    pen.line([(563, 51), (582, 51), (599, 34), (633, 34)], RULE, 1.2)
    pen.ring((668, 26), 4, AMBER, 1.6)
    for x, color in ((640, RULE), (649, RULE), (658, AMBER)):
        pen.polygon([(x, 48), (x + 6, 39), (x + 10, 39), (x + 4, 48)], color)

    map_image = terrain()
    grid_pen = Pen(map_image)
    for x in range(48, 673, 52):
        for y in range(34, MAP_BOTTOM - MAP_TOP, 52):
            grid_pen.line([(x - 2, y), (x + 2, y)], (87, 104, 101), 0.8)
            grid_pen.line([(x, y - 2), (x, y + 2)], (87, 104, 101), 0.8)
    box = (0, MAP_TOP * SCALE, SIZE[0] * SCALE, MAP_BOTTOM * SCALE)
    sheet.paste(map_image, box, map_aperture(SCALE).crop(box))
    survey_edge(pen, MAP_TOP_EDGE, 1)
    survey_edge(pen, MAP_BOTTOM_EDGE, -1)
    pen.line([(302, 147), (317, 147), (350, 114)], (164, 139, 95), 1.4)
    pen.line([(443, 1144), (467, 1120), (492, 1120)], (164, 139, 95), 1.4)

    pen.polygon([(648, 204), (638, 231), (648, 224)], PAPER)
    pen.line([(648, 204), (658, 231), (648, 224), (648, 204)], PAPER)
    label_font = ImageFont.truetype(str(ROOT / "font/BebasNeue.otf"), 24 * SCALE)
    right = (SIZE[0] - MARGIN) * SCALE
    label_x = right
    for letter in reversed("STANDBY"):
        pen.draw.text((round(label_x), 1164 * SCALE), letter, font=label_font,
                      fill=AMBER, anchor="rs")
        label_x -= label_font.getlength(letter) + 2.5 * SCALE
    font = ImageFont.truetype(str(ROOT / "font/SourceHanSansSC-Regular.otf"), 54 * SCALE)
    pen.draw.text((right, 1228 * SCALE), "等待素材", font=font, fill=PAPER, anchor="rs")
    for x, color in ((48, (50, 65, 70)), (70, (72, 86, 88)), (92, (140, 116, 80))):
        pen.polygon([(x, 1239), (x + 17, 1222), (x + 26, 1222), (x + 9, 1239)], color)
    pen.line([(MARGIN, 1252), (672, 1252)], RULE)
    pen.rect((628, 1251, 672, 1253), AMBER)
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


@dataclass
class SurveyStroke:
    points: list
    start: float
    duration: float
    major: bool

    def index(self, time):
        return round((len(self.points) - 1) * min(1, max(0, (time - self.start) / self.duration)))


def sampled_stroke(path, start, speed, major):
    path = np.asarray(path)
    distances = np.r_[0, np.cumsum(np.hypot(*np.diff(path, axis=0).T))]
    length = distances[-1]
    samples = np.linspace(0, length, max(2, round(length / 2) + 1))
    x, y = (np.interp(samples, distances, axis) for axis in path.T)
    points = list(zip(x.tolist(), y.tolist()))
    return SurveyStroke(points, start, min(0.97, max(0.19, length / speed)), major)


def survey_strokes():
    yield sampled_stroke(MAP_TOP_EDGE[::-1], 0.60, 1500, True)
    yield sampled_stroke(MAP_BOTTOM_EDGE, 1.08, 1420, True)
    tx, ty = ROUTE[0]
    for level, path in terrain_contours():
        distances = np.hypot(path[:, 0] - tx, path[:, 1] - ty)
        seed = np.argmin(distances)
        major = level % 5 == 0
        start = SURVEY_DELAY + 1.22 + distances[seed] / 900 + (level % 5) * 0.12
        # 闭环从同一个起笔点向两边画，两个笔尖最终在环的对侧会合。
        if np.array_equal(path[0], path[-1]):
            ring = np.roll(path[:-1], -int(seed), axis=0)
            path = np.vstack((ring, ring[0]))
            mid = len(ring) // 2
            branches = (path[:mid + 1], path[mid:][::-1])
        else:
            branches = (path[:seed + 1][::-1], path[seed:])
        for branch in branches:
            if len(branch) > 1:
                yield sampled_stroke(branch, start, 810 if major else 1100, major)


def trace_frame(strokes, drawn, time):
    light = Image.new("RGBA", SIZE)
    nib = ImageDraw.Draw(light)
    for stroke in strokes:
        if not stroke.start <= time < stroke.start + stroke.duration + 0.14:
            continue
        head, previous = stroke.index(time), stroke.index(time - 1 / FPS)
        if head > previous:
            drawn.line(stroke.points[previous:head + 1], fill=255, width=5)
        tail = stroke.index(time - 0.14)
        if tail == head:
            continue
        color = (247, 178, 92) if stroke.major else (117, 196, 196)
        trail = stroke.points[tail:head + 1]
        fade = 1 - ease((time - stroke.start - stroke.duration) / 0.14)
        if stroke.major:
            nib.line(trail, fill=(*color, round(49 * fade)), width=6)
        nib.line(trail, fill=(*color, round((195 if stroke.major else 128) * fade)),
                 width=2 if stroke.major else 1)
        nib.line(trail[-7:], fill=(255, 228, 166, round(250 * fade)) if stroke.major else
                 (181, 232, 222, round(201 * fade)), width=2)
    return light


def acquire_station(flash, time):
    tx, ty = ROUTE[0]
    pen = ImageDraw.Draw(flash)
    brackets = ease((time - 1.07) / 0.26) * (1 - ease((time - 2.13) / 0.34))
    if brackets > 0:
        distance = 51 - 29 * ease((time - 1.15) / 0.82)
        for dx, dy in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
            x, y = tx + dx * distance, ty + dy * distance
            pen.line([(x - dx * 10, y), (x, y), (x, y - dy * 10)],
                     fill=(*AMBER, round(202 * brackets)), width=2)
    for emitted in (1.64, 2.10):
        age = time - emitted
        if 0 < age < 0.64:
            radius = 14 + 148 * age
            alpha = round(208 * (1 - ease(age / 0.64)))
            box = (tx - radius, ty - radius, tx + radius, ty + radius)
            for start in (18, 138, 258):
                pen.arc(box, start, start + 93, fill=(157, 212, 204, alpha), width=2)


def intro_frames(idle):
    black = Image.new("RGB", SIZE)
    paper = Image.new("RGB", SIZE, BG)
    aperture = map_aperture()
    exterior = ImageChops.invert(aperture)
    relief = Image.blend(paper, idle.filter(ImageFilter.GaussianBlur(5)), 0.66)
    strokes = list(survey_strokes())
    traced = Image.new("L", SIZE)
    drawn = ImageDraw.Draw(traced)
    tx, ty = ROUTE[0]
    station_mask = Image.new("L", (49, 49))
    ImageDraw.Draw(station_mask).ellipse((1, 1, 47, 47), fill=255)
    station_face = idle.crop((tx - 24, ty - 24, tx + 25, ty + 25))
    lamp_box = (537, 17, 678, 56)
    lamp = idle.crop(lamp_box)
    y, x = np.ogrid[:SIZE[1], :SIZE[0]]
    delay = (np.hypot((x - tx) * 0.84, y - ty) / 1220).astype(np.float32)
    for index in range(INTRO_FRAMES):
        t = index / FPS
        if t < 0.45:
            yield black
            continue
        survey_time = t - SURVEY_DELAY
        if survey_time >= 3.55:
            yield idle
            continue
        frame = Image.blend(black, paper, ease((t - 0.45) / 0.62))
        panel = Image.new("L", SIZE, round(255 * ease((t - 0.86) / 0.67)))
        ImageDraw.Draw(panel).rectangle((0, SIZE[1] // 2, *SIZE),
                                        fill=round(255 * ease((survey_time - 2.16) / 0.66)))
        frame.paste(idle, (0, 0), ImageChops.multiply(panel, exterior))
        frame.paste(lamp, lamp_box, Image.new("L", lamp.size, round(255 * ease((t - 0.48) / 0.40))))
        if survey_time > 1.08:
            foundation = Image.blend(paper, relief, ease((survey_time - 1.08) / 0.95))
            frame.paste(foundation, (0, 0), aperture)
        strength = ease((t - 1.02) / 0.30)
        if strength > 0:
            frame.paste(station_face, (tx - 24, ty - 24), station_mask.point(lambda v: round(v * strength)))

        flash = trace_frame(strokes, drawn, t)
        acquire_station(flash, t)

        # 最后一遍由近及远补上河道、网格与台站；已描完的等高线一直保留。
        fill = np.clip((survey_time - 2.33 - delay * 0.72) / 0.51, 0, 1)
        wash = Image.fromarray(np.uint8(255 * fill * fill * (3 - 2 * fill)))
        reveal = ImageChops.multiply(aperture, ImageChops.lighter(traced, wash))
        frame.paste(idle, (0, 0), reveal)
        frame.paste(flash, (0, 0), ImageChops.multiply(flash.getchannel("A"), aperture))
        yield frame


def transition_poster(image):
    # 深色地形占了绝大多数像素；按亮度分配色位，给字标和浅色文字留出独立色。
    pixels = np.asarray(image).reshape(-1, 3)
    brightness = pixels.max(axis=1)
    palette = [BG, PAPER, AMBER, (255, 237, 161)]
    for lo, hi, count in ((0, 58, 15), (59, 145, 7), (146, 255, 6)):
        band = pixels[(brightness >= lo) & (brightness <= hi)]
        if band.size:
            swatches = Image.fromarray(band.reshape(-1, 1, 3)).quantize(count)
            palette.extend(np.array(swatches.getpalette()).reshape(-1, 3)[:count])
    palette = np.asarray(palette, dtype=np.uint8)
    colors, inverse = np.unique(pixels, axis=0, return_inverse=True)
    delta = colors.astype(np.int32)[:, None, :] - palette
    indices = np.argmin((delta * delta).sum(axis=2), axis=1).astype(np.uint8)
    poster = Image.frombytes("P", image.size, indices[inverse].tobytes())
    poster.putpalette(palette.tobytes())
    return poster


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
                   "-g", str(frame_count), "-sc_threshold", "0", "-movflags", "+faststart"]
        if intro:
            # 限制密集描线时的短时读盘突发，避免平均码率被黑场和定格摊低。
            command.extend(["-profile:v", "main", "-maxrate", "3600k", "-bufsize", "720k"])
        command.append(str(temp))
        with subprocess.Popen(command, stdin=subprocess.PIPE) as encoder:
            for frame in frames:
                encoder.stdin.write(frame.tobytes())
            encoder.stdin.close()
            if encoder.wait():
                raise SystemExit("FFmpeg 编码失败")
        if poster is not None:
            still = Path(scratch) / "poster.png"
            transition_poster(poster).save(still, optimize=True)
            still.replace(output.with_suffix(".png"))
        temp.replace(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--intro", action="store_true", help="生成黑场显影开场及其换片图")
    parser.add_argument("output", nargs="?", type=Path)
    args = parser.parse_args()
    name = "intro.mp4" if args.intro else "loop_1.mp4"
    encode(args.output or ROOT / "assets/fallback" / name, args.intro)
