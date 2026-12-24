"""Measure only the isolated Studio fixtures. Never reads a user's media or player configuration."""
import argparse
import studio_continuity as continuity
from concurrent.futures import ThreadPoolExecutor
import ctypes
import json
import mmap
import os
import site
import statistics
import struct
import tempfile
import subprocess
import sys
import time
import uuid
from pathlib import Path
from studio_motion import ROOT, Recovery, check, compare, getshot, gui, measure, wait

STATUS = 16456 + 384 * 384 * 7 + 4 * 468 * 8 + 16 + 616 + 8 + 32 + 160
uptime = ctypes.windll.kernel32.GetTickCount64
uptime.restype = ctypes.c_ulonglong


def current_reserve(view, offset, command, now):
    cmd, tick, mode, ready, count, look = struct.unpack_from("<qqiiii", view, offset)
    if (cmd > 0 and cmd == command and tick > 0 and 0 <= now - tick < 150
            and struct.unpack_from("<q", view, offset + 8)[0] == tick):
        return tick, mode, ready, count, look
    return None


class Probe(Recovery):
    def rendered(self):
        return super().rendered() or (self.kind == "body" and self.word(40) == 2
                                      and self.word(84) == self.word(128) > 0)

    def player_options(self):
        options = ["--mute=yes", "--hwdec=no", "--idle=no", "--cscale=bilinear"]
        if self.filter:
            directory = ROOT / "out/prerender"
            runtime = ROOT / "out/prerender-pp/r70"
            check((directory / "PotTrace.Render.dll").is_file() and (runtime / "VSScript.dll").is_file(),
                  "Missing portable filter")
            sys.path.insert(0, str(ROOT / "native/PotTrace.Beauty"))
            try:
                from StudioFrames import mpv_plan
            finally:
                sys.path.pop(0)
            ahead, buffered = mpv_plan(self.fps)
            check(ahead > 0, "Unsupported test cadence")
            self.env.update(PATH=str(runtime) + ";" + self.env["PATH"], POTTRACE_PRERENDER_AHEAD=str(ahead),
                            POTTRACE_PRERENDER_BUFFER=str(buffered),
                            POTTRACE_VERIFIED_SDR_FIXTURE="1")
            script = (directory / "StudioFrames.py").relative_to(self.exe.parent.parent).as_posix()
            options.append("--vf=vapoursynth=../" + script + f":buffered-frames={buffered}:concurrent-frames=1")
        return options

    def collect(self):
        with mmap.mmap(-1, STATUS + 32, tagname=self.face, access=mmap.ACCESS_READ) as view:
            snapshot = current_reserve(view, STATUS, self.number(32), uptime())
            if snapshot and struct.unpack_from("<q", view, 15800)[0] == 1:
                self.snapshots[snapshot[0]] = snapshot[1:]
        self.offsets.append(self.ipc("get_property", "avsync") * 1000)
        # PDH initialization can take longer than the entire simulated
        # stall. Trigger after measurement has started, between callbacks.
        if len(self.offsets) == 13 and self.interruption:
            metrics, delay = self.interruption
            self.interruption = None
            struct.pack_into("<i", metrics, 29*4, delay)

    def word(self, offset):
        if offset == 48 and self.monitor and time.monotonic() - self.last_sample > .08:
            self.last_sample = time.monotonic()
            self.collect()
        return super().word(offset)

    def withdraw(self, visual):
        # The producer can already have delivered several frames. Observe
        # the actual video draw, not just the heartbeat or the panel label.
        self.owns(self.panel_hwnd)
        check(self.number(32) > 0, "Expected a live command before withdrawal")
        revision = self.word(128)

        def observe():
            deadline = time.perf_counter() + 3
            while self.number(32) and time.perf_counter() < deadline:
                time.sleep(.001)
            cleared = time.perf_counter()
            check(not self.number(32), "Command was not cleared")
            draws = struct.unpack_from("<9i", self.counter)[2]
            shots = []
            while self.channel()[1] and time.perf_counter() < deadline:
                if visual:
                    shot = getshot(self, self.kind, precise_marker=True)
                    if shot:
                        shots.append((*shot, time.perf_counter() - cleared))
                time.sleep(.002)
            return cleared, shots, draws

        # UI Automation can return only after the command has propagated.
        # Observe the shared command and display on an independent thread.
        with ThreadPoolExecutor(max_workers=1) as pool:
            observation = pool.submit(observe)
            self.effect.invoke()
            wait(lambda: not self.channel()[1] and not self.original_control.is_enabled(), "Unbind", 3)
            unbound = time.perf_counter()
            cleared, self.transition, draws = observation.result()
        receipt = struct.unpack_from("<i", self.mem, 84)[0]
        first = struct.unpack_from("<9i", self.counter)
        start = self.position()
        self.off = []
        changes = []
        previous = None
        until = time.monotonic() + .6
        while time.monotonic() < until:
            status = (bool(self.channel()[1]), self.number(32) >> 36, self.word(84))
            if status != previous:
                changes.append((round(1000*(time.perf_counter()-unbound), 1), *status))
                previous = status
            if visual:
                shot = getshot(self, self.kind, precise_marker=True)
                if shot:
                    self.off.append((*shot, time.perf_counter() - unbound))
            time.sleep(.015)
        last = struct.unpack_from("<9i", self.counter)
        elapsed = self.position() - start
        enabled = self.original_control.is_enabled()
        print("withdraw", json.dumps(dict(mediaMs=elapsed, addedDraws=last[2]-first[2],
                      afterClearDraws=last[2]-draws, revision=revision, receipt=receipt,
                      bindingRevisionReceipt=changes, controlEnabled=enabled,
                      clearToUiMs=round(1000*(unbound-cleared), 2))))
        check(receipt == -revision, "No original presentation confirmation")
        check(not enabled and changes and all(not bound and cmd == 0 and ack == -revision
              for _, bound, cmd, ack in changes), "Effect reactivated without a new request")
        check(elapsed > 300 and last[2] == first[2] == draws, "Stale effect or stalled playback after switch")
        self.release()
        self.effect.invoke()
        self.wait_for_mode(self.face, True)
        wait(lambda: struct.unpack_from("<9i", self.counter)[3] > last[3] + 3, "Fresh final draw", 5)

    def sample(self, seconds, visual):
        self.snapshots = {}
        self.offsets = []
        self.last_sample = 0
        decode_before = self.ipc("get_property", "decoder-frame-drop-count")
        self.monitor = True
        try:
            report, shots = measure(self, self.kind, seconds, visual, precise_marker=True)
        finally:
            self.monitor = False
        report["decoderDrops"] = self.ipc("get_property", "decoder-frame-drop-count") - decode_before
        if self.snapshots:
            rows = list(self.snapshots.values())
            report.update(samples=len(rows), median=list(map(statistics.median, zip(*rows))),
                          peak=list(map(max, zip(*rows))))
        else:
            report["samples"] = 0
        if self.offsets:
            report.update(avMedianMs=round(statistics.median(self.offsets), 2),
                          avP95Ms=round(sorted(map(abs, self.offsets))[int(.95*len(self.offsets))], 2))
        return report, shots


