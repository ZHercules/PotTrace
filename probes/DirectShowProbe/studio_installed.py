"""Use the normal Studio bridge in isolated installations, without filter injection."""
import argparse
import json
import mmap
import os
import statistics
import struct
import time

from studio_lifetime import Lifetime, session
from studio_reserve import STATUS, current_reserve, uptime
from pot_rate import live_verified, rate_hint, speed_steps
from studio_motion import wait, check, psutil


def opening_drawn(samples, views, drawn, bits):
    # The harness is opt-in and can be absent on older binaries. A stale
    # result from a prior segment cannot satisfy this check.
    return (sum(row["sessions"] for row in samples) == 1 and views >= 16
            and drawn == 1 and bits == 0xffff)


def recovered(samples, fps):
    # Constant visible subject only. After a 200 ms transition, require
    # continued pre-rendered output, including individual 100 ms buckets.
    steady = samples[2:]
    views = sum(row["views"] for row in steady)
    return (len(steady) == 13 and views >= fps*1.2
            and sum(row["applied"] for row in steady) >= views-2
            and all(row["views"] >= fps*.05 and row["applied"] >= row["views"]-2
                    and not (row["sessions"] or row["pressure"] or row["conflict"])
                    for row in steady))


class Installed(Lifetime):
    def check_speed(self, target):
        from shortcut_player import send

        def change(start, end):
            for command in speed_steps(start, end):
                self.owns(self.video)
                send(self.video, 0x111, command)
                time.sleep(.025)
            time.sleep(1.5)

        def snapshot():
            return (time.monotonic()*1000, self.position(), self.word(48), self.word(52),
                    struct.unpack_from("<i", self.feed, 5*4)[0],
                    struct.unpack_from("<i", self.counter, 2*4)[0])

        change(1, target)
        try:
            before = snapshot()
            time.sleep(4)
            elapsed, media, views, rendered, submitted, draws = (
                end-start for end, start in zip(snapshot(), before))
            print("live", json.dumps(dict(target=target, rate=round(media/elapsed, 3), views=views,
                  rendered=rendered, submitted=submitted, draws=draws)), flush=True)
            if not live_verified(target, media, elapsed, views, rendered, submitted, draws):
                self.errors.append(f"Failed to verify live rendering at {target}x")
        finally:
            change(target, 1)
        if not self.report(4):
            self.errors.append("No verified reserve after restoring normal speed")

    def seek_report(self, target):
        from shortcut_player import send
        self.owns(self.video)
        sync = struct.unpack_from("<16i", self.sync)
        draws = struct.unpack_from("<17i", self.counter)
        counts = struct.unpack_from("<3i", self.mem, 48)
        begin = time.monotonic()
        send(self.video, 0x400, 0x5005, target)
        samples = []
        for i in range(15):
            time.sleep(max(0, begin+(i+1)*.1-time.monotonic()))
            state = struct.unpack_from("<16i", self.sync)
            shown = struct.unpack_from("<17i", self.counter)
            final = struct.unpack_from("<3i", self.mem, 48)
            d = [a-b for a,b in zip(shown,draws)]
            delta = [a-b for a,b in zip(state,sync)]
            samples.append(dict(ms=round((time.monotonic()-begin)*1000),
                views=final[0]-counts[0], effects=final[1]-counts[1], late=final[2]-counts[2],
                jobs=delta[0], sessions=delta[10], clockChanged=delta[12], afterLive=delta[14],
                early=delta[7], empty=delta[6], unchanged=delta[9], applied=d[2],
                matched=d[16], conflict=d[15], mismatch=d[5], invalidClock=d[4], failed=d[12],
                pressure=d[9], expired=d[11], reset=delta[11], controls=delta[13], evicted=delta[4]))
            counts, sync, draws = final, state, shown
        for sample in samples:
            print("seekMs", target, json.dumps(sample))
        init, ready, first, pre, lead, views, present, pending, drawn, elapsed = struct.unpack_from("<10i", self.startup_stats)
        bits = struct.unpack_from("<I", self.startup_stats, 60)[0]
        print("seekFirst", target, json.dumps(dict(initMs=init, readyMs=ready, readySample=first,
              beforeRun=bool(pre), leadMs=None if lead == -999 else lead, firstPresentMs=present, pendingRun=pending,
              firstDrawSample=drawn, firstDrawMs=elapsed, segmentViewsBeforeDraw=(bits & -bits).bit_length()-1 if bits else None,
              readyLeads=[None if v == -999 else v for v in struct.unpack_from("<5i", self.startup_stats, 40)[:views]],
              draws=f"{bits:016b}"[::-1][:views])))
        self.check_seek(target, samples, views, drawn, bits)
        print("seekTotal", target, json.dumps({k: sum(s[k] for s in samples) for k in samples[0] if k!="ms"}), flush=True)

    def check_seek(self, target, samples, views, drawn, bits):
        # The steady-state reports bracket seek_report(), so neither
        # includes conflicts while the old segment is being withdrawn.
        conflicts = sum(row["conflict"] for row in samples)
        if self.no_conflicts and conflicts:
            self.errors.append(f"{conflicts} ambiguous matches during seek to {target} ms")
        if self.verify_first and not opening_drawn(samples, views, drawn, bits):
            self.errors.append(f"missing pre-rendered output in the first 16 views after seek to {target} ms")
        if getattr(self, "verify_recovery", False) and not recovered(samples, self.fps):
            self.errors.append(f"unstable pre-rendered output after seek to {target} ms")

    def player_options(self):
        return ["--mute=yes", "--idle=yes", "--force-window=yes"]

    def report(self, seconds):
        owners = [self.player, self.panel, *self.panel.children(recursive=True)]
        def usage():
            cpu = private = 0
            for process in owners:
                try:
                    with process.oneshot():
                        t = process.cpu_times()
                        cpu += t.user + t.system
                        private += process.memory_info().private
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    return None, None
            return cpu, private
        initial, private = usage()
        peak = private or 0
        draws = struct.unpack_from("<17i", self.counter)
        if not self.mpv:
            sync = struct.unpack_from("<128i", self.sync)
        start = self.position()
        begin = time.monotonic()
        values = []
        counters = self.word(48), self.word(52), self.word(56)
        samples = set()
        av = []
        next_av = begin
        next_usage = begin + .25
        drops = self.ipc("get_property", "frame-drop-count") if self.mpv else 0
        audio = self.mpv and any(t["type"] == "audio" for t in self.ipc("get_property", "track-list"))
        while time.monotonic()-begin < seconds:
            snapshot = current_reserve(self.mem, STATUS, self.number(32), uptime())
            if snapshot and snapshot[1] == 2 and snapshot[0] not in samples:
                tick, _, duration, ready, horizon = snapshot
                values.append((duration, ready, horizon))
                samples.add(tick)
            if audio and time.monotonic() > next_av:
                offset = self.ipc("get_property", "avsync")
                if offset is not None:
                    av.append(abs(offset)*1000)
                next_av = time.monotonic()+.08
            if time.monotonic() >= next_usage:
                peak = max(peak, usage()[1] or 0)
                next_usage = time.monotonic()+.25
            time.sleep(.004)
        result = [a-b for a,b in zip((self.word(48), self.word(52), self.word(56)), counters)]
        elapsed = time.monotonic()-begin
        media_ms = self.position()-start
        hint = None if self.mpv else rate_hint(media_ms, elapsed*1000, result[0], self.fps)
        added = [a-b for a,b in zip(struct.unpack_from("<17i", self.counter),draws)]
        cpu, private = usage()
        peak = max(peak, private or 0)
        conflicts = added[5 if self.mpv else 15]
        p10 = sorted(v[1] for v in values)[len(values)//10] if values else 0
        if self.no_conflicts and conflicts:
            self.errors.append(f"{conflicts} conflicting draws")
        if hint is not None:
            message = f"PotPlayer advanced at approximately {hint:.2f}x, verify 1x playback for the reserve test"
            print(message, flush=True)
            if self.min_ready or self.strict:
                self.errors.append(message)
        if p10 < self.min_ready:
            self.errors.append(f"P10 reserve {p10} below {self.min_ready} frames")
        print("resources", json.dumps(dict(
            cpuPct=round(100*(cpu-initial)/elapsed/(os.cpu_count() or 1),2)
                   if cpu is not None and initial is not None else None,
            peakPrivateMiB=round(peak/1048576,1) if peak else None,
            conflicts=conflicts, unmatched=added[4 if self.mpv else 5], p10Ready=p10)), flush=True)
        print("installed", json.dumps(dict(counts=result, samples=len(samples), mode=self.number(15800),
            rate=round(result[0]/elapsed,2), elapsedMs=round(elapsed*1000), mediaMs=media_ms,
            mediaRate=round(media_ms/(elapsed*1000), 3),
            applied=added[2], matched=added[2]+added[6] if self.mpv else added[16],
            median=[statistics.median(col) for col in zip(*values)], maxReady=max((v[1] for v in values), default=0),
            draw=struct.unpack_from("<17i", self.counter),
            dropped=self.ipc("get_property", "frame-drop-count")-drops if self.mpv else None,
            avP95=sorted(av)[int(.95*len(av))] if av else None)), flush=True)
        if not self.mpv:
            diff = [a-b for a,b in zip(struct.unpack_from("<128i", self.sync),sync)]
            print("feed", struct.unpack_from("<16i", self.feed))
            hist = [i for i,k in enumerate(diff[16:]) for _ in range(k)]
            if hist:
                print("clock",len(hist),"meanSignedMs",round(diff[15]/len(hist),2),
                      "p95Ms",hist[int(.95*len(hist))],"maxMs",hist[-1])
            if diff[0]:
                print("jobs",diff[0],"avgUs",round(diff[1]/diff[0]),"overPeriod",diff[3])
            print("queue", json.dumps(dict(evictedInWindow=diff[4], evictedOther=diff[5],
                  empty=diff[6], early=diff[7], late=diff[8], unchanged=diff[9],
                  sessions=diff[10], resets=diff[11], clockChanged=diff[12],
                  controlsChanged=diff[13], afterLive=diff[14])), flush=True)
        return bool(values and statistics.median(v[1] for v in values)>0 and added[2]>0)

    def run(self, seconds, seek, strict, min_ready=0, no_conflicts=False):
        self.strict = strict
        self.min_ready, self.no_conflicts = min_ready, no_conflicts
        self.errors = []
        if not self.mpv:
            key = self.env["POTTRACE_DRAW_COUNTERS"]
            self.feed = mmap.mmap(-1, 64, tagname="Local\\PotTrace.StudioFeed." + key)
            self.sync = mmap.mmap(-1, 512, tagname="Local\\PotTrace.StudioSync." + key)
            self.startup_stats = mmap.mmap(-1, 64, tagname="Local\\PotTrace.StudioStart." + key)
        self.open_controls()
        if self.mpv:
            chroma=self.ipc("get_property","cscale")
            filters=self.ipc("get_property","vf")
        option = self.panel_control("Prerender")
        prior = option.get_toggle_state()
        try:
            if not prior:
                option.toggle()
            self.precise.toggle()
            time.sleep(.25)
            wait(self.effect.is_enabled, "Prepare", 12)
            if self.kind == "body":
                self.panel_control("BodyGroup").expand()
                self.panel_control("Waist").iface_range_value.SetValue(85)
            else:
                self.panel_control("Slim").iface_range_value.SetValue(80)
            self.effect.invoke()
            try:
                self.wait_for_mode(self.face, True)
            except Exception:
                if not self.mpv:
                    print("feed", struct.unpack_from("<16i", self.feed), struct.unpack_from("<17i", self.counter))
                    print("binding", struct.unpack_from("<4i", self.signal), self.feedback.window_text())
                    reason = self.ui.child_window(auto_id="RetryReason")
                    if reason.exists(timeout=.25):
                        print("retry", reason.window_text())
                raise
            extended = mmap.mmap(-1, STATUS+32, tagname=self.face, access=mmap.ACCESS_READ)
            self.mem.close()
            self.mem = extended
            time.sleep(1.3)
            self.token = self.channel()[1]
            if self.mpv:
                for prop in ("video-params", "video-dec-params", "hwdec-current", "container-fps", "cscale", "vf"):
                    print(prop, self.ipc("get_property", prop), flush=True)
            else:
                print("modules", [m.path.split("\\")[-1] for m in self.player.memory_maps()
                                  if m.path.lower().endswith((".ax", ".addon64"))])
            verified = self.report(seconds)
            if getattr(self, "verify_speed", None) and verified and not self.errors:
                self.check_speed(self.verify_speed)
            if seek:
                if self.mpv:
                    self.ipc("seek", 1, "absolute+exact")
                else:
                    for target in getattr(self,"seek_targets",[1000]):
                        self.seek_report(target)
                if self.mpv:
                    time.sleep(1.5)
                after = self.report(3)
            self.effect.invoke()
            wait(lambda: not self.channel()[1] and not self.original_control.is_enabled(), "Withdraw")
            last = struct.unpack_from("<i", self.counter, 8)[0]
            time.sleep(.75)
            if self.mpv and strict:
                wait(lambda: self.ipc("get_property","vf")==filters and self.ipc("get_property","cscale")==chroma,
                     "mpv filter or scaling not restored", 3)
            check(struct.unpack_from("<i", self.counter, 8)[0] == last, "Repainted after off")
            print("off", last, flush=True)
            check(not self.errors, ", ".join(self.errors))
            if strict:
                check(verified, "No verified reserve or display")
                check(not seek or after, "No reserve confirmation after seek")
        finally:
            if option.get_toggle_state() != prior:
                option.toggle()


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("player", choices=["pp", "mpv"])
    p.add_argument("--seconds", type=int, default=6)
    p.add_argument("--fps", type=int, default=60)
    p.add_argument("--kind", choices=["face", "body"], default="body")
    p.add_argument("--movie")
    p.add_argument("--seek", action="store_true")
    p.add_argument("--verify-speed", type=float, choices=[.5, .9, 1.1, 1.5, 2],
                   help="check live PotPlayer output at this speed and pre-render recovery at 1x")
    p.add_argument("--seek-targets", type=int, nargs="+", help="PotPlayer seek positions in ms")
    p.add_argument("--verify-recovery", action="store_true",
                   help="require stable PotPlayer effects from 200 ms on a continuously visible subject")
    p.add_argument("--verify-first", action="store_true",
                   help="require actual draws from the first sample through 16 views on a visible PotPlayer subject")
    p.add_argument("--strict", action="store_true")
    p.add_argument("--no-conflicts", action="store_true", help="fail on an ambiguous pre-render draw")
    p.add_argument("--min-ready", type=int, default=0, help="minimum P10 completed frames per interval")
    args = p.parse_args()
    if args.verify_speed and (args.player != "pp" or not args.strict):
        p.error("Speed verification requires an isolated PotPlayer --strict test")
    if (args.verify_recovery or args.verify_first) and (args.player != "pp" or not (args.seek or args.seek_targets)):
        p.error("Recovery needs a PotPlayer seek test")
    if args.seek_targets and (args.player!="pp" or min(args.seek_targets)<0 or max(args.seek_targets)>60000):
        p.error("Expected PotPlayer positions in 0..60000 ms")
    probe = session(Installed, args.player, args.movie or f"keys_{args.kind}{args.fps}.mp4", False, args.fps)
    probe.kind = args.kind
    probe.verify_speed = args.verify_speed
    probe.verify_recovery = args.verify_recovery
    probe.verify_first = args.verify_first
    if args.seek_targets:
        probe.seek_targets = args.seek_targets
        args.seek = True
    try:
        probe.run(args.seconds, args.seek, args.strict, args.min_ready, args.no_conflicts)
    finally:
        probe.close()
        probe.counter.close()
        if not probe.mpv:
            probe.feed.close()
            probe.sync.close()
            probe.startup_stats.close()
