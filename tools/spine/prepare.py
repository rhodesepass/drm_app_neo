#!/usr/bin/env python3
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import zlib

import numpy as np
from PIL import Image
from scipy.spatial import cKDTree


def premul(rgba):
    p = rgba.astype(np.float32).copy()
    p[..., :3] *= p[..., 3:4] / 255
    return p


def metric(rgba):
    p = premul(rgba)
    p[..., 3] *= 2
    return p


def retained_animations(report, behavior, requested, bounds_animation):
    animations = report["animations"]
    if behavior == "arknights":
        selected = [a for a in animations if a["name"] in
                    ("Idle", "Interact", "Special", "Start") and a["duration"] > 0]
        default = requested or "Idle"
        names = [a["name"] for a in selected]
        if "Idle" not in names:
            raise ValueError("arknights behavior requires a positive-duration Idle animation")
        if default not in names:
            raise ValueError(f"default animation is not retained: {default}")
        selected.sort(key=lambda a: a["name"] != default)
    else:
        selected = [next(a for a in animations if a["name"] == report["animation"])]
    names = [a["name"] for a in selected]
    max_name_bytes = 127 if behavior == "arknights" else 255
    if any(not 1 <= len(name.encode("utf-8")) <= max_name_bytes or
           any(c in name for c in "\n\r\0") for name in names):
        raise ValueError(f"animation names must be 1..{max_name_bytes} UTF-8 bytes without newline or NUL")
    if bounds_animation:
        anchor = next((a for a in selected if a["name"] == bounds_animation), None)
        if anchor is None:
            raise ValueError(f"bounds animation is not retained: {bounds_animation}")
        view_bounds = anchor["bounds"]
    else:
        left = min(a["bounds"][0] for a in selected)
        bottom = min(a["bounds"][1] for a in selected)
        right = max(a["bounds"][0] + a["bounds"][2] for a in selected)
        top = max(a["bounds"][1] + a["bounds"][3] for a in selected)
        view_bounds = [left, bottom, right - left, top - bottom]
    return selected, view_bounds


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("skel", type=Path)
    parser.add_argument("atlas", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--animation")
    parser.add_argument("--behavior", choices=("single", "arknights"), default="single")
    parser.add_argument("--bounds-animation", help="anchor the viewport to a retained animation")
    args = parser.parse_args()
    command = [str(args.probe.resolve()), "inspect", str(args.skel), str(args.atlas)]
    if args.animation:
        command.append(args.animation)
    report = json.loads(subprocess.check_output(command))
    retained, view_bounds = retained_animations(
        report, args.behavior, args.animation, args.bounds_animation)
    atlas_bytes = args.atlas.read_bytes()
    image_name = atlas_bytes.decode().strip().splitlines()[0]
    image_path = args.atlas.parent / image_name
    image = Image.open(image_path).convert("RGBA")
    rgba = np.asarray(image)
    height, width = rgba.shape[:2]
    if max(width, height) > 4096:
        raise ValueError("atlas exceeds 4096 pixels")

    sample = np.array(image.resize((min(width, 768), min(height, 768))))
    faded = sample[::4, ::4].reshape(-1, 4)
    variants = [sample.reshape(-1, 4)]
    for alpha in (64, 128, 192):
        p = faded.copy()
        p[:, 3] = (p[:, 3].astype(np.uint16) * alpha // 255).astype(np.uint8)
        variants.append(p)
    sample = np.concatenate(variants)
    sample = sample[sample[:, 3] > 0]
    if not len(sample):
        raise ValueError("empty transparent atlas")
    sample = np.rint(premul(sample)).astype(np.uint8)
    quantized = Image.fromarray(sample.reshape(-1, 1, 4)).quantize(
        colors=254, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
    qpal = np.array(quantized.getpalette("RGBA"), dtype=np.uint8).reshape(-1, 4)[:254]
    colors = []
    for r, g, b, a in qpal:
        if not a:
            continue
        c = (min(255, round(int(r)*255/int(a))), min(255, round(int(g)*255/int(a))),
             min(255, round(int(b)*255/int(a))), int(a))
        if c not in colors:
            colors.append(c)
    palette = np.zeros((256, 4), dtype=np.uint8)
    palette[1:len(colors)+1] = colors
    palette[255] = (255, 0, 255, 255)
    tree = cKDTree(metric(palette[:len(colors)+1]))

    def index(p):
        _, ids = tree.query(metric(p).reshape(-1, 4), workers=1)
        ids[p.reshape(-1, 4)[:, 3] == 0] = 0
        return ids.astype(np.uint8)

    pixels = np.empty(width*height, dtype=np.uint8)
    flat = rgba.reshape(-1, 4)
    for start in range(0, len(flat), 65536):
        pixels[start:start+65536] = index(flat[start:start+65536])
    src = palette.astype(np.float64)[:, None, :]
    dst = palette.astype(np.float64)[None, :, :]
    sa, da = src[..., 3:4]/255, dst[..., 3:4]/255
    oa = sa+da*(1-sa)
    rgb = np.divide(src[..., :3]*sa+dst[..., :3]*da*(1-sa), oa,
                    out=np.zeros((256, 256, 3)), where=oa > 0)
    composed = np.rint(np.concatenate((rgb, oa*255), axis=2)).clip(0, 255).astype(np.uint8)
    blend = index(composed).reshape(256, 256)
    blend[0, :] = np.arange(256)
    blend[:, 0] = np.arange(256)
    for i in range(1, len(colors)+1):
        if palette[i, 3] == 255:
            blend[i, :] = i

    keys = np.arange(65536, dtype=np.uint32)
    a = ((keys >> 12)*16+8).astype(np.float32)
    a[keys >> 12 == 15] = 255
    lookup = np.empty((65536, 4), dtype=np.float32)
    lookup[:, 3] = a*2
    for channel, shift in enumerate((8, 4, 0)):
        lookup[:, channel] = np.minimum(((keys >> shift)&15)*16+8, a)
    _, nearest = tree.query(lookup, workers=1)
    nearest = nearest.astype(np.uint8)

    p32 = (palette[:, 3].astype(np.uint32)<<24 | palette[:, 0].astype(np.uint32)<<16 |
           palette[:, 1].astype(np.uint32)<<8 | palette[:, 2].astype(np.uint32))
    skel_bytes = args.skel.read_bytes()
    name = "\n".join(a["name"] for a in retained).encode("utf-8")
    package_format = "SPC8PK02" if args.behavior == "arknights" else "SPC8PK01"
    digest = b"".join(hashlib.sha256(b).digest() for b in
                      (skel_bytes, atlas_bytes, image_path.read_bytes()))
    header = package_format.encode("ascii") + struct.pack(
        "<5I4f", len(skel_bytes), len(atlas_bytes), width, height, len(name), *view_bounds) + digest
    assert len(header) == 140
    payload = b"".join((p32.astype("<u4").tobytes(), blend.tobytes(), nearest.tobytes(),
                        pixels.tobytes(), skel_bytes, atlas_bytes, name))
    checksum = zlib.crc32(payload, zlib.crc32(header))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(header + struct.pack("<I", checksum) + payload)
    report.update({"format": package_format, "animation": retained[0]["name"],
                   "behavior": args.behavior,
                   "retained_animations": [a["name"] for a in retained],
                   "view_bounds": view_bounds, "bounds_animation": args.bounds_animation,
                   "atlas_size": [width, height], "colors": len(colors),
                   "source_sha256": [digest[i:i+32].hex() for i in range(0, 96, 32)],
                   "package_sha256": hashlib.sha256(args.output.read_bytes()).hexdigest()})
    args.output.with_suffix(".json").write_text(json.dumps(report, ensure_ascii=False, indent=2)+"\n")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
