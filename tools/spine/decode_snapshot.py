#!/usr/bin/env python3
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("prefix", type=Path)
    parser.add_argument("--width", type=int, default=720)
    parser.add_argument("--height", type=int, default=1280)
    a = parser.parse_args()
    planes = json.loads(a.prefix.with_suffix(".json").read_text())
    canvas = Image.new("RGBA",(a.width,a.height),(0,0,0,255))
    for plane in sorted(planes,key=lambda p:p["properties"].get("zpos",0)):
        p = plane["properties"]
        if not p.get("CRTC_ID",0):
            continue
        w,h,pitch = plane["width"],plane["height"],plane["pitch"]
        raw = Path(f"{a.prefix}-{plane['plane']}.raw").read_bytes()
        if len(raw) != plane["bytes"]:
            raise ValueError(f"plane {plane['plane']} has {len(raw)} bytes, expected {plane['bytes']}")
        fmt = plane["format"].to_bytes(4,"little").decode()
        if fmt == "C8  ":
            palette = np.frombuffer(a.prefix.with_suffix(".palette").read_bytes(),dtype="<u4")
            if palette.size != 256:
                raise ValueError("expected a 256-entry mixer palette")
            indices = np.frombuffer(raw,dtype=np.uint8).reshape(h,pitch)[:,:w]
            argb = palette[indices]
            rgba = np.stack([(argb>>16)&255,(argb>>8)&255,argb&255,argb>>24],axis=-1).astype(np.uint8)
        elif fmt == "RG16":
            rgb = np.frombuffer(raw,dtype="<u2").reshape(h,pitch//2)[:,:w]
            rgba = np.stack([((rgb>>11)&31)*255//31,((rgb>>5)&63)*255//63,
                             (rgb&31)*255//31,np.full_like(rgb,255)],axis=-1).astype(np.uint8)
        elif fmt in ("AR24", "XR24"):
            bgra = np.frombuffer(raw, dtype=np.uint8).reshape(h, pitch)[:, :w * 4].reshape(h, w, 4)
            rgba = bgra[:, :, [2, 1, 0, 3]].copy()
            if fmt == "XR24":
                rgba[:, :, 3] = 255
        elif fmt == "NV12":
            y = np.frombuffer(raw,dtype=np.uint8,count=h*pitch).reshape(h,pitch)[:,:w].astype(float)
            uv = np.frombuffer(raw,dtype=np.uint8,offset=plane["uv_offset"]).reshape((h+1)//2,plane["uv_pitch"])[:,:w]
            u = np.repeat(np.repeat(uv[:,0::2],2,0),2,1)[:h,:w].astype(float)-128
            v = np.repeat(np.repeat(uv[:,1::2],2,0),2,1)[:h,:w].astype(float)-128
            y = (y-16)*255/219
            if p.get("COLOR_ENCODING",1) == 1:
                r,g,b = y+1.792741*v,y-.213249*u-.532909*v,y+2.112402*u
            else:
                r,g,b = y+1.596027*v,y-.391762*u-.812968*v,y+2.017232*u
            rgba = np.stack([r,g,b,np.full_like(y,255)],axis=-1).clip(0,255).astype(np.uint8)
        else:
            raise ValueError(f"unsupported plane format: {fmt!r}")
        x,y = p.get("CRTC_X",0),p.get("CRTC_Y",0)
        if x>=2**63: x-=2**64
        if y>=2**63: y-=2**64
        dw,dh = p.get("CRTC_W",w),p.get("CRTC_H",h)
        if dw<=0 or dh<=0 or x>=a.width or y>=a.height or x+dw<=0 or y+dh<=0:
            continue
        sx,sy = p.get("SRC_X",0)>>16,p.get("SRC_Y",0)>>16
        sw,sh = p.get("SRC_W",w<<16)>>16,p.get("SRC_H",h<<16)>>16
        rgba[:,:,3] = (rgba[:,:,3].astype(np.uint32)*p.get("alpha",65535)//65535).astype(np.uint8)
        image = Image.fromarray(rgba).crop((sx,sy,sx+sw,sy+sh)).resize((dw,dh),Image.Resampling.BILINEAR)
        canvas.alpha_composite(image,(x,y))
    canvas.convert("RGB").save(a.prefix.with_suffix(".png"))


if __name__ == "__main__":
    main()
