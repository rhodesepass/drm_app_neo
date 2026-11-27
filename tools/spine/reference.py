#!/usr/bin/env python3
import argparse
import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image


def main():
    p = argparse.ArgumentParser()
    p.add_argument("skel", type=Path)
    p.add_argument("atlas", type=Path)
    p.add_argument("package", type=Path)
    p.add_argument("--probe", type=Path, required=True)
    p.add_argument("--time", type=float, default=0)
    p.add_argument("--scale", type=float, default=1)
    p.add_argument("--width", type=int, default=720)
    p.add_argument("--height", type=int, default=1280)
    p.add_argument("--output", type=Path, required=True)
    a = p.parse_args()
    report = json.loads(a.package.with_suffix(".json").read_text())
    selected = next(x for x in report["animations"] if x["name"] == report["animation"])
    scene = json.loads(subprocess.check_output([str(a.probe), "scene", str(a.skel), str(a.atlas),
                                               selected["name"], str(a.time)]))
    atlas_name = a.atlas.read_text().strip().splitlines()[0]
    tex = np.asarray(Image.open(a.atlas.parent/atlas_name).convert("RGBA"), dtype=np.float64)/255
    th, tw = tex.shape[:2]
    w, h = a.width, a.height
    x0, y0, bw, bh = selected["bounds"]
    fit = min(w/bw, h/bh)*a.scale
    ox, oy = (w-bw*fit)/2, (h-bh*fit)/2
    out = np.zeros((h, w, 4), dtype=np.float64)
    for part in scene:
        xy = np.array(part["xy"]).reshape(-1,2)
        xy[:,0] = (xy[:,0]-x0)*fit+ox
        xy[:,1] = (y0+bh-xy[:,1])*fit+oy
        uv = np.array(part["uv"]).reshape(-1,2)*[tw,th]
        color = np.array(part["color"])
        for ids in np.array(part["indices"]).reshape(-1,3):
            q = xy[ids]
            ab, ac = q[1]-q[0], q[2]-q[0]
            det = ab[0]*ac[1]-ab[1]*ac[0]
            if abs(det) < 1e-6:
                continue
            left, top = np.maximum(0,np.floor(q.min(axis=0))).astype(int)
            right, bottom = np.minimum([w,h],np.ceil(q.max(axis=0))).astype(int)
            if left>=right or top>=bottom:
                continue
            yy, xx = np.mgrid[top:bottom,left:right]
            dx, dy = xx+.5-q[0,0], yy+.5-q[0,1]
            b = (dx*(q[2,1]-q[0,1])-dy*(q[2,0]-q[0,0]))/det
            c = ((q[1,0]-q[0,0])*dy-(q[1,1]-q[0,1])*dx)/det
            mask = (b>=0)&(c>=0)&(b+c<1)
            yy,xx,b,c = yy[mask],xx[mask],b[mask],c[mask]
            sample = uv[ids[0]]+b[:,None]*(uv[ids[1]]-uv[ids[0]])+c[:,None]*(uv[ids[2]]-uv[ids[0]])
            sample = np.clip(np.floor(sample).astype(int),[0,0],[tw-1,th-1])
            src = tex[sample[:,1],sample[:,0]]*color
            dst = out[yy,xx]
            sa = src[:,3:4]
            out[yy,xx,:3] = src[:,:3]*sa+dst[:,:3]*(1-sa)
            out[yy,xx,3] = src[:,3]+dst[:,3]*(1-src[:,3])
    yy,xx = np.mgrid[:h,:w]
    bg = np.where((xx//24+yy//24)&1,72,112)[...,None]/255
    rgb = np.rint((out[:,:,:3]+bg*(1-out[:,:,3:4]))*255).clip(0,255).astype(np.uint8)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    Image.fromarray(rgb).save(a.output)
    c8path = a.output.with_suffix(".c8.ppm")
    subprocess.run([str(a.probe),"render",str(a.package),str(w),str(h),str(a.time),str(c8path),str(a.scale)],check=True)
    c8 = np.asarray(Image.open(c8path))
    Image.fromarray(c8).save(a.output.with_suffix(".c8.png"))
    error = np.abs(rgb.astype(float)-c8)
    foreground = out[:,:,3] > .05
    print(json.dumps({"foreground_mae_rgb":float(error[foreground].mean()),
                      "foreground_p95_rgb":float(np.percentile(error[foreground],95)),
                      "foreground_pixels":int(foreground.sum())}))


if __name__ == "__main__":
    main()
