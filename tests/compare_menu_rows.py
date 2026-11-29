import os
import subprocess
import sys


def replay(executable, theme, lines, enabled, fail_page=0):
    env = {**os.environ, "EPASS_MENU_ROW_CACHE": str(int(enabled))}
    output = subprocess.check_output([executable, str(theme), str(lines), str(fail_page)], env=env)
    return [line for line in output.splitlines() if line.startswith(b"frame ")]


for exe in sys.argv[1:]:
    count = 0
    for theme in (0, 1):
        for lines in (16, 128):
            ref = replay(exe, theme, lines, False)
            for failure in (0, 1, 7):
                got = replay(exe, theme, lines, True, failure)
                if len(ref) != len(got) or not ref:
                    raise AssertionError((exe, len(ref), len(got)))
                for a, b in zip(ref, got):
                    if a != b:
                        raise AssertionError((exe, theme, lines, failure, a, b))
                count += len(ref)
    print(f"PASS {exe}: {count} 帧含遮挡、切屏、主题重建、快速导航与内存不足")
