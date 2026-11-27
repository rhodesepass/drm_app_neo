#!/usr/bin/env python3
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def main():
    p = argparse.ArgumentParser()
    p.add_argument("probe", type=Path)
    p.add_argument("package", type=Path)
    a = p.parse_args()
    probe = str(a.probe.resolve())
    package = a.package.resolve()
    report = json.loads(package.with_suffix(".json").read_text())
    duration = next(x["duration"] for x in report["animations"] if x["name"] == report["animation"])
    with tempfile.TemporaryDirectory(prefix="spine-test-") as tmp:
        tmp = Path(tmp)
        def render(path, width, height, time, out, scale="1"):
            return subprocess.run([probe,"render",str(path),str(width),str(height),str(time),str(out),scale],
                                  capture_output=True,text=True)
        for w,h in ((360,640),(720,1280)):
            outputs = []
            for i,t in enumerate((0,duration,duration/3)):
                out = tmp/f"{w}-{i}.ppm"
                r = render(package,w,h,t,out,"1.8")
                assert r.returncode == 0, r.stderr
                outputs.append(out.read_bytes())
            assert outputs[0] == outputs[1], "loop boundary differs from first frame"
            assert outputs[0] != outputs[2], "animation did not advance"
        original = package.read_bytes()
        corruptions = [b"",original[:143],original[:-1],original+b"x"]
        changed = bytearray(original); changed[-100] ^= 1; corruptions.append(changed)
        for i,b in enumerate(corruptions):
            bad = tmp/f"bad-{i}.spc8"; bad.write_bytes(b)
            r = render(bad,720,1280,0,tmp/"bad.ppm")
            assert r.returncode == 1, (i,r.returncode,r.stderr)
        for w,h,t,scale in ((0,1280,0,"1"),(4097,1280,0,"1"),(720,1280,-1,"1"),(720,1280,0,"nan")):
            r = render(package,w,h,t,tmp/"bad.ppm",scale)
            assert r.returncode == 1, r.stderr
    r = subprocess.run([probe,"cycle",str(package),"50"],capture_output=True,text=True)
    assert r.returncode == 0, r.stderr
    print(r.stdout.strip())
    print("PASS: both screen sizes, loop boundary, motion, malformed package, invalid geometry, 50 load/render/free cycles")


if __name__ == "__main__":
    main()
