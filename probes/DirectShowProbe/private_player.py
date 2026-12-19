"""Drive only a disposable PotPlayer process. No global hotkeys or /current."""
import os
from pathlib import Path
import subprocess
import sys
import time

from run_collector_probe import ROOT, guard, psutil, send, u, windows


def play(folder, media, mode):
    base = folder.resolve(strict=True)
    player = base / "player"
    plugin = player / "Extension/Playback/Statistics"
    exe = player / "PotPlayerMini64.exe"
    if (base.parent != (ROOT / "out").resolve() or not base.name.startswith("pp-private-")
            or not media.resolve(strict=True).is_relative_to(base)
            or "[PotTraceFixture]" not in exe.with_suffix(".ini").read_text("utf-16")
            or "Channel=test" not in (plugin / "pottrace-bridge.ini").read_text("utf-16")):
        raise RuntimeError("Expected an isolated INI fixture with a dedicated channel")
    guard()
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = subprocess.SW_HIDE
    env = {k: v for k, v in os.environ.items() if not k.startswith("POTTRACE_")}
    env.update(LOCALAPPDATA=str(base / "Local"), WEBVIEW2_USER_DATA_FOLDER=str(base / "webview"))
    proc = subprocess.Popen([exe, media, "/new", "/seek=0"], cwd=player, env=env, startupinfo=startup)
    handle = None

    def query(key, arg=0):
        if proc.poll() is not None or not any(w["hwnd"] == handle for w in windows(proc.pid)):
            raise RuntimeError("Test player exited or lost its window")
        return send(handle, 0x400, key, arg)

    try:
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                raise RuntimeError(f"Owned player exited with code {proc.returncode}")
            handle = next((w["hwnd"] for w in windows(proc.pid) if w["cls"] == "PotPlayer64"), None)
            try:
                if handle and query(0x5006) == 2:
                    break
            except TimeoutError:
                pass
            time.sleep(.1)
        else:
            raise RuntimeError("The test fixture did not start playing")
        duration = query(0x5002)
        if not 14900 <= duration <= 15100:
            raise RuntimeError(f"Unexpected clip length {duration}")
        time.sleep(2)
        modules = {Path(m.path) for m in psutil.Process(proc.pid).memory_maps()}
        loaded = [name for name in ("PotTrace.Collector.ax", "PotTrace.Bridge.dll") if plugin / name in modules]
        print(mode, "playing", duration, "loaded", loaded, flush=True)
        if len(loaded) != 2:
            raise RuntimeError("The installed collector and bridge must both load")
        if mode == "locked":
            query(0x5007, 1)
            time.sleep(2)
            if query(0x5006) != 1:
                raise RuntimeError("Pause did not take effect")
            query(0x5007, 2)
        if mode == "stop":
            time.sleep(10)
            query(0x5006)
            send(handle, 0x319, handle, 13 << 16)
        else:
            time.sleep(13.7)
        print(mode, "end state", query(0x5006), flush=True)
        time.sleep(1)
    finally:
        for win in windows(proc.pid):
            if win["cls"] == "PotPlayer64":
                u.PostMessageW(win["hwnd"], 16, 0, 0)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait(timeout=5)
            raise
    if proc.returncode:
        raise RuntimeError(f"Abnormal player exit {proc.returncode}")


if __name__ == "__main__":
    play(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
