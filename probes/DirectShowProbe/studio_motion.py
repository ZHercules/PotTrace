"""Read aggregate Studio measurements in a disposable shortcut_player fixture.
The optional visual comparison samples the visible test window in memory.
It saves no images and synthesizes no keyboard input.
"""

import argparse
import ctypes
import json
import site
import statistics as st
import subprocess
import time
from collections import Counter
from pathlib import Path

ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
# The fixture loads the local Python dependencies before importing pywin32.
from shortcut_player import ROOT, check, psutil
from studio_recovery import Recovery, gui, wait

import win32con
import win32pdh as pdh
import win32ui
from PIL import Image, ImageChops, ImageStat


def fixture(source, dest, body, fps, *, lossless_cycle=False):
    site.addsitedir(str(ROOT / ".tools/python"))
    import imageio_ffmpeg

    src = source / ("pose.jpg" if body else "astronaut.png")
    if dest.exists():
        raise FileExistsError("Choose a fresh fixture or omit --prepare")
    # Shift an integer number of columns. A green square follows the exact independent displacement.
    graph = "scale=-2:1040,crop=1400:820:80:220" if body else "crop=384:216:32:12,scale=1600:900"
    graph += f",drawbox=x=26:y=42:w=42:h=42:color=0x00FF00:t=fill[s];color=c=0x302530:s=1920x1080:r={fps}[back];[back][s]overlay=x='(W-w)/2+if(lt(mod(t,6),1),0,if(lt(mod(t,6),5),144*sin(PI*(mod(t,6)-1)),0))':y=(H-h)/2,format=yuv420p"
    subprocess.run(
        [
            imageio_ffmpeg.get_ffmpeg_exe(),
            "-n",
            "-v",
            "error",
            "-loop",
            "1",
            "-framerate",
            str(fps),
            "-i",
            str(src),
            "-filter_complex",
            graph,
            "-t",
            "6" if lossless_cycle else ("82" if fps <= 30 else "32"),
            "-threads",
            "4",
            "-preset",
            "veryfast",
            "-crf",
            "0" if lossless_cycle else "12",
            "-g",
            str(fps * 2),
            "-pix_fmt",
            "yuv420p",
            "-an",
            str(dest),
        ],
        check=True,
    )


class Graphics:
    def __init__(self, procs):
        self.q = pdh.OpenQuery()
        self.cnt = []
        for obj, cs in (
            ("GPU Engine", ["Utilization Percentage"]),
            ("GPU Process Memory", ["Dedicated Usage", "Shared Usage"]),
        ):
            _, names = pdh.EnumObjectItems(None, None, obj, pdh.PERF_DETAIL_WIZARD)
            for n in names:
                if any(n.startswith("pid_%d_" % pid) for pid in procs):
                    for co in cs:
                        h = pdh.AddCounter(
                            self.q, pdh.MakeCounterPath((None, obj, n, None, -1, co))
                        )
                        self.cnt.append((h, co, n.split("_", 2)[2]))
        if self.cnt:
            pdh.CollectQueryData(self.q)

    def get(self):
        if not self.cnt:
            return {}
        pdh.CollectQueryData(self.q)
        data = {}
        for item, name, key in self.cnt:
            try:
                value = pdh.GetFormattedCounterValue(item, pdh.PDH_FMT_DOUBLE)[1]
            except Exception:
                continue
            tag = key if name == "Utilization Percentage" else name
            data[tag] = data.get(tag, 0) + value

        def engine(label=""):
            return max(
                [v for k, v in data.items() if "engtype_" in k and label.lower() in k.lower()]
                or [0]
            )

        return dict(
            gpu=engine(),
            gpu3d=engine("3D"),
            decode=engine("VideoDecode"),
            dedicated=data.get("Dedicated Usage", 0),
            shared=data.get("Shared Usage", 0),
        )

    def close(self):
        pdh.CloseQuery(self.q)


def sample(processes):
    rows = {}
    for label, proc in processes.items():
        with proc.oneshot():
            t = proc.cpu_times()
            m = proc.memory_info()
            io = proc.io_counters()
            rows[label] = dict(
                sec=t.user + t.system,
                ws=m.rss,
                private=m.private,
                highws=m.peak_wset,
                write=io.write_bytes,
                read=io.read_bytes,
                handles=proc.num_handles(),
                threads=proc.num_threads(),
            )
    return rows


def pct(seq, q=0.95):
    return sorted(seq)[int((len(seq) - 1) * q)] if seq else None


