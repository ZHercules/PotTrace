"""Verify the first Studio binding on an isolated PotPlayer, with normal or delayed callbacks."""
import argparse
import struct
import time
from pathlib import Path

from studio_recovery import Recovery, check, guard, gui, wait


def delayed(script, case):
    # Keep playback itself running. Dispatch no synthetic title or position.
    # Reproduce PotPlayer delivering its initial callback batch late.
    result = script
    for before, after in [
        ('uintptr previewStart = 0;', 'uintptr previewStart = 0;\nint delivered = 0;'),
        ('{ Send("Open",path); }', '{}'),
        ('{ Send("Start",path,duration); }', '{}'),
        ('{ Send("Time",path,duration,position); }', '''{
    if (++delivered < OPEN_CALLBACK) return;
    if (delivered == OPEN_CALLBACK) {
        Send("Open",path);
        REPLACEMENT
        Send("Start",path,duration);
    }
    Send("Time",path,duration,position);
}'''.replace('OPEN_CALLBACK', {"timeout": "50", "late": "11", "interrupted": "11",
                               "during": "11"}.get(case, "7"))
        .replace('REPLACEMENT', 'Send("Open",path);' if case == "replace" else '')),
    ]:
        check(result.count(before) == 1, "Unexpected disposable playback script")
        result = result.replace(before, after)
    return result


def run(folder, case):
    s = Recovery(folder, folder / "keys_face30.mp4", "default")
    check(not s.mpv, "PotPlayer only")
    guard()
    if case == "natural":
        # Start a new process with its unmodified playback script. Open
        # Studio immediately, without waiting for a playback token first.
        try:
            start = time.monotonic()
            s.open_panel()
            s.confirm()
            print("PASS natural", round(1000*(time.monotonic()-start)), "ms", s.channel(), flush=True)
        finally:
            s.close()
        return
    script = s.exe.parent / "Extension/Playback/Statistics/PlaybackStatistics - PotTrace.as"
    check(script.resolve(strict=True) == script and script.stat().st_nlink == 1, "Unexpected script location")
    original = script.read_bytes()
    test = delayed(original.decode("utf-8"), case).encode("utf-8")
    backup = script.with_suffix(".as.startup.bak")
    staging = script.with_suffix(".as.startup.tmp")
    with backup.open("xb") as f:
        f.write(original)
    with staging.open("xb") as f:
        f.write(test)
    staging.replace(script)
    try:
        s.open_controls()
        check(struct.unpack_from("<iii", s.signal) == (0, 0, -1), "Expected unbound first opening")
        if case == "hidden":
            s.owns(s.video)
            gui.ShowWindow(s.video, 6)
            wait(lambda: gui.IsIconic(s.video), "Hide initial test surface")
        s.owns(s.panel_hwnd)
        start = time.monotonic()
        s.effect.invoke()
        wait(s.original_control.is_enabled, "Effect command accepted")
        time.sleep(.7)
        if case == "hidden":
            s.restore()
        check(s.channel() == (0, 0) and s.original_control.is_enabled(), "Bound too early or gave up")
        if case in ("interrupted", "during"):
            # Exercise a transient loss of the SAME child after the 6 s
            # initial window deadline. A hidden child must never bind.
            time.sleep(max(0, start+(7.25 if case == "during" else 6.35)-time.monotonic()))
            check(s.channel() == (0, 0) and s.original_control.is_enabled(), "Not waiting for first callback")
            s.owns(s.video)
            gui.ShowWindow(s.video, 6)
            wait(lambda: gui.IsIconic(s.video), "Minimize before callback")
            if case == "during":
                wait(lambda: s.channel()[0] == 1, "First token while minimized", 4)
            time.sleep(.35)
            print("hidden", case, round(1000*(time.monotonic()-start)), s.channel(),
                  s.original_control.is_enabled(), flush=True)
            check(s.original_control.is_enabled(), "Lost pending request during brief interruption")
            check(s.channel()[1] == 0, "Bound a hidden child")
            s.restore()
        if case == "cancel":
            s.owns(s.panel_hwnd)
            s.effect.invoke()
            wait(lambda: not s.original_control.is_enabled(), "Manual off")
        if case == "timeout":
            wait(lambda: not s.original_control.is_enabled(), "Wait expired", 13)
            check(s.channel() == (0, 0) and 11.9 <= time.monotonic()-start <= 13.4, "Deadline not respected")
        else:
            wait(lambda: s.channel()[0] != 0, "First playback callback", 14)
            print("callback", case, round(1000*(time.monotonic()-start)), s.channel(), flush=True)
            if case in ("resume", "hidden", "late", "interrupted", "during"):
                if case == "late":
                    check(time.monotonic()-start > 6, "Did not exercise a delayed initial callback")
                try:
                    s.wait_for_mode(s.face, False)
                except Exception:
                    print("failed", case, round(1000*(time.monotonic()-start)), s.channel(), flush=True)
                    info = s.ui.child_window(auto_id="RetryInfo")
                    if info.exists(timeout=.25) and info.is_visible():
                        info.expand()
                        print("reason", s.panel_control("RetryReason").window_text().splitlines()[0], flush=True)
                    raise
                check(s.channel() == (1, 1), "Wrong initial binding")
            else:
                time.sleep(.6)
                check(s.channel() == (2 if case == "replace" else 1, 0), "Late automatic binding")
                check(not s.original_control.is_enabled(), "Stale controls")
        print("PASS", case, round(1000 * (time.monotonic()-start)), "ms", s.channel(), flush=True)
    finally:
        try:
            s.close()
        finally:
            check(script.read_bytes() == test, "Unexpected external script change, backup preserved")
            backup.replace(script)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("cases", nargs="+", choices=["natural", "resume", "hidden", "late", "interrupted", "during",
                                                    "cancel", "replace", "timeout"])
    options = parser.parse_args()
    for case in options.cases:
        run(options.folder.resolve(strict=True), case)
