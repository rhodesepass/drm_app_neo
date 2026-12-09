"""用真实 MP4 检查 D1s 播放准入。只替换 V4L2 的打开、提交和关闭。"""
import json
from pathlib import Path
import subprocess
import tempfile

APP = Path(__file__).resolve().parents[1]
LIB = APP.parent / "srgnvdec"
FRAMES = 6


def run(*args):
    return subprocess.check_output(args, text=True)


def build(tmp):
    build_dir = tmp / "build"
    run("cmake", "-S", LIB, "-B", build_dir, "-DSRGNVDEC_WITH_H265=ON",
        "-DSRGNVDEC_BUILD_TOOLS=OFF", "-DBUILD_SHARED_LIBS=OFF")
    run("cmake", "--build", build_dir, "-j4")
    exe = tmp / "probe"
    run("cc", "-Wall", "-Wextra", "-Werror", "-DSRGNVDEC_UAPI_PRESTABLE=0",
        "-DSRGNVDEC_HAVE_H265=1", "-DSRGNVDEC_HAVE_PP=0", "-DSRGNVDEC_HAVE_MP4=1",
        "-I", LIB / "include", "-I", APP / "src",
        APP / "tests/d1s_video_probe.c", APP / "src/render/video_d1s_buffers.c",
        APP / "src/render/video_memory_budget.c", build_dir / "libsrgnvdec.a",
        "-Wl,--wrap=vdec_open,--wrap=vdec_close,--wrap=vdec_decode", "-pthread", "-o", exe)
    return exe


def encode(path, codec, size, params, fmt="yuv420p"):
    common = "threads=1" if codec == "x264" else "pools=1:frame-threads=1:log-level=error"
    run("ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
        f"testsrc2=size={size}:rate=30", "-filter_threads", "1", "-pix_fmt", fmt,
        "-frames:v", str(FRAMES), "-c:v", "lib" + codec, "-preset", "veryfast",
        "-" + codec + "-params", common + ":" + params, path)


def invalid_samples(path, codec):
    probes = json.loads(run("ffprobe", "-v", "error", "-show_packets",
                            "-show_entries", "packet=pos,size", "-of", "json", path))["packets"]
    packets = [(int(p["pos"]), int(p["size"])) for p in probes]
    for i in (0, 2):
        data = bytearray(path.read_bytes())
        pos, size = packets[i]
        assert 0 < int.from_bytes(data[pos:pos + 4], "big") <= size - 4
        data[pos + 4] |= 0x80  # 两种编码都要求 forbidden_zero_bit 为零。
        bad = path.with_name(f"{path.stem}-bad-{i}.mp4")
        bad.write_bytes(data)
        yield bad, -1, i

    (pos, size), (next_pos, next_size) = packets[:2]
    assert next_pos == pos + size
    data = bytearray(path.read_bytes())
    nal_header = b"\x0c" if codec == "x264" else b"\x4c\x01"
    filler = nal_header + b"\xff" * (size - 5 - len(nal_header)) + b"\x80"
    data[pos:next_pos] = len(filler).to_bytes(4, "big") + filler
    bad = path.with_name(path.stem + "-no-picture.mp4")
    bad.write_bytes(data)
    yield bad, -1, 0

    data = bytearray(path.read_bytes())
    data[pos:next_pos + next_size] = data[next_pos:next_pos + next_size] + data[pos:next_pos]
    sizes = data.index(b"stsz", next_pos + next_size) + 16
    assert int.from_bytes(data[sizes:sizes + 4], "big") == size
    data[sizes:sizes + 8] = next_size.to_bytes(4, "big") + size.to_bytes(4, "big")
    bad = path.with_name(path.stem + "-starts-with-inter.mp4")
    bad.write_bytes(data)
    yield bad, -3, 0


def with_unused_sps(active, other):
    # x264 的活动 SPS 编号为 1，配置中另存一组尺寸不同、未被引用的 SPS 0。
    extra = other.read_bytes()
    cfg = extra.index(b"avcC") + 4
    size = int.from_bytes(extra[cfg + 6:cfg + 8], "big")
    record = extra[cfg + 6:cfg + 8 + size]
    data = bytearray(active.read_bytes())
    start = data.index(b"moov")
    for box in (b"moov", b"trak", b"mdia", b"minf", b"stbl", b"stsd", b"avc1", b"avcC"):
        pos = data.index(box, start)
        size = int.from_bytes(data[pos - 4:pos], "big")
        data[pos - 4:pos] = (size + len(record)).to_bytes(4, "big")
        start = pos + 4
    assert data[start + 5] & 31 == 1
    data[start + 5] += 1
    data[start + 6:start + 6] = record
    path = active.with_name("avc-multiple-sps.mp4")
    path.write_bytes(data)
    return path


