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
    parser = argparse.ArgumentParser()
    parser.add_argument("app", type=Path)
    parser.add_argument("multi_package", type=Path)
    parser.add_argument("single_package", type=Path)
    parser.add_argument("video", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    socket_path = Path("/tmp/epass_drm_app.sock")
    if socket_path.exists():
        raise RuntimeError("another app socket exists; stop that app before testing")
    assets = root / "pcdata/assets"
    if assets.exists():
        raise RuntimeError("choose a fresh output directory")
    template_path = Path(__file__).resolve().parents[2] / "testdata/spine_angel2/epconfig.json"
    template = json.loads(template_path.read_text())
    for index, name in enumerate(("behavior", "legacy", "idle_only", "custom")):
        folder = assets / name
        folder.mkdir(parents=True)
        config = copy.deepcopy(template)
        config["name"] = name
        config["uuid"] = f"55dd8060-613b-4eaf-b725-1e19d7bfb0c{index}"
        shutil.copyfile(args.video, folder / "loop.mp4")
        options = config["overlay"]["options"]
        options.update(asset="character.spc8", speed=5, duration=100000)
        if name in ("behavior", "idle_only"):
            options.update(behavior="arknights", special_cooldown=0, special_probability=1)
        if name == "custom":
            config["overlay"] = {"type": "custom", "options": {
                "appear_time": 100000, "duration": 100000,
                "elements": [{"type": "rect", "x": 80, "y": 160,
                              "w": 200, "h": 300, "color": "#33AAFF"}]}}
        else:
            source = args.multi_package if name == "behavior" else args.single_package
            shutil.copyfile(source, folder / "character.spc8")
        (folder / "epconfig.json").write_text(json.dumps(config, ensure_ascii=False, indent=2) + "\n")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    env.pop("EPASS_SHOT", None)
    env.pop("EPASS_SHOT_MS", None)
    events = []
    log = (root / "app.log").open("w")
    proc = subprocess.Popen([str(args.app.resolve())], cwd=root, env=env,
                            stdout=log, stderr=subprocess.STDOUT)

    def request(op, payload=b"", expected=0):
        with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as channel:
            channel.settimeout(3)
            channel.connect(str(socket_path))
            channel.sendall(struct.pack("<i", op) + payload)
            response = channel.recv(4096)
        code = struct.unpack_from("<i", response)[0]
        assert code == expected, (op, code, expected)
        return response[4:]

    def status():
        wire = request(22)
        assert len(wire) == struct.calcsize("<III128sffIIII"), len(wire)
        active, interactive, pending, name, seconds, duration, tl, th, il, ih = struct.unpack(
            "<III128sffIIII", wire)
        return {"active": bool(active), "interactive": bool(interactive), "pending": bool(pending),
                "animation": name.split(b"\0", 1)[0].decode(), "time": seconds, "duration": duration,
                "transitions": tl | th << 32, "interactions": il | ih << 32}

    def wait_for(description, condition, timeout=10):
        deadline = time.monotonic() + timeout
        latest = None
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                raise RuntimeError(f"app exited during {description}: {proc.returncode}")
            latest = condition()
            if latest:
                return latest
            time.sleep(.05)
        raise AssertionError(f"timed out waiting for {description}; latest Spine status: {status()}")

    def animation(name):
        value = status()
        return value if value["active"] and value["animation"] == name else None

    def record(event, value=None):
        entry = {"event": event, "status": value if value is not None else status()}
        events.append(entry)
        print(json.dumps(entry), flush=True)

    def switch(name):
        wait_for("PRTS idle", lambda: struct.unpack("<iii", request(4))[0] == 0)
        request(5, struct.pack("<i", indices[name]))
        wait_for(f"operator {name}", lambda: (lambda s: s[0] == 0 and s[2] == indices[name])(
            struct.unpack("<iii", request(4))))

    try:
        wait_for("IPC socket", socket_path.exists, timeout=15)
        request(7, b"\x01")
        _, count, _ = struct.unpack("<iii", request(4))
        indices = {}
        for index in range(count):
            info = request(6, struct.pack("<i", index))
            indices[info[4:44].split(b"\0", 1)[0].decode()] = index
        assert set(indices) == {"behavior", "legacy", "idle_only", "custom"}, indices
        # IPC starts before the queued first video transition reaches the PRTS worker.
        time.sleep(2)
        switch("custom")
        wait_for("initial Spine deactivation", lambda: not status()["active"])
        switch("behavior")
        first = wait_for("initial Idle", lambda: animation("Idle"))
        assert first["interactive"] and first["interactions"] == 0, first
        record("initial_idle", first)
        special = wait_for("automatic Special", lambda: animation("Special"))
        assert special["transitions"] == 1 and special["interactions"] == 0, special
        record("automatic_special", special)
        request(21)
        interact = wait_for("Interact interrupting Special", lambda: animation("Interact"))
        assert interact["interactions"] == 1 and interact["transitions"] == 2, interact
        record("special_interrupted", interact)
        previous = interact["time"]
        for _ in range(12):
            request(21)
            time.sleep(.05)
            current = status()
            assert current["animation"] == "Interact" and current["interactions"] == 1, current
            assert current["transitions"] == 2 and current["time"] >= previous, current
            previous = current["time"]
        record("repeated_taps_do_not_restart", current)
        idle = wait_for("return to Idle", lambda: animation("Idle"))
        assert idle["interactions"] == 1 and idle["transitions"] == 3, idle
        record("returned_idle", idle)
        request(21)
        second = wait_for("Interact from Idle", lambda: animation("Interact"))
        assert second["interactions"] == 2, second
        record("idle_interacted", second)
        switch("custom")
        wait_for("Spine deactivation", lambda: not status()["active"])
        request(21, expected=4)
        record("custom_rejects_interaction")
        switch("legacy")
        legacy = wait_for("legacy Idle", lambda: animation("Idle"))
        assert not legacy["interactive"], legacy
        request(21, expected=4)
        record("legacy_pk01", legacy)
        switch("idle_only")
        fallback = wait_for("Idle-only behavior", lambda: animation("Idle"))
        assert not fallback["interactive"], fallback
        request(21, expected=4)
        time.sleep(2.2)
        fallback = status()
        assert fallback["animation"] == "Idle" and fallback["transitions"] == 0, fallback
        record("missing_optional_animations", fallback)
        switch("behavior")
        reloaded = wait_for("reloaded interactive Idle", lambda: (lambda s: s if
            s["active"] and s["interactive"] and s["animation"] == "Idle" else None)(status()))
        assert reloaded["interactions"] == 0 and reloaded["transitions"] == 0, reloaded
        request(21)
        reloaded = wait_for("reloaded Interact", lambda: animation("Interact"))
        assert reloaded["interactions"] == 1, reloaded
        record("reloaded_interaction", reloaded)
        request(14, struct.pack("<i", 0))
        proc.wait(timeout=15)
        assert proc.returncode == 0, proc.returncode
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        log.close()
        (root / "events.json").write_text(json.dumps(events, indent=2) + "\n")
    text = (root / "app.log").read_text()
    assert "Overlay Worker Thread Ended" in text
    assert "mp_decode(ffmpeg) Thread Ended" in text
    assert "spine: rendering failed" not in text
    assert "spine: animation switch failed" not in text
    assert not socket_path.exists(), "IPC socket remained after normal exit"
    print("PASS: complete PC app, automatic Special, Special interrupted by Interact, repeated taps, "
          "return to Idle, PK01 fallback, custom overlay cleanup, reload and orderly exit")


if __name__ == "__main__":
    main()
