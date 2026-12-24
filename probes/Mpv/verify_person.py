"""Verify a manual stroke across a known A/B/empty/A/pair movie, only in out/."""
from pathlib import Path
import mmap
import site
import struct
import sys
import time

repo = Path(__file__).resolve().parents[2]
site.addsitedir(str(repo / ".tools/python"))
import psutil
import win32api
import win32gui as gui
import win32process

root, pid, created, panel, action = sys.argv[1:]
root = Path(root).resolve()
assert root.is_relative_to(repo / 'out')
assert Path(psutil.Process(int(pid)).exe()) == root / "mpv.exe"
assert Path(psutil.Process(int(panel)).exe()) == root / "app/PotTrace.BeautyPreview.exe"
mem = mmap.mmap(-1, 15800, tagname=f"Local\\PotTrace.Face7.{pid}.{created}", access=mmap.ACCESS_READ)


def word(offset):
    return struct.unpack_from('<i', mem, offset)[0]


def bind():
    # Only address the owned overlay. Never send a global click or keystroke.
    overlay = gui.FindWindow(None, 'PotTrace · 网格交互')
    assert overlay and win32process.GetWindowThreadProcessId(overlay)[1] == int(panel)
    assert gui.IsWindowVisible(overlay) and word(132) == 7 and word(748) == 1
    assert mem[15760] == 65 and word(15764) == 0
    _, _, w, h = gui.GetClientRect(overlay)
    x, y = struct.unpack_from('<ff', mem, 792)
    x, y = round(x*w), round(y*h)
    assert 0 < x < w-16 and 0 < y < h
    # WPF checks the physical hover position when capturing the overlay.
    origin = last = win32api.GetCursorPos()
    try:
        for msg, dx, flag in [(0x200, 0, 0), (0x201, 0, 1), (0x200, 16, 1), (0x202, 16, 0)]:
            assert win32process.GetWindowThreadProcessId(overlay)[1] == int(panel)
            point = gui.ClientToScreen(overlay, (x+dx, y))
            assert gui.WindowFromPoint(point) == overlay and win32api.GetCursorPos() == last
            win32api.SetCursorPos(point)
            last = point
            time.sleep(.035)
            gui.SendMessageTimeout(overlay, msg, flag, (y << 16) | (x+dx), 2, 500)
            time.sleep(.12)
    finally:
        if win32api.GetCursorPos() == last:
            win32api.SetCursorPos(origin)
    for _ in range(60):
        if word(156) == 1 and word(124) > 0 and word(15764) == 65:
            print("PASS one manual edit bound to A")
            return
        time.sleep(.05)
    raise AssertionError(('stroke', word(156), word(124), word(15764)))


def follow():
    initial = word(152)
    assert initial > 0
    counts = [0] * 5
    deadline = time.monotonic() + 17
    while time.monotonic() < deadline:
        time.sleep(.045)
        seq = word(744)
        frame = word(64)
        faces, person, selected = word(748), word(124), word(15764)
        labels = bytes(mem[15760:15760+faces])
        if seq & 1 or word(744) != seq or word(76) != frame or word(64) != frame or word(80) == 1:
            continue
        assert word(156) == 1 and selected == 65, "lost A's edit"
        if faces == 1 and labels == b'A' and person > 0:
            counts[3 if counts[2] else 0] += 1
        if faces == 1 and labels == b'B':
            assert person < 0, 'stroke transferred to B'
            counts[1] += 1
        if not faces and counts[1] and not counts[3]:
            counts[2] += 1
        if faces == 2 and set(labels) == {65, 66} and person > 0:
            assert word(752+4*labels.index(65)) == initial, "wrong target in pair"
            counts[4] += 1
        if all(c >= 4 for c in counts):
            print("PASS samples A, B excluded, absent, A recovered, pair", counts)
            return
    raise AssertionError(counts)


try:
    if action == 'bind':
        bind()
    else:
        follow()
finally:
    mem.close()
