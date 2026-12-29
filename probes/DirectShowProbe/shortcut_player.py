"""Opt-in interactive Studio shortcut checks. Requires an isolated, newly installed profile."""
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time
import uuid

from run_collector_probe import ROOT, guard, psutil, send, u, windows
import win32api
import win32gui as gui
import win32process
from pywinauto import Application
from studio_panel import select_tool

u.GetForegroundWindow.restype = w.HWND
u.SetForegroundWindow.argtypes = [w.HWND]
u.GetAsyncKeyState.restype = c.c_short
kernel = c.windll.kernel32
kernel.OpenFileMappingW.restype = w.HANDLE


class Keyboard(c.Structure):
    _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD),
                ("time", w.DWORD), ("extra", c.c_size_t)]


class Input(c.Structure):
    _fields_ = [("kind", w.DWORD), ("key", Keyboard), ("padding", c.c_ubyte * 8)]


def check(value, reason):
    if not value:
        raise RuntimeError(reason)


def wait(action, label, seconds=6):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        result = action()
        if result:
            return result
        time.sleep(.05)
    raise RuntimeError("Timeout: " + label)


def find_process(exe):
    for item in psutil.process_iter(["name"]):
        if (item.info["name"] or "").lower() == exe.name.lower():
            try:
                if Path(item.exe()) == exe and "--privacy-worker" not in item.cmdline():
                    return item
            except psutil.NoSuchProcess:
                pass


def keys(chord):
    names = chord.split("+")
    main = names[-1]
    return [{"Ctrl": 17, "Shift": 16, "Alt": 18}[s] for s in names[:-1]] + [
        ord(main) if len(main) == 1 else 111 + int(main[1:])]


def reserve(chord):
    code = keys(chord)
    return u.RegisterHotKey(0, 0x6231, sum({17: 2, 16: 4, 18: 1}[i] for i in code[:-1]), code[-1])


def free(chord):
    if not reserve(chord):
        return False
    check(u.UnregisterHotKey(0, 0x6231), "Unregister failed")
    return True


def packet(strokes):
    data = (Input * len(strokes))(*(Input(1, Keyboard(key, 0, flag, 0, 0)) for key, flag in strokes))
    return u.SendInput(len(data), data, c.sizeof(Input)) == len(data)


def visible(proc, prefix):
    if proc and proc.is_running():
        return next((win["hwnd"] for win in windows(proc.pid)
                     if win["title"].startswith(prefix) and gui.IsWindowVisible(win["hwnd"])), None)


def app_window(hwnd):
    return Application(backend="uia").connect(handle=hwnd).window(handle=hwnd).wrapper_object()


def named(window, label, kind="Button"):
    return next((el for el in window.descendants(control_type=kind) if el.element_info.name == label), None)


def control(window, label, kind="Button"):
    return wait(lambda: named(window, label, kind), label)


def read(path):
    for attempt in range(8):
        try:
            return json.loads(path.read_bytes())
        except (PermissionError, FileNotFoundError):
            if attempt == 7:
                raise
            time.sleep(.03)


