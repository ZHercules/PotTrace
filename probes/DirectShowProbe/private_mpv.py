"""Real mpv playback in one Verify-PrivatePlayback disposable copy only."""
import ctypes as c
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

from private_player import ROOT, psutil, u, windows, send_to_fixture, start_pressure
from shortcut_player import check, wait, find_process, visible, Input, Keyboard, read


class Player:
    def __init__(self, folder, media, startup, env, idle=False):
        name = r"\\.\pipe\PotTrace-Test-" + uuid.uuid4().hex
        self.proc = subprocess.Popen([folder / "mpv.exe", "--input-ipc-server=" + name,
            "--pause=yes" if idle else "--pause=no", "--keep-open=no", "--idle=no", "--no-terminal", "--no-osc", "--ao=null", "--geometry=480x270+16+16", "--", media],
            cwd=folder, startupinfo=startup, env=env)
        self.report = mmap.mmap(-1, 8, tagname="Local\\PotTrace.MpvStopTest." + str(self.proc.pid))
        self.pipe = None

        def connect():
            check(self.proc.poll() is None, "Player exited before IPC")
            try:
                return open(name, "r+b", buffering=0)
            except FileNotFoundError:
                return None
        try:
            self.pipe = wait(connect, "mpv IPC", 12)
            if idle:
                wait(lambda: self.ipc("get_property", "duration"), "Loaded paused", 12)
            else:
                wait(lambda: self.pos() > 0, "First frame", 12)
        except Exception:
            self.close()
            raise

    def ipc(self, *command):
        self.pipe.write(json.dumps(dict(command=command, request_id=7)).encode() + b"\n")
        while True:
            data = self.pipe.readline()
            check(data, "mpv IPC closed")
            msg = json.loads(data)
            if msg.get("request_id") == 7:
                if msg["error"] == "property unavailable":
                    return None
                check(msg["error"] == "success", "mpv IPC command failed")
                return msg.get("data")

    def pos(self):
        return round(1000 * (self.ipc("get_property", "time-pos") or 0))

    def pause(self, value):
        self.ipc("set_property", "pause", value)
        wait(lambda: self.ipc("get_property", "pause") == value, "mpv pause")

    def stopped(self):
        return struct.unpack_from("<q", self.report)[0]

    def close(self):
        self.report.close()
        if self.pipe:
            self.pipe.close()
        if self.proc.poll() is None:
            for win in windows(self.proc.pid):
                if win["cls"] == "mpv":
                    u.PostMessageW(win["hwnd"], 16, 0, 0)
            try:
                self.proc.wait(timeout=7)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                self.proc.wait(timeout=5)
                raise


