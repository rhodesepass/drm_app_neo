"""完整交互用 xvfb-run -a python3 tests/test_uix_options.py build_pc。
仅验证 IPC 启动顺序用 python3 tests/test_uix_options.py build_pc --startup-only。
"""

import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time


SOCKET = Path("/tmp/epass_drm_app.sock")
CONFIRMED, DENIED = 1, 2
MTP, EPASS, FIDO, CHARGE = range(4)
USB_MANUAL = 1 << 16


def current_mode(choice):
    return 1 << (8 + choice)


def call(op, payload=b""):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as client:
        client.settimeout(2)
        client.connect(str(SOCKET))
        client.sendall(struct.pack("<I", op) + payload)
        response = client.recv(512)
    status, = struct.unpack_from("<I", response)
    assert status == 0, (op, status)
    return response[4:]


def until(read, expected):
    deadline = time.monotonic() + 4
    while True:
        result = read()
        if result == expected:
            return
        if time.monotonic() > deadline:
            raise AssertionError((expected, result))
        time.sleep(.025)


def current_page():
    return struct.unpack("<I", call(1))[0]


def exercise(mask, keys, state, choice=0, return_page=3):
    if mask is None:
        result = call(16, struct.pack("<64s128sI", b"Confirm", b"Test choice", 10000))
        page = 8
    else:
        result = call(17, struct.pack("<II", mask, 10000))
        page = 10
    session, = struct.unpack("<I", result)
    until(current_page, page)
    *movement, submit = keys.split()
    if movement:
        subprocess.run(["xdotool", "key", "--delay", "120", *movement], check=True)
    # 最后一次按键结束就申请下一场会话，覆盖收屏动画途中再次弹出同一页面。
    subprocess.run(["xdotool", "key", "--delay", "10", submit], check=True)
    def finished():
        answer = struct.unpack("<II", call(18, struct.pack("<I", session)))
        if answer[0] == 0:
            return False
        assert answer == (state, choice), (mask, keys, answer)
        return True
    try:
        until(finished, True)
    except AssertionError as exc:
        raise AssertionError((mask, keys, current_page(), str(exc))) from exc
    until(current_page, return_page)


def exercise_fido_priority():
    usb_session = call(17, struct.pack("<II", 15 | current_mode(FIDO), 10000))
    until(current_page, 10)
    fido_session = call(16, struct.pack("<64s128sI", b"FIDO", b"Test", 10000))
    until(current_page, 8)
    assert struct.unpack("<II", call(18, usb_session)) == (5, 0)
    subprocess.run(["xdotool", "key", "Escape"], check=True)
    until(lambda: struct.unpack("<II", call(18, fido_session)), (DENIED, 0))
    until(current_page, 3)


def exercise_usb_timeout(return_page):
    session = call(17, struct.pack("<II", 15 | current_mode(EPASS), 400))
    until(current_page, 10)
    until(current_page, return_page)
    assert struct.unpack("<II", call(18, session)) == (4, 0)


def exercise_startup(proc):
    # 模拟前台应用退出后 USB 服务抢先重连，不能等 LVGL 启动日志出现才发请求。
    deadline = time.monotonic() + 5
    while True:
        try:
            session = call(17, struct.pack("<II", 15 | USB_MANUAL, 10000))
            break
        except (FileNotFoundError, ConnectionRefusedError):
            if proc.poll() is not None or time.monotonic() > deadline:
                raise
            time.sleep(.00025)
    assert struct.unpack("<I", session)[0] != 0
    until(current_page, 10)
    assert call(20) == b""
    assert call(19, session) == b""
    until(current_page, 3)


def run(build, width, work, startup_only=False):
    if SOCKET.exists():
        raise RuntimeError(f"已有播放器占用 {SOCKET}")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy" if startup_only else "x11")
    log = work / f"app-{width}.log"
    with log.open("wb") as output:
        proc = subprocess.Popen([build / f"app_pc_{width}"], env=env, cwd=work,
                                stdout=output, stderr=subprocess.STDOUT)
    try:
        if startup_only:
            exercise_startup(proc)
            print(f"PASS {width}: 首次连接立即打开 USB 菜单、查询当前页面、重载应用与撤销")
            return
        until(lambda: b"LVGL Thread Started!" in log.read_bytes(), True)
        until(SOCKET.exists, True)
        title = f"^EPass PC {width}x"
        window = subprocess.check_output(
            ["xdotool", "search", "--sync", "--onlyvisible", "--name", title],
            text=True, timeout=5).splitlines()[0]
        subprocess.run(["xdotool", "windowfocus", "--sync", window], check=True, timeout=3)
        exercise(None, "Return", DENIED)
        exercise(None, "Left Return", DENIED)
        exercise(None, "Right Right Return", CONFIRMED)
        exercise(None, "Right Escape", DENIED)
        exercise(15, "Left Return", CONFIRMED, EPASS)
        exercise(15, "Right Return", CONFIRMED, FIDO)
        exercise(15, "Right Right Return", CONFIRMED, MTP)
        exercise(15, "Right Right Right Right Return", CONFIRMED, CHARGE)
        exercise(9, "Return", CONFIRMED, MTP)
        exercise(9, "Right Return", CONFIRMED, CHARGE)
        exercise(8, "Left Right Return", CONFIRMED, CHARGE)
        exercise(15, "Right Escape", DENIED)
        exercise(15 | current_mode(MTP), "Return", CONFIRMED, MTP)
        exercise(15 | current_mode(CHARGE), "Escape", DENIED)
        exercise_fido_priority()
        call(2, struct.pack("<I", 6))
        until(current_page, 6)
        exercise(15 | USB_MANUAL | current_mode(FIDO), "Return", CONFIRMED, FIDO, 6)
        exercise(15 | USB_MANUAL, "Escape", DENIED, return_page=6)
        exercise_usb_timeout(6)
        print(f"PASS {width}: USB 模式默认焦点、返回设置、拒绝与超时、FIDO 确认优先级")
    except Exception:
        print(log.read_text(errors="replace")[-3500:], file=sys.stderr)
        raise
    finally:
        endpoint = SOCKET.stat() if SOCKET.is_socket() else None
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            if endpoint and SOCKET.is_socket() and os.path.samestat(endpoint, SOCKET.stat()):
                SOCKET.unlink()
            raise


if __name__ == "__main__":
    build_dir = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="epass-uix-") as tmp:
        work_dir = Path(tmp)
        data = work_dir / "pcdata"
        (data / "app").mkdir(parents=True)
        (data / "dispimg").mkdir()
        shutil.copytree(build_dir / "res/fallback", data / "assets/sample")
        startup_only = "--startup-only" in sys.argv[2:]
        widths = (360, 720) if (build_dir / "app_pc_360").exists() else (720,)
        for panel_width in widths:
            run(build_dir, panel_width, work_dir, startup_only)
