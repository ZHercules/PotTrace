"""Isolated Studio player-switch, stop and graphics memory audit."""
import argparse
import json
import mmap
from pathlib import Path
import struct
import subprocess
import time
import uuid

from studio_reserve import Probe
from studio_motion import Graphics, ROOT, check, psutil, wait
from shortcut_player import guard, send


class Lifetime(Probe):
    def player_options(self):
        return [*super().player_options(), "--idle=yes", "--force-window=yes"]

    def mark(self, step, since=None):
        owners = [self.player, self.stats, self.panel]
        owners.extend(p for p in self.panel.children(recursive=True) if p.is_running())
        graphics = Graphics([p.pid for p in owners])
        try:
            time.sleep(.08)
            gpu = graphics.get()
            mem = [round(p.memory_info().private / 1048576, 1) for p in owners if p.is_running()]
            print("phase", json.dumps(dict(step=step, player=mem[0], private=round(sum(mem), 1),
                elapsedMs=round((time.monotonic()-since)*1000) if since is not None else None,
                children=mem[3:], dedicated=round(gpu["dedicated"]/1048576, 1) if "dedicated" in gpu else None,
                shared=round(gpu["shared"]/1048576, 1) if "shared" in gpu else None,
                bound=bool(self.channel()[1]), draws=struct.unpack_from("<i", self.counter, 8)[0])), flush=True)
        finally:
            graphics.close()

    def replace(self, path):
        self.owns(self.video)
        check(path.resolve(strict=True).parent == self.base and path.name.startswith("keys_"), "Unsafe fixture")
        if self.mpv:
            self.ipc("loadfile", str(path), "replace")
        else:
            guard(self.proc.pid)
            subprocess.run([self.exe, path, "/current", "/seek=0"], cwd=self.exe.parent,
                           env=self.env, startupinfo=self.startup, timeout=8, check=True)

    def run(self, changes):
        self.open_controls()
        self.mark("plain")
        self.precise.toggle()
        time.sleep(.25)
        wait(self.effect.is_enabled, "Load model", 12)
        option = self.panel_control("Prerender")
        prior = option.get_toggle_state()
        try:
            if bool(prior) != self.filter:
                option.toggle()
            self.panel_control("BodyGroup").expand()
            for k in ("Smooth", "Lift"):
                self.panel_control(k).iface_range_value.SetValue(0)
            for i in range(changes + 1):
                if i:
                    token = self.channel()[1]
                    self.release()
                    changing = time.monotonic()
                    self.replace(self.base / ("keys_face60.mp4" if i % 2 else "keys_body60.mp4"))
                    wait(lambda: abs(self.channel()[0]) not in (0, token), "New playback token", 9)
                    wait(lambda: not self.channel()[1] and not self.original_control.is_enabled(),
                         "Effect withdrew on movie change", 6)
                    time.sleep(.45)
                    self.mark("detached" + str(i), changing)
                self.owns(self.panel_hwnd)
                self.panel_control("Slim").iface_range_value.SetValue(80 if i % 2 else 0)
                self.panel_control("Waist").iface_range_value.SetValue(0 if i % 2 else 80)
                before = struct.unpack_from("<i", self.counter, 8)[0]
                self.effect.invoke()
                self.wait_for_mode(self.face, True)
                time.sleep(1.85)
                self.mark("active" + str(i))
                if self.filter:
                    check(struct.unpack_from("<i", self.counter, 8)[0] > before, "No verified draw after switch")
            self.owns(self.video)
            self.release()
            stopping = time.monotonic()
            if self.mpv:
                self.ipc("stop")
                wait(lambda: self.ipc("get_property", "idle-active"), "Stop")
            else:
                send(self.video, 0x319, self.video, 13 << 16)
                wait(lambda: send(self.video, 0x400, 0x5006) not in (1,2), "Stop")
            wait(lambda: not self.channel()[1] and not self.original_control.is_enabled(), "Unbound on stop")
            count = struct.unpack_from("<i", self.counter, 8)[0]
            stopped = time.monotonic()
            for delay in (.25, 2, 6):
                time.sleep(max(0, stopped + delay - time.monotonic()))
                self.mark("stopped" + str(delay), stopping)
                check(not self.channel()[1] and struct.unpack_from("<i", self.counter, 8)[0] == count,
                      "Drawing after stop")
        finally:
            if option.get_toggle_state() != prior:
                option.toggle()


def session(cls, player, movie, filtered, fps):
    path = ROOT / "out/motion/players" / (player + ".txt")
    base = Path(path.read_text(encoding="utf-8-sig").strip()).resolve(strict=True)
    s = cls(base, base / movie, "default")
    check(s.mpv == (player == "mpv") and (s.mpv or not filtered), "Wrong player or filter")
    key = uuid.uuid4().hex
    s.counter = mmap.mmap(-1, 17*4, tagname="Local\\PotTrace.Draw." + key)
    s.env["POTTRACE_DRAW_COUNTERS"] = key
    s.monitor = False
    s.fps, s.filter, s.kind = fps, filtered, "body"
    return s


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("player", choices=["pp", "mpv"])
    parser.add_argument("--filter", action="store_true")
    parser.add_argument("--changes", type=int, choices=range(1, 21), default=4)
    args = parser.parse_args()
    probe = session(Lifetime, args.player, "keys_body60.mp4", args.filter, 60)
    try:
        probe.run(args.changes)
    finally:
        probe.close()
        probe.counter.close()
