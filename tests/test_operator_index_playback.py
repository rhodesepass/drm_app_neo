"""运行方式：python3 tests/test_operator_index_playback.py build_pc/app_pc_720"""

import json
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time


def selected():
    def call(op, data=b""):
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as client:
            client.settimeout(1)
            client.connect("/tmp/epass_drm_app.sock")
            client.sendall(struct.pack("<I", op) + data)
            reply = client.recv(512)
        assert struct.unpack_from("<I", reply)[0] == 0
        return reply[4:]
    index, = struct.unpack_from("<i", call(4), 8)
    reply = call(6, struct.pack("<i", index))
    return reply[4:44].split(b"\0")[0].decode()


def wait_name(expected):
    deadline = time.monotonic() + 9
    while time.monotonic() < deadline:
        try:
            if selected() == expected:
                return
        except (OSError, AssertionError, UnicodeDecodeError, struct.error):
            pass
        time.sleep(.1)
    raise AssertionError(f"未切换到 {expected}")


def main():
    exe = Path(sys.argv[1]).resolve()
    video = Path(__file__).resolve().parents[1] / "testdata/opinfo_custom/loop.mp4"
    with tempfile.TemporaryDirectory() as temp:
        cwd = Path(temp)
        index = cwd / "pcdata/run/epass-operators/catalog.json"
        index.parent.mkdir(parents=True)
        for rel in ("pcdata/assets/main", "pcdata/sd/assets/extra", "pcdata/app", "pcdata/dispimg"):
            (cwd / rel).mkdir(parents=True)
        for rel in ("pcdata/assets/main", "pcdata/sd/assets/extra"):
            (cwd / rel / "clip.mp4").symlink_to(video)

        def item(storage, folder, name):
            uuid = "d3b6c711-7ae0-4b7e-95de-8c8153a201a" + ("1" if storage == "sd" else "2")
            return dict(storage=storage, dirName=folder, config=dict(
                version=2, uuid=uuid, name=name, loop=dict(file="clip.mp4")))

        def publish(*items):
            temporary = index.with_name("next")
            temporary.write_text(json.dumps(dict(items=items)))
            os.replace(temporary, index)

        nand = item("nand", "main", "NAND first")
        sd = item("sd", "extra", "SD only")
        publish(nand)
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", SDL_AUDIODRIVER="dummy")
        log = cwd / "player.log"
        with log.open("wb") as out:
            player = subprocess.Popen([str(exe)], cwd=cwd, env=env, stdout=out, stderr=subprocess.STDOUT)
            try:
                wait_name("NAND first")
                nand["config"]["name"] = "NAND changed"
                publish(nand, sd)
                wait_name("NAND changed")
                publish(sd)
                wait_name("SD only")
                publish()
                wait_name("空素材默认展示")
            finally:
                player.send_signal(signal.SIGTERM)
                try:
                    player.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    player.kill()
                    player.wait()
        data = log.read_text(errors="replace")
        assert data.count("ffmpeg: ./pcdata/assets/main/clip.mp4") == 1, data[-2000:]
        assert "ffmpeg: ./pcdata/sd/assets/extra/clip.mp4" in data


if __name__ == "__main__":
    main()
