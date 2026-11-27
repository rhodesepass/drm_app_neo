#!/usr/bin/env python3
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


def replace_manifest(package, names, magic=b"SPC8PK02"):
    size = struct.unpack_from("<I", package, 24)[0]
    header = bytearray(package[:144])
    header[:8] = magic
    struct.pack_into("<I", header, 24, len(names))
    payload = package[144:-size] + names
    struct.pack_into("<I", header, 140, zlib.crc32(payload, zlib.crc32(header[:140])))
    return header + payload


def test_selection():
    path = Path(__file__).resolve().parents[1] / "tools/spine/prepare.py"
    spec = importlib.util.spec_from_file_location("prepare_spine", path)
    prepare = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(prepare)
    report = {"animation": "Idle", "animations": [
        {"name": "Special", "duration": 5, "bounds": [-10, -20, 20, 40]},
        {"name": "Idle", "duration": 3, "bounds": [0, 0, 10, 10]},
        {"name": "Interact", "duration": 6, "bounds": [-20, -5, 25, 30]},
        {"name": "Start", "duration": 0, "bounds": [0, 0, 1, 1]},
        {"name": "Default", "duration": 1, "bounds": [-100, -100, 200, 200]},
    ]}
    select = prepare.retained_animations
    retained, bounds = select(report, "arknights", None, None)
    assert [a["name"] for a in retained] == ["Idle", "Special", "Interact"]
    assert bounds == [-20, -20, 30, 45]
    retained, bounds = select(report, "arknights", "Special", "Idle")
    assert retained[0]["name"] == "Special" and bounds == [0, 0, 10, 10]
    retained, bounds = select(report, "single", None, None)
    assert [a["name"] for a in retained] == ["Idle"] and bounds == [0, 0, 10, 10]
    for default, anchor in (("Start", None), ("Default", None), (None, "Start")):
        try:
            select(report, "arknights", default, anchor)
        except ValueError:
            pass
        else:
            raise AssertionError((default, anchor))
    no_idle = {"animation": "Special", "animations": [report["animations"][0]]}
    try:
        select(no_idle, "arknights", None, None)
    except ValueError:
        pass
    else:
        raise AssertionError("arknights accepted a package without Idle")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("probe", type=Path)
    parser.add_argument("single_package", type=Path)
    parser.add_argument("multi_package", type=Path)
    parser.add_argument("--cycles", type=int, default=5)
    args = parser.parse_args()
    test_selection()
    probe = str(args.probe.resolve())

    def run(*command, success=True):
        result = subprocess.run([probe, *map(str, command)], capture_output=True, text=True)
        expected = 0 if success else 1
        assert result.returncode == expected, (command, result.returncode, result.stderr)
        return json.loads(result.stdout) if success else None

    original = args.multi_package.read_bytes()
    assert original[:8] == b"SPC8PK02"
    assert args.single_package.read_bytes()[:8] == b"SPC8PK01"
    single = run("list", args.single_package)
    multi = run("list", args.multi_package)
    assert len(single["animations"]) == 1
    names = [a["name"] for a in multi["animations"]]
    assert 2 <= len(names) <= 8 and multi["animation"] == names[0]
    report = json.loads(args.multi_package.with_suffix(".json").read_text())
    assert names == report["retained_animations"]
    assert all(abs(a - b) < 0.001 for a, b in
               zip(struct.unpack_from("<4f", original, 28), report["view_bounds"]))
    with tempfile.TemporaryDirectory(prefix="spine-multi-test-") as temp:
        temp = Path(temp)
        manifest = "\n".join(names).encode()
        malformed = [
            b"", b"\n", manifest + b"\n", b"\n" + manifest,
            names[0].encode() + b"\n\n" + names[1].encode(),
            names[0].encode() + b"\n" + names[0].encode(),
            manifest + b"\n__missing__", manifest + b"\0", manifest + b"\r",
            names[0].encode() + b"\n\xff", b"x" * 128,
            b"\n".join([names[0].encode()] * 9), b"x" * 1025,
        ]
        for index, value in enumerate(malformed):
            bad = temp / f"bad-manifest-{index}.spc8"
            bad.write_bytes(replace_manifest(original, value))
            run("list", bad, success=False)
        for selected in (names[::-1], names[:1]):
            variant = temp / "valid-manifest.spc8"
            variant.write_bytes(replace_manifest(original, "\n".join(selected).encode()))
            loaded = run("list", variant)
            assert loaded["animation"] == selected[0]
            assert [a["name"] for a in loaded["animations"]] == selected
        default_image = temp / "default.ppm"
        selected_image = temp / "selected.ppm"
        run("render", args.multi_package, 360, 640, 0, default_image, 1.8)
        run("render", args.multi_package, 360, 640, 0, selected_image, 1.8, names[0])
        assert default_image.read_bytes() == selected_image.read_bytes()
        for animation in multi["animations"]:
            name, duration = animation["name"], animation["duration"]
            for frame, seconds in enumerate((0, duration / 3)):
                run("render", args.multi_package, 360, 640, seconds,
                    temp / f"frame-{frame}.ppm", 1.8, name)
            run("bench", args.multi_package, 360, 640, 2, 1.8, name)
        missing = "__missing__"
        run("render", args.multi_package, 360, 640, 0, selected_image, 1.8, missing, success=False)
        not_retained = next(name for name in names if name != single["animation"])
        run("render", args.single_package, 360, 640, 0, selected_image, 1.8,
            not_retained, success=False)
    for package in (args.single_package, args.multi_package):
        result = run("switch-cycle", package, args.cycles)
        assert result["stable_buffers"] and result["stable_default_frame"]
        assert result["missing_animation_rejected"]
        print(json.dumps(result))
    print("PASS: PK01 compatibility, PK02 retained animations, shared viewport, explicit selection, "
          "CRC-valid malformed manifests, repeated switching and return to default")


if __name__ == "__main__":
    main()
