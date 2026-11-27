#!/usr/bin/env python3
import argparse
import copy
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import time


def main():
    p = argparse.ArgumentParser()
    p.add_argument("app", type=Path)
    p.add_argument("package", type=Path)
    p.add_argument("video", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    root = a.output.resolve()
    root.mkdir(parents=True,exist_ok=True)
    socket_path = Path("/tmp/epass_drm_app.sock")
    if socket_path.exists():
        raise RuntimeError("another app socket exists; do not run this test alongside another app")
    assets = root/"pcdata/assets"
    if assets.exists():
        raise RuntimeError("choose a fresh output directory")
    template = json.loads((Path(__file__).resolve().parents[2]/"testdata/spine_angel2/epconfig.json").read_text())
    for i,name in enumerate(("spine","static","missing","once")):
        d = assets/name; d.mkdir(parents=True)
        cfg = copy.deepcopy(template)
        cfg["name"] = name
        cfg["uuid"] = f"44dd8060-613b-4eaf-b725-1e19d7bfb0c{i}"
        shutil.copyfile(a.video,d/"loop.mp4")
        if name != "missing":
            shutil.copyfile(a.package,d/"angel2-idle.spc8")
        if name == "static":
            cfg["overlay"] = {"type":"custom","options":{"appear_time":100000,"duration":100000,
                "elements":[{"type":"rect","x":80,"y":160,"w":200,"h":300,"color":"#33AAFF"}]}}
        if name == "once":
            cfg["overlay"]["options"]["loop"] = False
            cfg["overlay"]["options"]["speed"] = 10
        (d/"epconfig.json").write_text(json.dumps(cfg))
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", EPASS_SHOT=str(root/"result.bmp"),EPASS_SHOT_MS="55000")
    log = (root/"app.log").open("w")
    proc = subprocess.Popen([str(a.app.resolve())],cwd=root,env=env,stdout=log,stderr=subprocess.STDOUT)
    def request(op,payload=b""):
        with socket.socket(socket.AF_UNIX,socket.SOCK_SEQPACKET) as s:
            s.settimeout(3); s.connect(str(socket_path)); s.sendall(struct.pack("<i",op)+payload)
            r = s.recv(4096)
            assert struct.unpack_from("<i",r)[0] == 0,(op,r)
            return r[4:]
    try:
        deadline = time.monotonic()+15
        while not socket_path.exists():
            if proc.poll() is not None or time.monotonic()>deadline: raise RuntimeError("app did not start")
            time.sleep(.1)
        request(7,b"\x01")
        status = struct.unpack("<iii",request(4))
        indices = {}
        for i in range(status[1]):
            info = request(6,struct.pack("<i",i))
            name = info[4:44].split(b"\0",1)[0].decode()
            indices[name] = i
        print("operators",indices,flush=True)
        time.sleep(3)
        for name,wait in (("spine",7),("static",2),("spine",3),("missing",2),
                          ("once",3),("static",2),("spine",7)):
            deadline = time.monotonic()+8
            while struct.unpack("<iii",request(4))[0] != 0:
                if time.monotonic()>deadline: raise RuntimeError("PRTS never became idle")
                time.sleep(.1)
            request(5,struct.pack("<i",indices[name]))
            deadline = time.monotonic()+8
            while True:
                state,_,index = struct.unpack("<iii",request(4))
                if state == 0 and index == indices[name]: break
                if time.monotonic()>deadline: raise RuntimeError(f"switch to {name} failed")
                time.sleep(.1)
            time.sleep(wait)
        proc.wait(timeout=25)
        assert proc.returncode == 0,proc.returncode
    finally:
        if proc.poll() is None:
            proc.terminate()
            try: proc.wait(timeout=5)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
        log.close()
    text = (root/"app.log").read_text()
    assert text.count("spine: loaded Idle") >= 4
    assert "spine: fps=" in text
    assert "missing/angel2-idle.spc8" in text
    assert "Overlay Worker Thread Ended" in text
    assert "mp_decode(ffmpeg) Thread Ended" in text
    print("PASS: video + Spine, palette owner changes, missing package, non-looping completion, orderly shutdown")


if __name__ == "__main__":
    main()
