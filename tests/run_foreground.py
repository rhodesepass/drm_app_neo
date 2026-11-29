"""用已锁定的 Spine 运行库示例和单色索引纹理构建测试素材。"""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def vine_package(example):
    skeleton = (example / "vine-pro.skel").read_bytes()
    atlas = (example / "vine.atlas").read_bytes()
    metadata = json.loads((example / "vine-pro.json").read_text())
    bounds = [metadata["skeleton"][k] for k in ("x", "y", "width", "height")]
    size = next(line for line in atlas.decode().splitlines() if line.startswith("size:"))
    width, height = map(int, size.split(":")[1].split(","))
    texture = bytes([1]) * (width * height)
    animation = next(iter(metadata["animations"])).encode()
    palette = struct.pack("<2I", 0, 0xff33dd77) + bytes(254 * 4)
    header = b"SPC8PK01" + struct.pack("<5I4f", len(skeleton), len(atlas), width, height,
                                      len(animation), *bounds)
    header += b"".join(hashlib.sha256(data).digest() for data in (skeleton, atlas, texture))
    tables = bytes([1]) * (2 * 65536)
    payload = palette + tables + texture + skeleton + atlas + animation
    return header + struct.pack("<I", zlib.crc32(payload, zlib.crc32(header))) + payload


if __name__ == "__main__":
    executable, example = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="epass-foreground-") as temp:
        package = Path(temp) / "vine.spc8"
        package.write_bytes(vine_package(example))
        subprocess.run([executable, package], timeout=20, check=True)
