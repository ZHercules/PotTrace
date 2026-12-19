"""Drive a disposable player. Only explicit conceal scenarios send a keyboard chord."""
import os
from pathlib import Path
import subprocess
import sys
import time

from run_collector_probe import ROOT, guard, psutil, send, u, windows


def studio_frame(proc, handle, plugin, modules, query, original):
    """Measure only the owned, stationary color patch. Never save a screenshot."""
    import ctypes
    import json
    import mmap
    import struct
    import win32event
    import win32gui as gui
    import win32process
    from PIL import ImageGrab
    from pywinauto import Application

    def until(read, seconds=6):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline and proc.poll() is None:
            value = read()
            if value:
                return value
            time.sleep(.08)
        raise RuntimeError("Studio check timed out")

    meta = json.loads((plugin / "pottrace-install.json").read_text("utf-8-sig"))
    panel_dir = Path(meta["ActiveDirectory"]).resolve(strict=True)
    player = Path(proc.args[0]).parent
    if (meta["StudioRenderer"] != "D3D11" or not panel_dir.is_relative_to(player.parent / "Programs")
            or plugin / "ReShade64.dll" not in modules or player / "PotTraceFace.addon64" not in modules):
        raise RuntimeError("Expected the isolated D3D11 Studio installation")

    def owned(hwnd):
        return win32process.GetWindowThreadProcessId(hwnd)[1] == proc.pid

    if not owned(handle):
        raise RuntimeError("Player window changed")
    gui.ShowWindow(handle, 4)
    gui.SetWindowPos(handle, -1, 20, 20, 0, 0, 0x51)
    until(lambda: query(0x5004) >= 4500)
    query(0x5007, 1)
    until(lambda: query(0x5006) == 1)
    time.sleep(1)
    paused_at = query(0x5004)
    children = []

    def video(child, _):
        parent = gui.GetParent(child)
        if (gui.IsWindowVisible(child) and gui.GetClassName(child).startswith("Afx:")
                and (parent == handle or (gui.GetParent(parent) == handle and gui.GetClassName(parent) == "AfxWnd140su"))
                and gui.GetClientRect(child)[2] >= 160 and gui.GetClientRect(child)[3] >= 90):
            children.append(child)
    gui.EnumChildWindows(handle, video, None)
    surface, = children
    _, _, w, h = gui.GetClientRect(surface)

    def patch():
        x, y = gui.ClientToScreen(surface, (w // 3, h // 2))
        if not owned(surface) or not owned(gui.WindowFromPoint((x, y))) or query(0x5004) != paused_at:
            raise RuntimeError("The synthetic test patch is unavailable or paused position changed")
        return ImageGrab.grab(bbox=(x, y, x + 1, y + 1), all_screens=True).getpixel((0, 0))[:3]

    kernel = ctypes.windll.kernel32
    created = ctypes.c_longlong()
    rest = (ctypes.c_longlong * 3)()
    if not kernel.GetProcessTimes(ctypes.c_void_p(int(proc._handle)), ctypes.byref(created),
                                  ctypes.byref(rest, 0), ctypes.byref(rest, 8), ctypes.byref(rest, 16)):
        raise RuntimeError("Missing test process clock")
    name = f"Local\\PotTrace.PotPlayer.{proc.pid}.{created.value}"
    kernel.OpenFileMappingW.restype = ctypes.c_void_p
    reader = kernel.OpenFileMappingW(4, False, name)
    if not reader:
        raise RuntimeError("Missing media signal")
    try:
        signal = mmap.mmap(-1, 16, tagname=name, access=mmap.ACCESS_READ)
    finally:
        kernel.CloseHandle(ctypes.c_void_p(reader))
    with signal:
        baseline = patch()
        if max(abs(a-b) for a, b in zip(baseline, (153, 102, 85))) > 18:
            raise RuntimeError("Unexpected test patch color")
        event = win32event.OpenEvent(2, False, "Local\\PotTrace.Studio." + panel_dir.name)
        win32event.SetEvent(event)
        event.Close()

        def panel_handle():
            for p in psutil.process_iter(["pid", "name"]):
                if (p.info["name"] or "").lower() == "pottrace.beautypreview.exe" and Path(p.exe()) == panel_dir / "PotTrace.BeautyPreview.exe":
                    for win in windows(p.pid):
                        if gui.IsWindowVisible(win["hwnd"]) and "PotTrace Studio" in gui.GetWindowText(win["hwnd"]):
                            return win["hwnd"]
        panel = until(panel_handle)
        window = Application(backend="uia").connect(handle=panel).window(handle=panel)
        toggle = window.child_window(auto_id="SwitchEffect").wrapper_object()
        until(toggle.is_enabled)
        window.child_window(auto_id="Lift").wrapper_object().iface_range_value.SetValue(100)
        window.child_window(auto_id="Smooth").wrapper_object().iface_range_value.SetValue(0)
        toggle.invoke()
        time.sleep(.8)
        current, bound = struct.unpack_from("<ii", signal)
        changed = patch()
        print("D3D11", w, h, "bound", bool(bound), "patch", baseline, changed, flush=True)
        if original:
            if current or bound or baseline != changed:
                raise RuntimeError("Original-only policy exposed an effect")
        else:
            if not current or abs(current) != bound or changed[1] - baseline[1] < 10:
                raise RuntimeError("Expected a visible lift on the bound Studio frame")
            toggle.invoke()
            until(lambda: patch() == baseline)
        if query(0x5006) != 1:
            raise RuntimeError("Studio changed playback state")
    query(0x5007, 2)
    time.sleep((15000 - paused_at) / 1000 + .7)


def fixture_host(base, plugin):
    import json
    record = json.loads((plugin / "pottrace-install.json").read_text("utf-8-sig"))
    exe = (Path(record["ActiveDirectory"]) / "PotTrace.exe").resolve(strict=True)
    if not exe.is_relative_to(base / "Programs"):
        raise RuntimeError("Unexpected statistics host")
    host, = [p for p in psutil.process_iter(["name"]) if (p.info["name"] or "").lower() == "pottrace.exe"
             and Path(p.exe()) == exe and "--background" in p.cmdline()]
    args = host.cmdline()
    channel = args[args.index("--channel") + 1]
    if not channel.startswith("test") or Path(args[args.index("--data-dir") + 1]).resolve() != base / "data":
        raise RuntimeError("Unexpected fixture channel or history directory")
    return host, [exe, "--channel", channel, "--data-dir", base / "data", "--collector"]


def check_mixed(base, plugin, proc, media, startup, env):
    """Run a denied copy alongside an allowed movie. Read only this fixture's guest footer."""
    from pywinauto import Application

    guard(proc.pid)
    blocked = (base / "私密 目录" / media.name).resolve(strict=True)
    if not blocked.is_relative_to(base):
        raise RuntimeError("Unexpected second clip")
    host, show = fixture_host(base, plugin)
    other = subprocess.Popen([proc.args[0], blocked, "/new", "/seek=0"], cwd=base / "player", env=env, startupinfo=startup)
    try:
        subprocess.run(show, env=env, startupinfo=startup, check=True, timeout=8)
        app = Application(backend="uia").connect(process=host.pid)
        deadline = time.monotonic() + 9
        while time.monotonic() < deadline and other.poll() is None and proc.poll() is None:
            for window in windows(host.pid):
                if window["title"].startswith("PotTrace · "):
                    labels = [c.window_text() for c in app.window(handle=window["hwnd"]).descendants(control_type="Text")]
                    if any("部分窗口记录中" in text or "Recording in some windows" in text for text in labels):
                        if any(media.stem in text for text in labels):
                            raise RuntimeError("Guest window displayed a private source")
                        print("mixed guest status verified", flush=True)
                        return
            time.sleep(.2)
        raise RuntimeError("Expected a mixed recording status in the guest window")
    finally:
        for window in windows(host.pid):
            if window["title"].startswith("PotTrace · "):
                u.PostMessageW(window["hwnd"], 16, 0, 0)
        if other.poll() is None:
            for window in windows(other.pid):
                if window["cls"] == "PotPlayer64":
                    u.PostMessageW(window["hwnd"], 16, 0, 0)
            try:
                other.wait(timeout=8)
            except subprocess.TimeoutExpired:
                other.terminate()
                other.wait(timeout=5)
                raise


def check_conceal(base, plugin, proc, mode, query, startup, env):
    import ctypes as c
    from ctypes import wintypes as w
    import json
    import hashlib

    class Keyboard(c.Structure):
        _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD),
                    ("time", w.DWORD), ("extra", c.c_size_t)]

    class Input(c.Structure):
        _fields_ = [("kind", w.DWORD), ("key", Keyboard), ("padding", c.c_ubyte * 8)]

    u.GetForegroundWindow.restype = w.HWND
    u.SetForegroundWindow.argtypes = [w.HWND]
    u.GetAsyncKeyState.restype = c.c_short
    u.SendInput.argtypes = [w.UINT, c.POINTER(Input), c.c_int]
    frequency = c.c_longlong()
    counter = c.c_longlong()
    c.windll.kernel32.QueryPerformanceFrequency(c.byref(frequency))
    chord = (Input * 6)(*(Input(1, Keyboard(key, 0, release, 0, 0))
                          for release, keys in [(0, (17, 16, 80)), (2, (80, 16, 17))] for key in keys))
    host, show = fixture_host(base, plugin)
    policy = base / "data" / "capture-policy.json"
    probes = [(proc, query)]
    other = None

    def read(path):
        return json.loads(path.read_bytes())

    def guest_windows():
        return [win["hwnd"] for win in windows(host.pid) if win["title"].startswith("PotTrace · ")]

    def reports():
        unique = "Diagnostics=PerProcess" in (plugin / "pottrace-collector.ini").read_text("utf-16")
        return [read(plugin / (f"collector-health-{player.pid}.json" if unique else "collector-health.json"))
                for player, _ in probes]

    def sealed():
        return {path: hashlib.sha256(path.read_bytes()).digest() for path in (base / "data").rglob("*.sealed")}

    def until_position(position):
        deadline = time.monotonic() + 16
        while any(get(0x5004) < position for _, get in probes):
            if time.monotonic() > deadline or any(get(0x5006) != 2 for _, get in probes):
                raise RuntimeError("Player did not reach the target position")
            time.sleep(.02)

    position = 4500 if mode == "concealEarly" else 11500
    guard(proc.pid)
    try:
        if mode == "concealDual":
            other = subprocess.Popen(proc.args, cwd=base / "player", env=env, startupinfo=startup)
            deadline = time.monotonic() + 7
            while time.monotonic() < deadline and other.poll() is None:
                second = next((v["hwnd"] for v in windows(other.pid) if v["cls"] == "PotPlayer64"), None)
                try:
                    if second and send(second, 0x400, 0x5006) == 2:
                        break
                except TimeoutError:
                    # The main window can exist while DirectShow is still starting.
                    pass
                time.sleep(.05)
            else:
                raise RuntimeError("Second test player did not start")

            def query_second(key):
                if other.poll() is not None or not any(v["hwnd"] == second for v in windows(other.pid)):
                    raise RuntimeError("Second test window changed")
                return send(second, 0x400, key)

            probes.append((other, query_second))
        until_position(position - 1800)
        subprocess.run(show, env=env, startupinfo=startup, check=True, timeout=8)
        deadline = time.monotonic() + 4
        while not guest_windows() and time.monotonic() < deadline:
            time.sleep(.03)
        hwnd, = guest_windows()
        u.SetForegroundWindow(hwnd)
        until_position(position)
        if mode == "concealPaused":
            query(0x5007, 1)
            time.sleep(.35)
            if query(0x5006) != 1:
                raise RuntimeError("Expected paused playback")
        if (any(not r["enabled"] or not r["lastAcceptedQpc"] or r["stoppedQpc"] for r in reports())
                or read(policy)["RecordingPaused"]):
            raise RuntimeError("Expected a live, recording collector")
        positions = [get(0x5004) for _, get in probes]
        if (not host.is_running() or Path(host.exe()) != show[0] or guest_windows() != [hwnd] or
                any(u.GetAsyncKeyState(key) < 0 for key in (16, 17, 18, 80, 91, 92)) or
                u.GetForegroundWindow() != hwnd):
            raise RuntimeError("Test window is not focused or keys are in use. No input sent.")
        key_ms = time.time_ns() // 1_000_000
        c.windll.kernel32.QueryPerformanceCounter(c.byref(counter))
        if u.SendInput(6, chord, c.sizeof(Input)) != 6:
            raise RuntimeError("The foreground test shortcut was not delivered")
        (base / "key-ms.txt").write_text(str(key_ms), encoding="ascii")
        deadline = time.monotonic() + 2
        while True:
            stopped = reports()
            if all(r["stoppedQpc"] for r in stopped) and read(policy)["RecordingPaused"]:
                break
            if time.monotonic() > deadline:
                raise RuntimeError("Collector and bridge did not stop")
            time.sleep(.01)
        def ms(value):
            return (value - counter.value) * 1000 / frequency.value
        for report, start_position in zip(stopped, positions):
            print(f'key-to-stop={ms(report["stoppedQpc"]):.3f} ms last-accepted-minus-key={ms(report["lastAcceptedQpc"]):.3f} ms position={start_position}', flush=True)
            if ms(report["stoppedQpc"]) < 0 or report["lastAcceptedQpc"] > report["stoppedQpc"]:
                raise RuntimeError("Stop timing was inconsistent")
        if mode == "concealPaused":
            query(0x5007, 2)
        time.sleep(.25)
        baseline = sealed()
        deadline = time.monotonic() + 5
        while any(get(0x5004) < pos + 2000 for (_, get), pos in zip(probes, positions)):
            if time.monotonic() > deadline:
                raise RuntimeError("Playback did not continue through concealment")
            time.sleep(.04)
        if mode == "concealEarly":
            until_position(14000)
            time.sleep(1.6)
        for report, after in zip(stopped, reports()):
            if (after["enabled"] or not after["bridgeState"] & 32 or after["stoppedQpc"] != report["stoppedQpc"]
                    or after["lastAcceptedQpc"] != report["lastAcceptedQpc"] or not baseline or baseline != sealed()):
                raise RuntimeError("Recording continued after concealment")
        print("post-stop playback advanced >=2000 ms, collector inactive, sealed data unchanged", flush=True)
    finally:
        for hwnd in guest_windows():
            u.PostMessageW(hwnd, 16, 0, 0)
        if other is not None and other.poll() is None:
            for window in windows(other.pid):
                if window["cls"] == "PotPlayer64":
                    u.PostMessageW(window["hwnd"], 16, 0, 0)
            try:
                other.wait(timeout=8)
            except subprocess.TimeoutExpired:
                other.terminate()
                other.wait(timeout=5)
                raise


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
        expected = 180000 if mode == "soak" else 24000 if mode == "concealDual" else 15000
        if abs(duration - expected) > 100:
            raise RuntimeError(f"Unexpected clip length {duration}")
        print(f"duration_ms={duration}", flush=True)
        time.sleep(2)
        modules = {Path(m.path) for m in psutil.Process(proc.pid).memory_maps()}
        loaded = [name for name in ("PotTrace.Collector.ax", "PotTrace.Bridge.dll") if plugin / name in modules]
        print(mode, "playing", duration, "loaded", loaded, flush=True)
        if len(loaded) != 2:
            raise RuntimeError("The installed collector and bridge must both load")
        studio = mode in ("beauty", "original", "originalFolder")
        if studio:
            studio_frame(proc, handle, plugin, modules, query, mode != "beauty")
        if mode in ("locked", "resume", "delayed", "timeout"):
            query(0x5007, 1)
            time.sleep(1)
            if mode == "resume":
                owned = psutil.Process(proc.pid)
                if Path(owned.exe()) != exe or query(0x5006) != 1:
                    raise RuntimeError("Cannot suspend an unverified test player")
                owned.suspend()
                try:
                    time.sleep(4)
                finally:
                    owned.resume()
            time.sleep(1)
            if query(0x5006) != 1:
                raise RuntimeError("Pause did not take effect")
            query(0x5007, 2)
        if mode == "soak":
            for index in range(5):
                time.sleep(30)
                position = query(0x5004)
                print("sample", position, flush=True)
                if abs(position - (32000 + index * 30000)) > 2500:
                    raise RuntimeError("Player stopped advancing")
        if mode in ("conceal", "concealEarly", "concealPaused", "concealDual"):
            check_conceal(base, plugin, proc, mode, query, startup, env)
        elif mode == "concealedNext":
            import json
            # Only used by concealDual, which requires a fresh report per process.
            report = plugin / f"collector-health-{proc.pid}.json"
            deadline = time.monotonic() + 17
            while True:
                state = json.loads(report.read_bytes())
                if (state["enabled"] or state["policyAllowed"] or state["lastAcceptedQpc"] or
                        not json.loads((base / "data/capture-policy.json").read_bytes())["RecordingPaused"]):
                    raise RuntimeError("Capture restarted on the next movie")
                if query(0x5004) >= 14000:
                    break
                if time.monotonic() > deadline or query(0x5006) != 2:
                    raise RuntimeError("The next movie did not keep playing")
                time.sleep(.2)
            time.sleep(1.6)
            if json.loads(report.read_bytes())["lastAcceptedQpc"]:
                raise RuntimeError("Late capture on the next movie")
            print("new player stayed stopped through next movie", flush=True)
        elif mode == "mixed":
            deadline = time.monotonic() + 13.7
            check_mixed(base, plugin, proc, media, startup, env)
            time.sleep(max(0, deadline - time.monotonic()))
        elif mode == "cycles":
            for _ in range(12):
                query(0x5007, 1)
                time.sleep(.25)
                query(0x5007, 2)
                time.sleep(.75)
            time.sleep(4.7)
        elif mode in ("delayed", "timeout"):
            # Stall only this sandbox's statistics host. The player/collector
            # continue sampling, with a live pipe and unacknowledged events.
            import json
            time.sleep(4)
            record = json.loads((plugin / "pottrace-install.json").read_text("utf-8-sig"))
            exe_host = (Path(record["ActiveDirectory"]) / "PotTrace.exe").resolve(strict=True)
            if not exe_host.is_relative_to(base / "Programs"):
                raise RuntimeError("Unexpected statistics host")
            host, = [p for p in psutil.process_iter(["name"])
                     if (p.info["name"] or "").lower() == "pottrace.exe" and Path(p.exe()) == exe_host
                     and "--background" in p.cmdline()]
            before = query(0x5004)
            delay = 2.6 if mode == "delayed" else 6.3
            host.suspend()
            try:
                time.sleep(delay)
            finally:
                host.resume()
            after = query(0x5004)
            print("delayed host while playing", before, after, flush=True)
            if after - before < delay * 1000 - 400:
                raise RuntimeError("Player did not keep advancing")
            time.sleep(9.7 - delay)
        elif not studio:
            time.sleep(28.7 if mode == "soak" else 13.7)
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