def run(args):
    base = (ROOT / "out/motion/players/mpv.txt").read_text(encoding="utf-8-sig").strip()
    base = Path(base).resolve(strict=True)
    source = base / f"keys_{args.effect}{args.fps}.mp4"
    movie = base / ("keys_audio_" + source.name)
    import re
    check(base.parent == (ROOT / "out").resolve() and re.fullmatch("pp-private-[a-f0-9]{32}", base.name)
          and (base / "app/mpv.id").is_file() and source.resolve(strict=True).parent == base and movie.resolve().parent == base,
          "Expected isolated local fixture")
    if args.lossless:
        movie = base / ("keys_lossless_" + source.name)
        check(movie.resolve().parent == base, "Expected isolated lossless fixture")
    if not movie.exists():
        site.addsitedir(str(ROOT / ".tools/python"))
        import imageio_ffmpeg
        with tempfile.TemporaryDirectory(dir=base) as temp:
            inputs = ["-i", source]
            if args.lossless:
                from studio_motion import fixture
                cycle = Path(temp) / "cycle.mp4"
                fixture(ROOT / ".tools/beauty-runtime", cycle, args.effect=="body",
                        args.fps, lossless_cycle=True)
                inputs = ["-stream_loop", "5", "-i", cycle]
            out = Path(temp) / "result.mp4"
            subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), "-n", "-v", "error", *inputs,
                            "-f", "lavfi", "-i", "sine=frequency=480:sample_rate=48000",
                            "-af", "volume=-60dB", "-c:v", "copy", "-c:a", "aac", "-shortest", out],
                           timeout=90, check=True)
            out.rename(movie)
    s = Probe(base, movie, "default")
    key = uuid.uuid4().hex
    s.counter = mmap.mmap(-1, 17 * 4, tagname="Local\\PotTrace.Draw." + key)
    metrics = mmap.mmap(-1, (30 + 81) * 4, tagname="Local\\PotTrace.RenderMetrics." + key)
    names = ("pull staged not_started working rejected staging_error busy_writer busy_job "
             "prepare wait missing finish patch stale bypass jobs copy_us model_us draw_us job_us "
             "over_8ms over_12ms over_20ms over_40ms peak_us zero_lead low_lead normal_lead stalls").split()
    s.env["POTTRACE_DRAW_COUNTERS"] = key
    trace = continuity.connect(s.env, args.effect == "body") if args.continuity else None
    s.monitor = False
    s.fps = args.fps
    s.filter = args.filter
    s.kind = args.effect
    try:
        s.open_panel()
        s.owns(s.panel_hwnd)
        gui.SetWindowPos(s.panel_hwnd, 0, 855, 30, 0, 0, 0x11)
        s.owns(s.video)
        gui.SetWindowPos(s.video, -1, 20, 30, 960, 600, 0x50)
        if s.kind == "body":
            s.panel_control("BodyGroup").expand()
        settings = dict(Slim=80, SmallFace=45) if s.kind == "face" else dict(Waist=85, ThinLeg=65, LegLength=65)
        for k in ("Smooth", "Lift", *settings):
            s.panel_control(k).iface_range_value.SetValue(0)
        option = s.panel_control("Prerender")
        prior = option.get_toggle_state()
        if bool(prior) != args.filter:
            option.toggle()
        try:
            print("audio", s.ipc("get_property", "current-ao"), "filter", s.ipc("get_property", "vf"), flush=True)
            for k, value in settings.items():
                s.panel_control(k).iface_range_value.SetValue(value)
            time.sleep(1.6)
            print("startup", json.dumps(dict(zip(names, struct.unpack_from("<29i", metrics)))), flush=True)
            depth = struct.unpack_from("<81i", metrics, 30*4)
            s.interruption = (metrics, args.stall_ms) if args.stall_ms else None
            start = continuity.count(trace) if trace else 0
            report, shots = s.sample(args.seconds, args.visual)
            report["verifiedRepaints"] = report["delivery"][16]
            report["unmatched"] = dict(zip(("empty", "noPlane", "onePlane", "twoPlanes",
                                            "allPlanes", "evicted", "retirements"), report["delivery"][9:16]))
            if trace:
                if struct.unpack_from("<i", metrics, names.index("bypass") * 4)[0]:
                    print("fallback", json.dumps(dict(zip(names, struct.unpack_from("<29i", metrics)))), flush=True)
                    raise RuntimeError("Filter reverted to live rendering during continuity test")
                observations = continuity.read(trace, start)
                summary = continuity.summarize(observations)
                print("continuity", json.dumps(summary), flush=True)
                print("observations", json.dumps(observations), flush=True)
            histogram = [b-a for a,b in zip(depth, struct.unpack_from("<81i", metrics, 30*4))]
            if sum(histogram):
                from itertools import accumulate
                report["readyFrames"] = [next(i for i,n in enumerate(accumulate(histogram))
                                              if 100*n >= p*sum(histogram)) for p in (5,50,95)]
                report["outputSamples"] = sum(histogram)
                report["minimumReady"] = next(i for i,n in enumerate(histogram) if n)
            report.update(stallMs=args.stall_ms, lossless=args.lossless)
            totals = dict(zip(names, struct.unpack_from("<29i", metrics)))
            print("totals", json.dumps(totals), flush=True)
            report.update(effect=s.kind, fps=args.fps, filtered=s.filter)
            print("measured", json.dumps(report), flush=True)
            if args.stall_ms == 400:
                # A stall longer than the warm reserve must actually test
                # recovery on this same command, not just a new clip.
                command = s.number(32)
                before = struct.unpack_from("<4i", s.counter)[3]
                time.sleep(.6)
                after = struct.unpack_from("<4i", s.counter)[3]
                check(totals["stalls"] == 1 and totals["bypass"] > 0, "No forced overload")
                check(command and s.number(32) == command and after-before >= args.fps*.4,
                      "Same command did not recover verified pre-rendered draws")
                print("recovered", json.dumps(dict(draws=after-before, bypass=totals["bypass"])))
            disabled = []
            if args.withdraw:
                for cycle in range(args.cycles):
                    if cycle:
                        time.sleep(.5)
                    s.withdraw(args.visual)
                    disabled.append((s.transition, s.off))
            for k in settings:
                s.panel_control(k).iface_range_value.SetValue(0)
            time.sleep(.65)
            reference, plain = s.sample(7 if args.visual else 3, args.visual)
            print("neutral", json.dumps(reference), flush=True)
            if args.visual:
                comparison = compare(shots, plain)
                print("comparison", json.dumps(comparison), flush=True)
                check("error" not in comparison, comparison.get("error"))
                if args.withdraw:
                    from PIL import ImageChops, ImageStat
                    originals = {row[:4]: row[4] for row in plain}
                    control = [ImageStat.Stat(ImageChops.difference(f, originals[a,b,w,h])).mean[0]
                               for a,b,w,h,f,t in plain]
                    print("control", json.dumps(dict(peak=round(max(control),3),
                                                     changed=sum(v>.5 for v in control))))
                    residual = False
                    for transition, samples in disabled:
                        prior = [(t, ImageStat.Stat(ImageChops.difference(f, originals[a,b,w,h])).mean[0])
                                 for a,b,w,h,f,t in transition if (a,b,w,h) in originals]
                        print("transition", json.dumps(dict(samples=len(prior),
                            lastChangedMs=max((round(t*1000,1) for t,v in prior if v>.5), default=None),
                            firstPlainMs=next((round(t*1000,1) for t,v in prior if v<=.5), None))))
                        diffs = [(t, ImageStat.Stat(ImageChops.difference(f, originals[a,b,w,h])).mean[0])
                                 for a,b,w,h,f,t in samples if (a,b,w,h) in originals]
                        check(len(diffs) >= 8, "Not enough screen samples after unbinding")
                        changed = [round(t*1000,1) for t,v in diffs if v > .5]
                        print("restored", json.dumps(dict(
                            samples=len(diffs), peak=round(max(v for _,v in diffs),3), changed=len(changed),
                            firstSampleMs=round(diffs[0][0]*1000,1),
                            firstPlainMs=next((round(t*1000,1) for t,v in diffs if v <= .5),None),
                            residualMs=changed)), flush=True)
                        residual |= bool(changed)
                    check(not residual, "Adjusted screen after unbinding")
            check(not reference["samples"], "Old command retained a live reserve")
            if args.filter:
                if trace:
                    check(continuity.verified(summary), "Missing alignment, controls or joint motion analysis")
                    check(continuity.delivered(summary, report), "Effect delivery gap on the controlled pan")
                    if args.visual:
                        check(not comparison["dips"] and not comparison["pulses"],
                              "A visible sample lost its effect during the controlled pan")
                check(report["samples"] > 1, "No active decoded-frame filter")
                check(report["delivery"][3] > 0, "No verified final draw")
                check(reference["delivery"][2] == 0, "Effect drawn after reset")
                if args.stall_ms and args.stall_ms != 400:
                    check(s.interruption is None and totals["stalls"] == 1, "Missing test worker interruption")
                    check(report["delivery"][8] == 0, "Lost delivery while the producer was interrupted")
                if args.stall_ms != 400:
                    check(not totals["bypass"], "Live fallback during pre-render verification")
                check(not report["drops"] and not report["decoderDrops"], "Frame drops during measurement")
        finally:
            if option.get_toggle_state() != prior:
                option.toggle()
    finally:
        s.close()
        s.counter.close()
        metrics.close()
        if trace:
            trace.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("effect", choices=["face", "body"])
    parser.add_argument("--fps", type=int, choices=[30, 60, 120], default=30)
    parser.add_argument("--filter", action="store_true")
    parser.add_argument("--withdraw", action="store_true")
    parser.add_argument("--visual", action="store_true")
    parser.add_argument("--continuity", action="store_true")
    parser.add_argument("--lossless", action="store_true")
    parser.add_argument("--stall-ms", type=int, choices=(50,100,150,200,400), default=0)
    parser.add_argument("--cycles", type=int, choices=range(1,5), default=1)
    parser.add_argument("--seconds", type=int, choices=range(3, 9), default=5)
    args = parser.parse_args()
    if args.continuity and not (args.filter and args.lossless):
        parser.error("--continuity requires --filter --lossless and a diagnostic build")
    if args.stall_ms and not args.filter:
        parser.error("--stall-ms requires --filter")
    if args.stall_ms == 400 and args.continuity:
        parser.error("Forced fallback and uninterrupted continuity are separate tests")
    if args.withdraw and not args.filter:
        parser.error("--withdraw requires --filter")
    if args.cycles > 1 and (not args.withdraw or args.fps != 30):
        parser.error("Repeated withdrawals require --withdraw at 30 fps")
    run(args)