def main():
    with tempfile.TemporaryDirectory(prefix="d1s-admission-") as tmp:
        tmp = Path(tmp)
        exe = build(tmp)
        # 6 帧通过只证明准入和提交顺序。
        cases = [
            ("avc-low", "x264", "384x640", "ref=1:bframes=0", "yuv420p", 0),
            ("avc-720", "x264", "720x1280", "ref=4:bframes=2:sps-id=1", "yuv420p", 0),
            ("avc-1080-low", "x264", "1920x1080", "ref=1:bframes=0", "yuv420p", 0),
            ("avc-1080-ref8", "x264", "1920x1080", "ref=8:bframes=2", "yuv420p", -4),
            ("avc-two-slices", "x264", "320x256", "slices=2", "yuv420p", -3),
            ("avc-high422", "x264", "320x256", "ref=2", "yuv422p", -3),
            ("avc-high10", "x264", "320x256", "ref=2", "yuv420p10le", -3),
            ("avc-mbaff", "x264", "320x256", "tff=1", "yuv420p", -3),
            ("hevc-720-wpp", "x265", "720x1280", "wpp=1:ref=3:bframes=2", "yuv420p", 0),
            ("hevc-1080-low", "x265", "1920x1080", "ref=1:bframes=0", "yuv420p", 0),
            ("hevc-1080-ref6", "x265", "1920x1080", "ref=6:bframes=4", "yuv420p", -4),
            ("hevc-ctu32", "x265", "384x640", "ctu=32:wpp=0", "yuv420p", 0),
            ("hevc-scaling-list", "x265", "320x256", "scaling-list=default", "yuv420p", -3),
            ("hevc-main10", "x265", "320x256", "ref=1", "yuv420p10le", -3),
            ("hevc-two-slices", "x265", "320x256", "wpp=1:slices=2", "yuv420p", -3),
            ("hevc-1440p", "x265", "2560x1440", "bframes=0", "yuv420p", -3),
        ]
        checks = []
        for name, codec, size, params, fmt, expected in cases:
            path = tmp / (name + ".mp4")
            encode(path, codec, size, params, fmt)
            checks.append((path, expected, FRAMES if expected == 0 else 0))
            if name in ("avc-low", "hevc-720-wpp"):
                checks.extend(invalid_samples(path, codec))
                checks.append((path, 0, FRAMES))
            if name == "avc-720":
                checks.append((with_unused_sps(path, tmp / "avc-low.mp4"), 0, FRAMES))
        for filename in ("intro.mp4", "loop_1.mp4"):
            path = APP / "assets/fallback" / filename
            count = int(run("ffprobe", "-v", "error", "-select_streams", "v:0",
                            "-show_entries", "stream=nb_frames", "-of", "csv=p=0", path))
            checks.append((path, 0, count))
        rows = run(exe, *(c[0] for c in checks)).splitlines()
        assert len(rows) == len(checks), rows
        for (path, expected, accepted), row in zip(checks, rows):
            rc, opened, submitted, stopped, refs, floor, dma = map(int, row.split())
            print(f"{path.stem:22} rc={rc:2} open={opened} submitted={submitted}"
                  f" refs={refs:2} floor={floor:2} DMA={dma / 1048576:.2f} MiB")
            assert rc == expected, (path.stem, row, expected)
            assert (opened, submitted, stopped) == (int(accepted != 0), accepted, accepted)
        for filename in ("avc-low.mp4", "hevc-720-wpp.mp4"):
            path = tmp / filename
            failed, recovered = run(exe, "--fail-third", path, path).splitlines()
            assert list(map(int, failed.split()[:4])) == [-1, 1, 3, 2], failed
            assert list(map(int, recovered.split()[:4])) == [0, 1, FRAMES, FRAMES], recovered


if __name__ == "__main__":
    main()
