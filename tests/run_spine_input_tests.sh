#!/bin/sh
set -eu

spine_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
exec python3 - "$spine_test_root" "$@" <<'PY'
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import sys

root = Path(sys.argv[1])
parser = argparse.ArgumentParser(description="复用现有 PC 构建的编译选项，运行 Spine 配置与触控路由回归")
default_build = root / "build_pc"
if not (default_build / "compile_commands.json").is_file():
    default_build = root / "build/spine-pc"
parser.add_argument("pc_build", nargs="?", type=Path, default=default_build,
                    help="已配置并生成 compile_commands.json 的 Spine PC 构建目录")
parser.add_argument("--output", type=Path, help="测试输出目录，默认 PC 构建目录下 spine-input-tests")
args = parser.parse_args(sys.argv[2:])
database = args.pc_build.resolve() / "compile_commands.json"
if not database.is_file():
    parser.error(f"缺少 {database}；请先配置 TARGET_PC=ON、EPASS_ENABLE_SPINE=ON 的 PC 构建")

entries = []
for entry in json.loads(database.read_text()):
    command = entry.get("arguments") or shlex.split(entry["command"])
    source = Path(entry["file"])
    if not source.is_absolute():
        source = Path(entry["directory"]) / source
    if source.resolve() == root / "src/prts/operators.c" and "-DEPASS_PC_TARGET" in command:
        entries.append((entry, command, source.resolve()))
if not entries:
    parser.error("编译数据库不包含本仓库 PC 目标的 src/prts/operators.c")
entry, command, source = min(entries, key=lambda item: "app_pc_720" not in " ".join(item[1]))
if "-DEPASS_ENABLE_SPINE=1" not in command:
    parser.error("该 PC 构建未启用 Spine")

flags = []
skip = False
for argument in command:
    if skip:
        skip = False
        continue
    if argument in ("-o", "-MF", "-MT", "-MQ"):
        skip = True
        continue
    if argument in ("-c", "-MD", "-MMD", "-MP"):
        continue
    candidate = Path(argument)
    if not candidate.is_absolute():
        candidate = Path(entry["directory"]) / candidate
    if candidate == source:
        continue
    flags.append(argument)

output = (args.output or args.pc_build / "spine-input-tests").resolve()
output.mkdir(parents=True, exist_ok=True)
for name, dependencies in (
    ("test_spine_options", ("src/utils/misc.c", "src/utils/cJSON.c")),
    ("test_spine_touch", ("src/driver/input_gestures.c", "src/utils/log.c")),
):
    executable = output / name
    # Release 数据库带 NDEBUG；测试必须保留断言，未调用的应用函数由 gc-sections 丢弃。
    arguments = flags + ["-O1", "-UNDEBUG", "-ffunction-sections", "-fdata-sections",
                         "-Wl,--gc-sections", str(root / "tests" / f"{name}.c")]
    arguments += [str(root / path) for path in dependencies]
    subprocess.run(arguments + ["-o", str(executable), "-lm"], cwd=entry["directory"], check=True)
    subprocess.run([str(executable)], check=True)
PY