class Session:
    legacy_panel = False

    def __init__(self, folder, media, phase):
        self.base = base = Path(folder).resolve(strict=True)
        self.movie = Path(media).resolve(strict=True)
        check(base.parent == (ROOT / "out").resolve() and re.fullmatch(r"pp-private-[0-9a-f]{32}", base.name)
              and self.movie.parent == base and self.movie.name.startswith("keys_")
              and phase in ("default", "change", "custom"), "Invalid shortcut fixture")
        self.phase = phase
        self.mpv = (base / "app/mpv.id").is_file()
        self.data = base / "data"
        self.policy = self.data / "capture-policy.json"
        if self.mpv:
            self.exe = base / "mpv.exe"
            self.app = base / "app"
            self.args = []
            check(re.fullmatch("[0-9a-f]{32}", (self.app / "mpv.id").read_text())
                  and (base / "portable_config/scripts/PotTrace.dll").is_file(), "Missing portable mark")
        else:
            self.exe = base / "player/PotPlayerMini64.exe"
            plugin = self.exe.parent / "Extension/Playback/Statistics"
            self.app = Path(read(plugin / "pottrace-install.json")["ActiveDirectory"]).resolve(strict=True)
            channel = re.search("Channel=(test[0-9a-f]{32})", (plugin / "pottrace-bridge.ini").read_text("utf-16"))
            check(channel and self.app.is_relative_to(base / "Programs")
                  and "Isolated=1" in self.exe.with_suffix(".ini").read_text("utf-16"), "Unverified PotPlayer copy")
            self.args = ["--data-dir", self.data, "--channel", channel[1], "--collector"]
        self.host = self.app / "PotTrace.exe"
        self.studio = self.app / "PotTrace.BeautyPreview.exe"
        self.owned = {}
        self.proc = self.pipe = self.mem = None
        self.startup = subprocess.STARTUPINFO()
        self.startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        self.startup.wShowWindow = subprocess.SW_HIDE
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("POTTRACE_")}
        self.env.update(LOCALAPPDATA=str(base / "Local"), WEBVIEW2_USER_DATA_FOLDER=str(base / "webview"))
        for path in (self.host, self.exe, self.studio, self.data, self.policy):
            check(path.resolve(strict=True).is_relative_to(base), "Unexpected fixture path")
        self.old = ["Ctrl+Alt+" + letter for letter in "MBO"] + ["Ctrl+Z", "Ctrl+Y",
                    "Ctrl+Alt+" + ("P" if self.mpv else "H")] + ["Ctrl+Shift+" + letter for letter in "ULP"]
        self.new = ["Ctrl+Shift+F" + str(i) for i in range(1, 10)]
        self.active = self.new if phase == "custom" else self.old

    def owns(self, hwnd):
        proc, exe = self.owned[hwnd]
        check(proc.is_running() and Path(proc.exe()) == exe and gui.IsWindowVisible(hwnd)
              and win32process.GetWindowThreadProcessId(hwnd)[1] == proc.pid, "Window ownership changed")

    def focus(self, hwnd):
        self.owns(hwnd)
        if gui.IsIconic(hwnd):
            gui.ShowWindow(hwnd, 9)
        if u.GetForegroundWindow() != hwnd:
            u.SetForegroundWindow(hwnd)
            wait(lambda: u.GetForegroundWindow() == hwnd, "Test window not foreground, no input sent", 2)
        time.sleep(.22)
        self.owns(hwnd)
        check(u.GetForegroundWindow() == hwnd, "Lost foreground")

    def press(self, hwnd, chord, hold=None, registered=False):
        self.owns(hwnd)
        code = keys(chord)
        if not registered:
            check(free(chord), "Unexpected system conflict for " + chord)
        down = [(i, 0) for i in code]
        up = [(i, 2) for i in reversed(code)]
        check(not any(u.GetAsyncKeyState(key) < 0 for key in {*code, 16, 17, 18, 91, 92, 1, 2})
              and u.GetForegroundWindow() == hwnd, "Focus changed or input busy. No keys sent.")
        stamp = time.time_ns() // 1000000
        if hold:
            try:
                check(packet(down), "Key press failed")
                hold()
            finally:
                check(packet(up), "Key release failed")
        else:
            check(packet(down + up), "Shortcut was not delivered")
        time.sleep(.22)
        return stamp

    def check_shortcuts(self):
        # Use only Studio's documented alternate when another app owns
        # a default. Never send the occupied chord to its external owner.
        for index in (0, 2):
            if not free(self.old[index]):
                print("BUSY", self.old[index], "using Studio fallback")
                self.old[index] = self.old[index].replace("Alt+", "Alt+Shift+")
        for chord in [*self.old, *self.new]:
            check(free(chord), "External hotkey busy, no input sent: " + chord)

    def player_options(self):
        return ["--ao=null"]

    def start(self):
        guard()
        print("START", "mpv" if self.mpv else "PotPlayer", self.phase)
        self.check_shortcuts()
        check(not find_process(self.host) and not find_process(self.studio), "Prior instance still active")
        ipc = r"\\.\pipe\PotTrace-Test-" + uuid.uuid4().hex
        args = ["--input-ipc-server=" + ipc, "--no-osc", *self.player_options(), "--geometry=720x405+20+20",
                "--", self.movie] if self.mpv else [self.movie, "/new", "/seek=0"]
        self.proc = subprocess.Popen([self.exe, *args], cwd=self.exe.parent, startupinfo=self.startup, env=self.env)
        self.player = psutil.Process(self.proc.pid)
        cls = "mpv" if self.mpv else "PotPlayer64"
        self.video = wait(lambda: next((w["hwnd"] for w in windows(self.proc.pid)
                                        if w["cls"] == cls), None), "Player window", 20)
        self.owned[self.video] = (self.player, self.exe)
        gui.ShowWindow(self.video, 4)
        gui.SetWindowPos(self.video, 0, 16, 20, 720, 455, 0x50)
        if self.mpv:
            def connect():
                try:
                    return open(ipc, "r+b", buffering=0)
                except FileNotFoundError:
                    pass
            self.pipe = wait(connect, "Test mpv IPC")
        self.stats = wait(lambda: find_process(self.host), "Statistics host", 15)
        self.panel = wait(lambda: find_process(self.studio), "Studio listener", 15)
        if not self.mpv:
            cmdline = self.stats.cmdline()
            check(self.args[3] in cmdline and str(self.data) in cmdline, "Unexpected statistics channel")
        wait(lambda: self.position() > 2200, "Real playback", 14)
        check(not read(self.policy)["RecordingPaused"], "Capture disabled before test")
        self.focus(self.video)
        print("PASS playing", self.position(), "ms")

    def ipc(self, *command):
        self.pipe.write(json.dumps(dict(command=command, request_id=13)).encode() + b"\n")
        while True:
            result = json.loads(self.pipe.readline())
            if result.get("request_id") == 13:
                check(result["error"] == "success", "mpv rejected test command")
                return result.get("data")

    def position(self):
        if self.mpv:
            return int(self.ipc("get_property", "time-pos") * 1000)
        return send(self.video, 0x400, 0x5004)

    def pause(self, value):
        self.owns(self.video)
        if self.mpv:
            self.ipc("set_property", "pause", value)
        else:
            send(self.video, 0x400, 0x5007, 1 if value else 2)
        time.sleep(.35)

    def close(self):
        if self.pipe:
            self.pipe.close()
        if self.mem:
            self.mem.close()
        if self.proc and self.proc.poll() is None:
            for win in windows(self.proc.pid):
                if win["cls"] in ("PotPlayer64", "mpv"):
                    u.PostMessageW(win["hwnd"], 16, 0, 0)
            try:
                self.proc.wait(8)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                self.proc.wait(4)
        if find_process(self.host):
            subprocess.run([self.host, *self.args, "--exit"], env=self.env,
                           startupinfo=self.startup, timeout=10, check=True)
        wait(lambda: not find_process(self.host) and not find_process(self.studio), "Shutdown", 15)

    def panel_control(self, name):
        if not self.legacy_panel:
            select_tool(self.ui, name)
        return self.ui.child_window(auto_id=name).wrapper_object()

    def word(self, offset):
        return struct.unpack_from("<i", self.mem, offset)[0]

    def rendered(self):
        return self.word(40) == 1 and self.word(84) == self.word(128) > 0

    def wait_for_mode(self, name, precise):
        # A live probe handle would itself prevent the next CreateNew.
        # Keep the mapping only after the requested mode has rendered.
        # The --previous motion fixture retains the Face5 control layout.
        self.pose_offset = 15796 if self.legacy_panel else 15900

        def ready():
            check(self.panel_control("Original").is_enabled(),
                  self.panel_control("Feedback").window_text())
            handle = kernel.OpenFileMappingW(4, False, name)
            if not handle:
                return False
            try:
                self.mem = mmap.mmap(-1, self.pose_offset + 4, tagname=name, access=mmap.ACCESS_READ)
            finally:
                kernel.CloseHandle(w.HANDLE(handle))
            if (self.word(44) == 1 and self.rendered() and
                    (self.word(60) > 0) == precise and bool(self.word(132) & 8) != precise):
                return True
            self.mem.close()
            self.mem = None
            return False

        # Only the first installed PotPlayer callback can take up to 12 s.
        pending = (not self.mpv and hasattr(self, "signal") and
                   struct.unpack_from("<iii", self.signal) == (0, 0, -1))
        wait(ready, "Precise face render" if precise else "Basic render", 14 if pending else 10)

    def original(self):
        return (self.word(40) == 6 and self.word(84) == self.word(128) > 0 and
                (struct.unpack_from("<q", self.mem, 32)[0] & ((1 << 41) - 1)) == 0)

    def stroke(self):
        self.panel_control("Mesh").toggle()
        self.panel_control("EditMode").toggle()
        self.focus(self.panel_hwnd)
        wait(lambda: self.rendered() and self.word(132) == 3 and self.word(748) == 1, "Tracking test portrait")
        overlay = wait(lambda: visible(self.panel, "PotTrace · 网格交互"), "Edit overlay")
        self.owned[overlay] = (self.panel, self.studio)
        wait(lambda: gui.GetClientRect(overlay)[2] > 160, "Visible overlay")
        time.sleep(.22)
        _, _, width, height = gui.GetClientRect(overlay)
        x, y = struct.unpack_from("<ff", self.mem, 792)
        x, y = round(x * width), round(y * height)
        check(0 < x < width-16 and 0 < y < height, "Invalid test point")
        before = win32api.GetCursorPos()

        def pointer(message, delta, button):
            self.owns(overlay)
            check(u.GetForegroundWindow() == self.panel_hwnd, "Studio focus changed")
            point = gui.ClientToScreen(overlay, (x+delta, y))
            if message == 0x201:
                check(gui.WindowFromPoint(point) == overlay, "Overlay covered")
            win32api.SetCursorPos(point)
            time.sleep(.04)
            send(overlay, message, button, (y << 16) | (x+delta))

        try:
            pointer(0x200, 0, 0)
            pointer(0x201, 0, 1)
            try:
                pointer(0x200, 16, 1)
                time.sleep(.16)
            finally:
                send(overlay, 0x202, 0, (y << 16) | (x+16))
        finally:
            win32api.SetCursorPos(before)
        wait(lambda: self.rendered() and self.word(156) == 1, "Retouch applied")

    def studio_keys(self):
        self.pause(True)
        self.focus(self.video)
        if self.phase == "custom":
            self.press(self.video, self.old[0])
            check(not visible(self.panel, "PotTrace Studio"), "Old panel shortcut still active")
        self.press(self.video, self.active[0], registered=True)
        h = self.panel_hwnd = wait(lambda: visible(self.panel, "PotTrace Studio"), "Show Studio")
        self.owned[h] = (self.panel, self.studio)
        self.focus(h)
        self.ui = Application(backend="uia").connect(handle=h).window(handle=h)
        p = self.panel_control
        wait(lambda: p("SwitchEffect").is_enabled(), "Effect enabled")
        if self.phase == "change":
            p("ShortcutEditor").expand()
            fields = [p(i+"Key") for i in ("Panel", "Toggle", "Original", "Undo", "Redo")]
            fields[0].iface_value.SetValue(self.old[5])
            p("SaveShortcuts").invoke()
            wait(lambda: p("ShortcutError").window_text(), "Statistics conflict in Studio")
            for field, key in zip(fields, self.new):
                field.iface_value.SetValue(key)
            p("SaveShortcuts").invoke()
            path = self.data / "studio-shortcuts.json"
            wait(path.exists, "Save Studio bindings")
            check(list(read(path).values()) == self.new[:5], "Saved Studio keys")
            self.focus(h)
            self.press(h, self.new[0], registered=True)
            wait(lambda: not gui.IsWindowVisible(h), "Immediate panel rebind")
            print("PASS Studio rejected statistics collision, applied and saved five bindings")
            self.pause(False)
            return
        print("PASS Studio panel", self.active[0])
        p("Precise").toggle()
        wait(lambda: p("SwitchEffect").is_enabled(), "Prepare face model", 14)
        if self.phase == "custom":
            self.press(h, self.old[1])
            check(not p("Original").is_enabled(), "Old toggle still active")
        self.press(h, self.active[1], registered=True)
        wait(lambda: p("Original").is_enabled(), "Effect on")
        created = c.c_longlong()
        rest = (c.c_longlong * 3)()
        check(kernel.GetProcessTimes(c.c_void_p(int(self.proc._handle)), c.byref(created), c.byref(rest, 0),
                                     c.byref(rest, 8), c.byref(rest, 16)), "Player clock")
        name = f"Local\\PotTrace.Face8.{self.proc.pid}.{created.value}"
        self.wait_for_mode(name, True)
        print("PASS effect enabled and rendered", self.active[1])
        for precise in (False, True):
            self.mem.close()
            self.mem = None
            self.owns(h)
            p("Precise").toggle()
            self.wait_for_mode(name, precise)
        print("PASS precise off and on without disabling effects")
        if self.phase == "custom":
            def unchanged():
                time.sleep(.32)
                check(self.rendered() and not self.original(), "Old compare still active")
            self.press(h, self.old[2], unchanged)
        self.press(h, self.active[2], lambda: wait(self.original, "Hold original", 2), registered=True)
        wait(lambda: self.rendered() and not self.original(), "Release original")
        print("PASS hold, original render and release", self.active[2])
        self.stroke()
        for index, expected in ((3, 0), (4, 1)):
            if self.phase == "custom":
                self.press(h, self.old[index])
                check(self.word(156) == 1-expected, "Old edit key still active")
            self.press(h, self.active[index])
            wait(lambda: self.rendered() and self.word(156) == expected, "Undo / redo rendering")
            check(p("EditCount").window_text().startswith(str(expected)+" /"), "Wrong edit count")
            print("PASS", self.active[index], "rendered strokes", expected)
        self.press(h, self.active[1], registered=True)
        wait(lambda: not p("Original").is_enabled(), "Effect off")
        self.press(h, self.active[0], registered=True)
        wait(lambda: not gui.IsWindowVisible(h), "Panel hidden")
        self.pause(False)

    def statistics_keys(self, password):
        self.focus(self.video)
        if self.phase == "custom":
            self.press(self.video, self.old[5])
            check(not visible(self.stats, "PotTrace · "), "Old show shortcut still active")
        # Exercise a short-lived external registration, e.g. when the previous
        # foreground app hasn't yet noticed it lost focus. Never send this
        # combination during the conflict.
        busy = self.phase != "change"
        if busy:
            check(reserve(self.active[8]), "Could not reserve fixture key")
        try:
            self.press(self.video, self.active[5], registered=True)
            h = wait(lambda: visible(self.stats, "PotTrace · "), "Open statistics")
            self.owned[h] = (self.stats, self.host)
            self.focus(h)
        finally:
            if busy:
                check(u.UnregisterHotKey(0, 0x6231), "Release test reservation")
        if busy:
            wait(lambda: not free(self.active[8]), "Reacquire after conflict", 3)
            self.focus(self.video)
            wait(lambda: free(self.active[8]), "Release outside statistics", 2)
            self.focus(h)
            wait(lambda: not free(self.active[8]), "Reacquire after activation", 2)
            print("PASS temporary conflict, foreground release and reacquisition")
        win = app_window(h)
        print("PASS open stats", self.active[5])
        wait(lambda: named(win, "设置", "MenuItem"), "Guest settings")
        check(not named(win, "隐私设置") and not named(win, "进入本人视图"), "Guest leak")
        if self.phase == "default":
            named(win, "设置", "MenuItem").invoke()
            field = control(win, "打开播放统计", "Edit")
            for index in (0, 2):
                if "+Shift+" in self.old[index]:
                    field.iface_value.SetValue(self.old[index])
                    control(win, "完成").invoke()
                    control(win, "该快捷键不可用，请换一个。", "Text")
                    time.sleep(.2)
                    check(named(win, "打开播放统计", "Edit"), "Lost an active Studio fallback")
                    print("PASS protected Studio fallback", self.old[index])
            control(win, "管理记录…").invoke()
            control(win, "应用")
            self.press(h, self.active[6])
            check(not named(win, "隐私密码", "Edit") and not named(win, "隐私设置"), "Guest manager disclosed owner tools")
            control(win, "应用").invoke()
            wait(lambda: not named(win, "应用"), "Dismiss guest manager")
            print("PASS guest manager kept the owner entry hidden")
        if self.phase == "change":
            named(win, "设置", "MenuItem").invoke()
            field = control(win, "打开播放统计", "Edit")
            for collision in (self.old[8], self.new[0]):
                field.iface_value.SetValue(collision)
                control(win, "完成").invoke()
                control(win, "该快捷键不可用，请换一个。", "Text")
                time.sleep(.2)
            field.iface_value.SetValue(self.new[5])
            control(win, "完成").invoke()
            wait(lambda: not named(win, "打开播放统计", "Edit"), "Save show binding")
            print("PASS protected and Studio collisions rejected, saved", self.new[5])
            self.press(h, self.new[5], registered=True)
        if self.phase == "custom":
            self.press(h, self.old[6])
            check(not named(win, "隐私密码", "Edit"), "Old entry still active")
        self.press(h, self.active[6])
        password_field = control(win, "隐私密码", "Edit")
        check(password_field.element_info.element.CurrentIsPassword, "Missing password protection")
        check(not named(win, "隐私设置"), "Owner exposed before password")
        self.owns(h)
        password_field.iface_value.SetValue(password)
        control(win, "进入本人视图").invoke()
        control(win, "隐私设置")
        print("PASS password required, authenticated", self.active[6])
        if self.phase == "change":
            control(win, "隐私设置").invoke()
            nav = wait(lambda: named(win, "密码与上锁") or named(win, "隐私设置", "ComboBox"), "Security settings")
            if nav.element_info.control_type == "ComboBox":
                nav.select(4)
            else:
                nav.invoke()
            fields = [control(win, label, "Edit") for label in ("进入本人视图", "立即上锁所有统计窗口", "隐藏历史、暂停统计并上锁")]
            fields[1].iface_value.SetValue(self.old[6])
            control(win, "保存设置").invoke()
            control(win, "快捷键重复或已被占用，请换一个组合。", "Text")
            for field, key in zip(fields, self.new[6:]):
                field.iface_value.SetValue(key)
            control(win, "保存设置").invoke()
            control(win, "设置已保存", "Text")
            self.focus(h)
            self.press(h, self.new[7])
            wait(lambda: named(win, "设置", "MenuItem") and not named(win, "保存设置"), "Lock after change")
            print("PASS duplicate rejected and immediate lock after change")
            return
        if self.phase == "custom":
            self.press(h, self.old[7])
            check(named(win, "隐私设置"), "Old lock still active")
        self.press(h, self.active[7])
        wait(lambda: named(win, "设置", "MenuItem") and not named(win, "隐私设置"), "Owner locked")
        print("PASS locked", self.active[7])
        wait(lambda: self.position() > 12000, "Recorded playback", 20)
        if self.phase == "custom":
            self.press(h, self.old[8])
            check(not read(self.policy)["RecordingPaused"], "Old concealment still active")
        key = self.press(h, self.active[8], registered=True)
        (self.base / "key-ms.txt").write_text(str(key))
        wait(lambda: read(self.policy)["RecordingPaused"], "Concealment")
        self.press(h, self.active[8], registered=True)
        time.sleep(.7)

        def hashes():
            return {f: hashlib.sha256(f.read_bytes()).digest() for f in self.data.rglob("*.sealed")}

        before = hashes()
        pos = self.position()
        wait(lambda: self.position() > pos+2000, "Ongoing playback")
        check(before and before == hashes() and read(self.policy)["RecordingPaused"], "Recording continued")
        print("PASS repeated concealment, playback continued without writing", self.active[8])


if __name__ == "__main__":
    session = Session(*sys.argv[1:])
    secret = sys.stdin.readline().strip()
    check(re.fullmatch("[0-9A-F]{40}", secret), "Run only via the credential fixture")
    try:
        session.start()
        session.studio_keys()
        session.statistics_keys(secret)
    finally:
        session.close()