def client_frame(s):
    s.owns(s.video)
    x, y = gui.ClientToScreen(s.video, (0, 0))
    _, _, w, h = gui.GetClientRect(s.video)
    # Read only the owned test player's client rectangle, no persistent images.
    if not all(
        gui.GetAncestor(gui.WindowFromPoint((x + xx, y + yy)), 2) == s.video
        for xx in (w // 8, w // 2, w - w // 8)
        for yy in (h // 6, h // 2, h - h // 6)
    ):
        return None
    handle = gui.GetDC(0)
    src = win32ui.CreateDCFromHandle(handle)
    dst = src.CreateCompatibleDC()
    bitmap = win32ui.CreateBitmap()
    bitmap.CreateCompatibleBitmap(src, w, h)
    old = dst.SelectObject(bitmap)
    try:
        dst.BitBlt((0, 0), (w, h), src, (x, y), win32con.SRCCOPY)
        frame = Image.frombytes("RGB", (w, h), bitmap.GetBitmapBits(True), "raw", "BGRX")
    finally:
        dst.SelectObject(old)
        gui.DeleteObject(bitmap.GetHandle())
        dst.DeleteDC()
        gui.ReleaseDC(0, handle)
    return frame


def getshot(s, kind, *, precise_marker=False):
    frame = client_frame(s)
    if frame is not None:
        return marked_region(frame, kind, s.mpv, precise_marker=precise_marker)


def marker_left(green, mark, scale):
    # The 42-source-pixel marker moves by multiples of two source pixels.
    # A thresholded left edge can therefore alias neighbouring positions
    # when the fixture is displayed below half scale. Keep both partially
    # covered edge columns and measure only the middle rows of the marker.
    a, t, b, e = mark
    inset = (e - t) // 4
    stripe = green.crop((a - 2, t + inset, b + 2, e - inset))
    columns = stripe.resize((stripe.width, 1), Image.Resampling.BOX).tobytes()
    weights = [max(0, value - 24) for value in columns]
    mass = sum(weights)
    if not mass:
        return None
    center = a - 2 + sum((i + .5) * weight for i, weight in enumerate(weights)) / mass
    # The fixture's yuv420p overlay is aligned to two source pixels.
    # Snap there first so encoder noise cannot split one location in two.
    source_left = 2 * round((center / scale - 21) / 2)
    return round(source_left * scale, 4)


def marked_region(frame, kind, mpv, *, precise_marker=False):
    w, h = frame.size
    mask = frame.crop((0, 48, w // 3, h // 2))
    r, g, b = mask.split()
    green = ImageChops.subtract(g, ImageChops.lighter(r, b))
    mark = green.point([0] * 185 + [255] * 71).getbbox()
    if not mark:
        return None
    a, t, b, e = mark
    t += 48
    e += 48
    if b - a < 5 or b - a > 35 or e - t < 3 or e - t > 34:
        return None
    scale = w / 1920 if mpv else 0.25
    if precise_marker:
        a = marker_left(green, mark, scale)
        if a is None:
            return None
    px = round(a) + round((675 if kind == "body" else 775) * scale)
    py = t + round((340 if kind == "body" else 460) * scale)
    span = round((148 if kind == "body" else 250) * scale)
    return (a, t, w, h, frame.crop((px - span, py - span, px + span, py + span)).convert("L"))


def measure(s, kind, seconds, visual, *, precise_marker=False):
    procs = [s.player, s.stats, s.panel, psutil.Process(s.word(60))]
    g = Graphics([p.pid for p in procs])

    def take():
        rec = sample(dict(enumerate(procs)))
        return [sum(p[k] for p in rec.values()) for k in ("sec", "private", "read")]

    def counts():
        return [s.word(k) for k in (48, 52, 56, 108)]

    drops = s.ipc("get_property", "frame-drop-count") if s.mpv else 0
    pos = s.position()
    c0 = counts()
    counter = getattr(s, "counter", None)
    if counter is not None:
        delivery = list(memoryview(counter).cast("i"))
    start = time.monotonic()
    base = take()
    foot = []
    ticks = []
    stats = Counter()
    shots = []
    last = c0[0]
    lastTime = start
    lastStat = start
    lastShot = 0
    try:
        while (now := time.monotonic()) - start < seconds:
            if now - lastStat >= 0.5:
                foot.append([take()[1] / 1048576, g.get()])
                lastStat = now
            tx = s.word(48)
            if tx != last or (visual and now - lastShot > 0.05):
                stats[s.word(40), s.word(s.pose_offset)] += 1
                if tx == last + 1:
                    ticks.append((now - lastTime) * 1000)
                last = tx
                lastTime = now
                if visual and now - lastShot > 0.014:
                    shot = getshot(s, kind, precise_marker=precise_marker)
                    if shot:
                        shots.append((*shot, now - start))
                    lastShot = now
            time.sleep(0.002)
    finally:
        endCounts = counts()
        if counter is not None:
            delivered = [end - first for end, first in zip(memoryview(counter).cast("i"), delivery)]
        dur = time.monotonic() - start
        g.close()
    after = take()
    data = dict(
        seconds=round(dur, 3),
        cpu=round((after[0] - base[0]) * 100 / psutil.cpu_count() / dur, 3),
        private=round(st.mean(v[0] for v in foot), 1),
        privatePeak=round(max(v[0] for v in foot), 1),
        privateEnd=round(after[1] / 1048576, 1),
        readMB=round((after[2] - base[2]) / 1048576, 2),
        counts=[a - b for a, b in zip(endCounts, c0)],
        sampleIntervalP95ms=round(pct(ticks) or -1, 1),
        status={str(k): v for k, v in stats.items()},
    )
    for k in ("gpu", "decode", "dedicated", "shared"):
        vals = [v[1][k] for v in foot if k in v[1]]
        if vals:
            data[k] = round(st.mean(vals) / (1048576 if k in ("dedicated", "shared") else 1), 2)
    data["size"] = [s.word(k) for k in (68, 72)]
    data["mediaMs"] = s.position() - pos
    if counter is not None:
        data["delivery"] = delivered
    if s.mpv:
        data["drops"] = s.ipc("get_property", "frame-drop-count") - drops
    if visual:
        data["shots"] = len(shots)
        data["marks"] = Counter(stamp[0] for stamp in shots).most_common(5)
    return data, shots


def compare(shots, plain):
    # Only compare same observed marker positions, never extrapolate missing positions.
    grouped = {}
    for a, b, w, h, frame, t in plain:
        grouped.setdefault((a, b, w, h), frame)
    if not grouped:
        return dict(error="No matching reference")
    center = Counter(x[0] for x in plain).most_common(1)[0][0]
    visible = []
    baseline = []
    diffs = []
    for a, b, w, h, f, t in shots:
        org = grouped.get((a, b, w, h))
        if org is None:
            continue
        diff = ImageChops.difference(org, f)
        strength = ImageStat.Stat(diff).mean[0]
        if a == center:
            baseline.append(strength)
        diffs.append(diff)
        visible.append((t, a, strength))
    if not baseline:
        return dict(error="No still frame")
    ref = st.median(baseline)
    jumps = sum(
        1
        for i, (t, a, val) in enumerate(visible[1:-1], 1)
        if val < ref * 0.2
        and min(visible[i - 1][2], visible[i + 1][2]) > ref * 0.7
        and visible[i + 1][0] - visible[i - 1][0] < 0.15
    )
    if ref < 0.5:
        return dict(error="unmeasurable effect", ref=ref,
                    meanMoving=round(st.mean([v for _,a,v in visible if a!=center] or [0]),3),
                    changed=sum(v>.5 for _,_,v in visible), compared=len(visible))
    # Translation of the visible effect relative to the marker. The
    # nearest still residual map anchors this proxy for screen-space lag.
    refimg = diffs[
        min(
            (i for i, v in enumerate(visible) if v[1] == center),
            key=lambda i: abs(visible[i][2] - ref),
        )
    ]
    w, h = refimg.size
    costs = []
    for diff, (_, a, value) in zip(diffs, visible):
        if a == center or value < ref * 0.2:
            continue

        def cost(d):
            region = diff.crop((7 + d, 1, w - 7 + d, h - 1))
            return ImageStat.Stat(ImageChops.difference(region, target)).mean[0]

        target = refimg.crop((7, 1, w - 7, h - 1))
        scores = [cost(d) for d in range(-6, 7)]
        best = scores.index(min(scores))
        offset = float(best - 6)
        if 0 < best < 12:
            m, n, k = scores[best - 1 : best + 2]
            if m + k > 2 * n:
                offset += (m - k) * 0.5 / (m + k - 2 * n)
        costs.append(abs(offset))
    return dict(
        shiftP95=round(pct(costs), 3) if costs else None,
        alignedMoving=len(costs),
        registered=len(visible),
        varied=len(set(x[1] for x in visible)),
        meanStill=round(ref, 3),
        meanMoving=round(st.mean([x[2] for x in visible if x[1] != center] or [0]), 3),
        dips=sum(v[2] < ref * 0.2 for v in visible),
        pulses=jumps,
    )


def timing(s, seconds):
    """Sample only frame counters and the total displacement of completed maps.
    Quantiles are callback estimates, not measurements of physical scanout.
    """
    import mmap
    import struct

    winmm = ctypes.windll.winmm
    check(winmm.timeBeginPeriod(1) == 0, "Cannot time local callbacks")
    try:
        ticket = 16664 + 384 * 384 * 7 + 4 * 468 * 8 + 16 + 616 + 8 + 136
        with mmap.mmap(-1, ticket + 160, tagname=s.face, access=mmap.ACCESS_READ) as mem:
            def committed_view():
                offered, number, committed = struct.unpack_from("<3i", mem, ticket)
                if s.word(80) == 2 and offered == committed == s.word(64) == s.word(76):
                    return number
                return None
            rows = []
            width, height = s.word(68), s.word(72)
            check(48 <= width <= 384 and 48 <= height <= 384, "Unexpected grid")
            offset = 16664 + 384 * 384 * 3
            last = s.word(108)
            prev = s.word(48)
            now = time.perf_counter()
            view = begin = now
            start = [s.word(i) for i in (48, 52, 56, 108)]
            while now - begin < seconds:
                now = time.perf_counter()
                n = s.word(48)
                if prev != n:
                    view = now
                    prev = n
                done = s.word(108)
                if done != last:
                    check(
                        width == s.word(68) and height == s.word(72),
                        "Unexpected change in frame dimensions",
                    )
                    state = s.word(40)
                    power = None
                    if state == 1 and committed_view() == n:
                        img = Image.frombytes(
                            "RGBA", (width, height), mem[offset : offset + width * height * 4]
                        )
                        if n == s.word(48) and done == s.word(108) and committed_view() == n:
                            hist = img.histogram()
                            power = sum(
                                (hist[i] + hist[768 + i]) * abs(i - 128) for i in range(256)
                            )
                    rows.append((done, now, view, state, power, n))
                    last = done
                time.sleep(0.001)
            counters = [s.word(i) - b for b, i in zip(start, (48, 52, 56, 108))]
    finally:
        winmm.timeEndPeriod(1)
    consecutive = [(a, b) for a, b in zip(rows, rows[1:]) if b[0] == a[0] + 1 and b[5] == a[5] + 1]
    metrics = [row[4] for row in rows if row[4]]
    check(metrics, "No committed displacement maps")
    median = st.median(metrics)

    def q(arr):
        return [round(pct(arr, k), 3) for k in (0.05, 0.5, 0.95, 0.99)] if arr else []

    return dict(
        percentiles=[5, 50, 95, 99],
        counts=counters,
        size=[width, height],
        observed=len(rows),
        committedPairs=sum(bool(a[4] and b[4]) for a, b in consecutive),
        states=dict(Counter(row[3] for row in rows)),
        entry=q([(b[2] - a[2]) * 1000 for a, b in consecutive]),
        exit=q([(b[1] - a[1]) * 1000 for a, b in consecutive]),
        work=q([(r[1] - r[2]) * 1000 for r in rows]),
        strength=q([r[4] / median for r in rows if r[4]]),
        change=q([abs(b[4] - a[4]) / median for a, b in consecutive if a[4] and b[4]]),
    )


def verify_switch(s, kind, params):
    """Compare the same paused frame before, during and after applying an effect."""
    def sample():
        time.sleep(.85)
        # PotPlayer may drop its topmost state when paused. Keep the
        # verified fixture unobstructed without activating another window.
        s.owns(s.video)
        gui.SetWindowPos(s.video, -1, 0, 0, 0, 0, 0x53)
        return wait(lambda: getshot(s, kind), "Visible fixture marker", 4)

    def difference(other):
        check(base[:4] == other[:4], "Marker moved while paused")
        return round(ImageStat.Stat(ImageChops.difference(base[4], other[4])).mean[0], 3)

    time.sleep(.6)
    wait(lambda: getshot(s, kind), "Playing fixture marker", 4)
    s.pause(True)
    requested = s.position()
    base = sample()
    # The pause command can precede the last buffered position update.
    # Compare each picture at its actual sampling time, including "on".
    pos = s.position()
    for key, value in params.items():
        s.panel_control(key).iface_range_value.SetValue(value)
    on = sample()
    active = s.position()
    s.owns(s.panel_hwnd)
    s.effect.invoke()
    s.release()
    wait(lambda: not s.original_control.is_enabled() and not s.channel()[1], "Unbind on stop", 3)
    off = sample()
    stopped = s.position()
    print("switchPositionsMs", json.dumps([requested, pos, active, stopped]))
    check(max(pos, active, stopped)-min(pos, active, stopped) <= 45, "Playback moved during comparison")
    result = dict(enabled=difference(on), disabled=difference(off), bound=s.channel()[1])
    print("switch", json.dumps(result))
    check(result["enabled"] > .5, "No measurable effect")
    check(result["disabled"] < .5 and not result["bound"], "Original not restored")


def study(args):
    folder = args.folder.resolve(strict=True)
    kind = "body" if args.effect == "combined" else args.effect
    movie = folder / f"keys_{kind}{args.fps}.mp4"
    if args.prepare:
        import re

        check(
            folder.parent == (ROOT / "out").resolve()
            and re.fullmatch("pp-private-[0-9a-f]{32}", folder.name),
            "Invalid fixture directory",
        )
        fixture(ROOT / ".tools/beauty-runtime", movie, kind == "body", args.fps)
    s = Recovery(folder, movie, "default")
    try:
        original = s.rendered
        if kind == "body":
            s.rendered = lambda: original() or (s.word(40) == 2 and s.word(84) == s.word(128) > 0)
        if args.previous:
            s.legacy_panel = True
            real = s.wait_for_mode

            def old_version(_, precise):
                s.face = s.face.replace("Face8.", "Face5.")
                real(s.face, precise)

            s.wait_for_mode = old_version
        s.open_panel()
        s.rendered = original
        s.owns(s.panel_hwnd)
        gui.SetWindowPos(s.panel_hwnd, 0, 1020 if args.switch else 855, 30, 0, 0, 0x11)
        if args.previous and kind == "body":
            s.panel_control("BodyGroup").expand()
        params = (
            dict(Slim=80, SmallFace=45)
            if kind == "face"
            else dict(Waist=85, ThinLeg=65, LegLength=65)
        )
        if args.effect == "combined":
            params.update(Slim=80, SmallFace=45)
        if args.visual or args.switch:
            s.owns(s.video)
            gui.SetWindowPos(s.video, -1, 20, 30, 960, 600, 0x50)
        for k in ("Smooth", "Lift", *params):
            s.panel_control(k).iface_range_value.SetValue(0)
        if args.switch:
            verify_switch(s, kind, params)
            return
        if args.control:
            time.sleep(0.7)
            plain, _ = measure(s, kind, args.seconds, False)
            print("neutral", json.dumps(plain))
        for k, value in params.items():
            s.panel_control(k).iface_range_value.SetValue(value)
        time.sleep(1.1)
        if args.timing:
            print("timing", json.dumps(timing(s, args.seconds)))
            return
        data, shots = measure(s, kind, args.seconds, args.visual)
        data.update(player="mpv" if s.mpv else "pp", effect=args.effect, fps=args.fps)
        if args.visual:
            check(shots, "No unobstructed frames with a valid motion marker")
            for k in params:
                s.panel_control(k).iface_range_value.SetValue(0)
            time.sleep(0.55)
            _, plain = measure(s, kind, 7.3, True)
            quality = compare(shots, plain)
            check("error" not in quality, quality.get("error"))
            data.update(quality)
        print("enabled", json.dumps(data))
    finally:
        s.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("effect", choices=["face", "body", "combined"])
    parser.add_argument("--fps", type=int, choices=[24, 30, 60, 90, 120], default=30)
    parser.add_argument("--seconds", type=int, default=6)
    parser.add_argument(
        "--previous",
        action="store_true",
        help="The fixture contains the previous Face5 companion files",
    )
    parser.add_argument(
        "--prepare",
        action="store_true",
        help="Generate a public test fixture without overwriting an existing file",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--switch", action="store_true",
        help="Verify the effect switch against the same paused frame in the visible test window",
    )
    mode.add_argument(
        "--visual",
        action="store_true",
        help="Place the test player on top and sample its visible client in memory",
    )
    mode.add_argument(
        "--control", action="store_true", help="Measure an equal neutral interval first"
    )
    mode.add_argument(
        "--timing",
        action="store_true",
        help="Measure callback intervals and relative displacement without capturing the screen",
    )
    args = parser.parse_args()
    if args.previous and args.timing:
        parser.error("Timing requires the current Face8 channel")
    limit = 82 if args.fps <= 30 else 32
    if (
        args.seconds < 2
        or args.seconds * (1 + args.control) + (8 if args.visual else 0) > limit - 11
    ):
        parser.error("Requested run exceeds the uninterrupted fixture range")
    study(args)