def conceal(folder, players, mode, host, startup, env, jobs):
    load = len(players) > 1
    paused = mode == "concealPaused"
    exe = folder / "app/PotTrace.exe"
    settings = folder / "Data/capture-policy.json"
    target = 4500 if mode == "concealEarly" else 11500
    wait(lambda: min(p.pos() for p in players) > target - (3500 if load else 1800),
         "Preroll", 18)
    check(host.is_running() and (folder / "Data/.pottrace.writer").exists(), "Statistics host stopped")
    subprocess.run([exe, "--show"], cwd=folder, startupinfo=startup, env=env, timeout=8, check=True)
    hwnd = wait(lambda: visible(host, "PotTrace · "), "Fixture statistics")
    u.SetForegroundWindow(hwnd)
    wait(lambda: u.GetForegroundWindow() == hwnd, "Foreground test window", 2)
    time.sleep(.2)
    counter, frequency = c.c_longlong(), c.c_longlong()
    c.windll.kernel32.QueryPerformanceFrequency(c.byref(frequency))
    u.SendInput.argtypes = [c.c_uint, c.POINTER(Input), c.c_int]

    def press(main, stall):
        check(host.is_running() and Path(host.exe()) == exe and visible(host, "PotTrace · ") == hwnd
              and u.GetForegroundWindow() == hwnd and all(p.proc.poll() is None for p in players),
              "Test process or foreground changed. No input sent.")
        chord = (Input * 6)(*(Input(1, Keyboard(key, 0, release, 0, 0))
                            for release, keys in [(0, (17, 16, main)), (2, (main, 16, 17))] for key in keys))
        return send_to_fixture(host, hwnd, chord, stall, counter)

    if mode == "concealCustom":
        press(80, False)
        time.sleep(.6)
        check(not read(settings)["RecordingPaused"] and not any(p.stopped() for p in players),
              "Old chord still active")
        print("PASS old shortcut inactive", flush=True)
    if load:
        cpus = start_pressure(host, [(p.proc, p.pos) for p in players], startup, jobs)
    wait(lambda: min(p.pos() for p in players) >= target, "Before shortcut", 8)
    if paused:
        players[0].pause(True)
    check(all(not p.stopped() for p in players), "Unexpected stop before shortcut")
    check(all(j.poll() is None for j in jobs), "CPU load ended before test")
    if load:
        busy = psutil.cpu_percent(percpu=True)
        print("test CPUs busy %", [busy[i] for i in cpus],
              "UI stall ms", 0 if mode == "concealLoad" else 450, flush=True)
    key = press(0x78 if mode == "concealCustom" else 80, load and mode != "concealLoad")
    (folder / "key-ms.txt").write_text(str(key), encoding="ascii")
    wait(lambda: all(p.stopped() for p in players), "mpv capture stop", 3)
    for p in players:
        lag = (p.stopped() - counter.value) * 1000 / frequency.value
        print(f"key-to-stop={lag:.3f} ms", flush=True)
        check(lag >= 0, "Negative stop latency")
    wait(lambda: read(settings)["RecordingPaused"], "Durable stop")
    if paused:
        players[0].pause(False)
    time.sleep(.55)

    def hashes():
        return {f: hashlib.sha256(f.read_bytes()).digest() for f in (folder / "Data").rglob("*.sealed")}
    before = hashes()
    check(not any(p.proc.poll() is not None for p in players), "Player closed before observation")
    positions = [p.pos() for p in players]
    wait(lambda: all(p.pos() >= pos + 2000 for p, pos in zip(players, positions)), "Playback continued")
    check(before and before == hashes(), "Sealed observations changed after concealment")
    print("PASS playback continued for 2000 ms, sealed data unchanged", flush=True)


def play(folder, media, mode):
    folder = folder.resolve(strict=True)
    media = media.resolve(strict=True)
    marker = (folder / "app/mpv.id").read_text()
    check(folder.parent == ROOT / "out" and re.fullmatch("pp-private-[0-9a-f]{32}", folder.name)
          and re.fullmatch("[0-9a-f]{32}", marker) and media.is_relative_to(folder)
          and (folder / "portable_config/scripts/PotTrace.dll").is_file(), "Not a disposable fixture")
    check(not find_process(folder / "app/PotTrace.exe"), "Previous host still active")
    env = {k: v for k, v in os.environ.items() if not k.startswith("POTTRACE_")}
    env.update(LOCALAPPDATA=str(folder / "Local"))
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = subprocess.SW_HIDE
    players, jobs = [], []
    try:
        count = 4 if mode == "concealFour" else 2 if mode in ("concealBusy","concealCustom","concealLoad") else 1
        for _ in range(count):
            players.append(Player(folder, media, startup, env, mode == "idle"))
        player = players[0]
        duration = round(player.ipc("get_property", "duration") * 1000)
        check(duration == (40000 if count > 1 else 15000), "Unexpected fixture duration")
        print(f"duration_ms={duration}", flush=True)
        host = wait(lambda: find_process(folder / "app/PotTrace.exe"), "mpv statistics host", 12)
        check("mpv-" + marker in host.cmdline(), "Statistics channel mismatch")
        if mode.startswith("conceal"):
            conceal(folder, players, mode, host, startup, env, jobs)
        elif mode == "idle":
            time.sleep(11.5)
            check(player.ipc("get_property", "pause") and player.pos() == 0, "Idle movie advanced")
        else:
            if mode == "locked":
                wait(lambda: player.pos() >= 2300, "Before pause")
                player.pause(True)
                time.sleep(2)
                player.pause(False)
            wait(lambda: player.pos() >= duration - 220, "Final frames", 20)
            check(player.proc.wait(timeout=10) == 0, "mpv exit")
    finally:
        for job in jobs:
            if job.poll() is None:
                job.terminate()
            job.wait(timeout=4)
        for player in reversed(players):
            player.close()
        if mode.startswith("conceal") and find_process(folder / "app/PotTrace.exe"):
            subprocess.run([folder / "app/PotTrace.exe", "--exit"], cwd=folder,
                           startupinfo=startup, env=env, timeout=8, check=True)


if __name__ == "__main__":
    play(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
