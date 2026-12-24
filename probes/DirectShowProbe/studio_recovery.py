"""Interactive Studio endurance check. Run only on the disposable shortcut fixture."""
import argparse
import ctypes as c
import json
import mmap
import sqlite3
from contextlib import closing
import struct
import subprocess
import time
from pathlib import Path

from shortcut_player import Session, check, gui, kernel, send, u, visible, w, wait
from run_collector_probe import guard
import win32event
import win32api
from pywinauto import Application


class Recovery(Session):
    def check_shortcuts(self):
        # Other Studio instances may own the global shortcuts. This probe
        # only uses UIA, per-process events and messages to verified windows.
        pass

    def press(self, *args, **kwargs):
        raise RuntimeError("System-wide keyboard input is disabled in this probe")

    def close(self):
        if hasattr(self, "signal"):
            self.signal.close()
        if self.proc:
            super().close()

    def focus(self, hwnd):
        # Only UI Automation, process-specific commands and show events.
        self.owns(hwnd)

    def open_controls(self):
        self.start()
        times = (c.c_longlong * 4)()
        check(kernel.GetProcessTimes(c.c_void_p(int(self.proc._handle)),
              *[c.byref(times, i) for i in range(0, 32, 8)]), "Player clock")
        suffix = f"{self.proc.pid}.{times[0]}"
        self.face = "Local\\PotTrace.Face7." + suffix
        signal = "Local\\PotTrace." + ("Mpv." if self.mpv else "PotPlayer.") + suffix
        handle = kernel.OpenFileMappingW(4, False, signal)
        check(handle, "Missing media token")
        try:
            self.signal = mmap.mmap(-1, 16, tagname=signal, access=mmap.ACCESS_READ)
        finally:
            kernel.CloseHandle(w.HANDLE(handle))
        mark = "mpv-" + (self.app / "mpv.id").read_text().strip() if self.mpv else self.app.name
        event = win32event.OpenEvent(2, False, "Local\\PotTrace.Studio." + mark)
        win32event.SetEvent(event)
        event.Close()
        h = self.panel_hwnd = wait(lambda: visible(self.panel, "PotTrace Studio"), "Studio")
        self.owned[h] = (self.panel, self.studio)
        self.owns(h)
        self.ui = Application(backend="uia").connect(handle=h).window(handle=h)
        self.effect = self.panel_control("SwitchEffect")
        self.original_control = self.panel_control("Original")
        self.precise = self.panel_control("Precise")
        self.feedback = self.panel_control("Feedback")

    def open_panel(self):
        self.open_controls()
        # Exercise Studio's actual first-open behavior, without waiting
        # for the playback callback before the user can open the panel.
        self.precise.toggle()
        time.sleep(.15)
        wait(self.effect.is_enabled, "Prepare model", 12)
        self.effect.invoke()
        self.wait_for_mode(self.face, True)
        active, self.token = self.channel()
        check(self.token > 0 and abs(active) == self.token, "Missing verified playback token")

    def channel(self):
        return struct.unpack_from("<ii", self.signal)

    def number(self, offset):
        return struct.unpack_from("<q", self.mem, offset)[0]

    def confirm(self):
        check(self.original_control.is_enabled(), self.feedback.window_text())
        active, bound = self.channel()
        check(abs(active) == bound == self.token, "Target changed")
        wait(lambda: self.rendered() and self.number(8) > 0, "Fresh frame", 3)

    def minimize(self):
        self.owns(self.video)
        gui.ShowWindow(self.video, 6)
        wait(lambda: gui.IsIconic(self.video), "Minimize")
        wait(lambda: self.number(8) == self.number(32) == self.number(24) == 0,
             "Withdraw heartbeat, command and surface", 2)

    def restore(self):
        self.owns(self.video)
        gui.ShowWindow(self.video, 9)
        wait(lambda: not gui.IsIconic(self.video), "Restore")

    def release(self):
        self.mem.close()
        self.mem = None

    def recover(self):
        for paused in (False, True):
            self.pause(paused)
            self.confirm()
            for hold in (.06, .65):
                rev, worker = self.word(84), self.word(60)
                self.minimize()
                time.sleep(hold)
                if hold > .5:
                    check("重新连接" in self.feedback.window_text() or
                          "Reconnecting" in self.feedback.window_text(), "Missing reconnect status")
                start = time.monotonic()
                self.restore()
                wait(lambda: self.word(84) > rev and self.rendered(), "Same renderer recovered", 3)
                self.confirm()
                check(self.word(60) == worker, "Model restarted")
                print("PASS recovered", "paused" if paused else "playing", hold,
                      round((time.monotonic()-start)*1000), "ms", flush=True)
        self.pause(False)
        self.minimize()
        wait(lambda: not self.original_control.is_enabled(), "Retry deadline", 4)
        self.release()
        self.restore()
        time.sleep(.4)
        check(self.channel()[1] == 0 and not self.original_control.is_enabled(), "Unexpected retry")
        self.effect.invoke()
        self.wait_for_mode(self.face, True)
        self.confirm()
        print("PASS timeout and explicit reconnect", flush=True)
        self.minimize()
        self.effect.invoke()
        self.release()
        self.restore()
        time.sleep(.7)
        check(self.channel()[1] == 0 and not self.original_control.is_enabled(), "Manual off ignored")
        self.effect.invoke()
        self.wait_for_mode(self.face, True)
        print("PASS manual off cancels retry", flush=True)

    def modes(self, count):
        for i in range(count):
            if i == count // 2:
                self.pause(True)
            for precise in (False, True):
                self.release()
                self.owns(self.panel_hwnd)
                self.precise.toggle()
                self.wait_for_mode(self.face, precise)
                self.confirm()
            if i % 10 == 9 or i == count-1:
                print("PASS precision cycles", i+1, "panel MiB", round(self.panel.memory_info().rss/1048576, 1), flush=True)
        self.pause(False)

    def rapid_switch(self):
        # A checkbox can change again before a worker finishes shutting down.
        self.release()
        for i in range(11):
            self.owns(self.panel_hwnd)
            self.precise.toggle()
        self.wait_for_mode(self.face, False)
        self.confirm()
        self.minimize()
        self.release()
        self.precise.toggle()
        time.sleep(.2)
        self.restore()
        self.wait_for_mode(self.face, True)
        self.confirm()
        print("PASS latest mode during recovery", flush=True)

    def resize(self, count):
        for i in range(count):
            for width, height in ((840, 524), (720, 455)):
                self.owns(self.video)
                last = self.word(48)
                gui.SetWindowPos(self.video, 0, 16, 20, width, height, 0x14)
                wait(lambda: self.word(48) > last, "Presentation after resize")
                self.confirm()
        print("PASS resize cycles", count, flush=True)

    def fullscreen(self, count):
        def fills_monitor():
            self.owns(self.video)
            _, _, width, height = gui.GetClientRect(self.video)
            x, y = gui.ClientToScreen(self.video, (0, 0))
            left, top, right, bottom = win32api.GetMonitorInfo(
                win32api.MonitorFromWindow(self.video, 2))["Monitor"]
            return x <= left and y <= top and x+width >= right and y+height >= bottom

        check(not fills_monitor(), "Expected windowed playback")
        for i in range(count):
            for full in (True, False):
                self.owns(self.video)
                if self.mpv:
                    self.ipc("set_property", "fullscreen", full)
                else:
                    # Deliver Enter only to the verified test player's own queue.
                    check(not any(u.GetAsyncKeyState(key) < 0 for key in (13, 16, 17, 18, 91, 92)),
                          "Keyboard busy")
                    gui.PostMessage(self.video, 0x100, 13, 0x001C0001)
                    gui.PostMessage(self.video, 0x101, 13, 0xC01C0001)
                wait(lambda: fills_monitor() == full, "Fullscreen transition", 3)
                last = self.word(48)
                wait(lambda: self.word(48) > last, "Presentation after fullscreen")
                self.confirm()
                check(fills_monitor() == full, "Unstable fullscreen transition")
            if i % 10 == 9 or i == count-1:
                print("PASS fullscreen cycles", i+1, flush=True)

    def replace_while_suspended(self):
        other = (self.base / "keys_next.mp4").resolve(strict=True)
        check(other.parent == self.base, "Unexpected next clip")
        self.minimize()
        self.release()
        self.owns(self.video)
        if self.mpv:
            self.ipc("loadfile", str(other), "replace")
        else:
            guard(self.proc.pid)
            subprocess.run([self.exe, other, "/current", "/seek=0"], cwd=self.exe.parent,
                           env=self.env, startupinfo=self.startup, timeout=8, check=True)
        wait(lambda: abs(self.channel()[0]) not in (0, self.token), "New movie")
        self.restore()
        wait(lambda: not self.original_control.is_enabled(), "Stop on replacement")
        time.sleep(.4)
        check(self.channel()[1] == 0 and not self.original_control.is_enabled(), "Unexpected rebind")
        print("PASS no effects transferred to the next movie", flush=True)

    def public_session(self):
        # Inspect only the active checkpoint in the disposable public fixture.
        path = (self.data / "pottrace.db").resolve(strict=True)
        check(path.parent == self.data, "Unexpected history path")
        with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
            row = db.execute("SELECT Value FROM Metadata WHERE Key='tracker'").fetchone()
        active = json.loads(row[0])["Active"]
        sessions = [item["Record"]["SessionId"] for item in active.values()
                    if (item.get("Owner") or {}).get("Id") == self.proc.pid]
        check(len(sessions) == 1, "Expected one active session for this player")
        return sessions[0]

    def panels(self, count):
        session = self.public_session()
        for i in range(count):
            self.owns(self.video)
            subprocess.run([self.host, *self.args, "--show"], env=self.env, startupinfo=self.startup,
                           timeout=10, check=True)
            h = wait(lambda: visible(self.stats, "PotTrace · "), "Statistics")
            self.owned[h] = (self.stats, self.host)
            self.owns(h)
            self.confirm()
            check(u.PostMessageW(h, 16, 0, 0), "Close failed")
            wait(lambda: not gui.IsWindowVisible(h), "Hide statistics")
            self.confirm()
            if i % 10 == 9 or i == count-1:
                check(self.public_session() == session, "Statistics split the session")
                print("PASS statistics cycles", i+1, flush=True)

    def pauses(self, count):
        for i in range(count):
            for paused in (True, False):
                self.owns(self.video)
                if self.mpv:
                    self.ipc("set_property", "pause", paused)
                else:
                    send(self.video, 0x400, 0x5007, 1 if paused else 2)
                wait(lambda: (self.channel()[0] < 0) == paused, "Playback status", 3)
                self.confirm()
            if i % 10 == 9 or i == count-1:
                print("PASS pause cycles", i+1, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--cycles", type=int, default=3)
    parser.add_argument("--resize", type=int, default=0)
    parser.add_argument("--fullscreen", type=int, default=0)
    parser.add_argument("--replace", action="store_true")
    args = parser.parse_args()
    test = Recovery(args.folder, args.folder / "keys_face.mp4", "default")
    try:
        test.open_panel()
        test.recover()
        test.modes(args.cycles)
        test.rapid_switch()
        test.panels(args.cycles)
        test.pauses(args.cycles)
        if args.resize:
            test.resize(args.resize)
        if args.fullscreen:
            test.fullscreen(args.fullscreen)
        if args.replace:
            test.replace_while_suspended()
        print("PASS Studio", flush=True)
    except Exception:
        if hasattr(test, "feedback"):
            print("Feedback", test.feedback.window_text(), test.channel(), flush=True)
        raise
    finally:
        test.close()
