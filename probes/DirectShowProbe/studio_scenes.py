"""Compare matching frame numbers of public fixtures, without saving screen contents."""
import argparse
import json
import re
import site
import statistics
import struct
import subprocess
import time

from studio_lifetime import Lifetime, session
from studio_motion import ROOT, Image, ImageChops, ImageStat, check, client_frame, gui, wait
from PIL import ImageDraw, ImageFilter

SIZE = (768, 432)
FIXTURE = "keys_studio_scene.mp4"


def sequence(ff, source, close_up=False):
    def read(name, start):
        frames = subprocess.check_output([ff, "-v", "error", "-ss", str(start),
            "-i", source / (name + ".mp4"), "-frames:v", "60", "-vf", "scale=768:432",
            "-pix_fmt", "rgb24", "-f", "rawvideo", "-"])
        step = SIZE[0]*SIZE[1]*3
        check(len(frames) == step*60, "Incomplete scene")
        for p in range(0, len(frames), step):
            yield Image.frombytes("RGB", SIZE, frames[p:p+step])

    if close_up:
        single = "head-pose-face-detection-female"
        dual = "head-pose-face-detection-female-and-male"
        yield from read(single, 106.5)
        yield from read(dual, 19)
        # Two different moving subjects. Simulate a crossing by moving the
        # two halves over each other. The front subject stays in front.
        for i, frame in enumerate(read(dual, 70)):
            out = Image.new("RGB", SIZE, "#424242")
            x = round(384*i/59)
            out.paste(frame.crop((0, 0, 384, 432)), (x, 0))
            out.paste(frame.crop((384, 0, 768, 432)), (384-x, 0))
            yield out
        for i, frame in enumerate(read(single, 37)):
            cover = max(0, min(768, 48*(min(i, 59-i)-6)))
            if cover:
                frame.paste("#424242", (0, 0, cover, 432))
            yield frame
        return
    # Original 12 fps samples at 30 fps. Keep each source image exactly once.
    yield from read("head-pose-face-detection-female", 111.5)
    yield from read("face-demographics-walking", 37.3)
    pose = Image.open(ROOT / ".tools/beauty-runtime/pose.jpg").convert("RGB")
    pose = pose.resize((648, 432))
    body = pose.crop((163, 0, 485, 432))
    for i in range(60):
        frame = Image.new("RGB", SIZE, "#424242")
        shift = round(426*i/59)
        frame.paste(body, (10 + shift, 0))
        frame.paste(body.transpose(Image.Transpose.FLIP_LEFT_RIGHT), (436 - shift, 0))
        yield frame
    for i in range(60):
        frame = Image.new("RGB", SIZE, "#424242")
        frame.paste(pose, (60, 0))
        cover = max(0, min(768, 48*(min(i, 59-i)-6)))
        if cover:
            frame.paste("#424242", (0, 0, cover, 432))
        yield frame


def create(source, close_up=False):
    site.addsitedir(str(ROOT / ".tools/python"))
    import imageio_ffmpeg
    ff = imageio_ffmpeg.get_ffmpeg_exe()
    cycle = source / ("cycle-close.mp4" if close_up else "cycle-studio.mp4")
    cmd = [ff, "-v", "error", "-n", "-f", "rawvideo", "-pix_fmt", "rgb24",
           "-s", "768x432", "-r", "30", "-i", "-", "-threads", "4", "-c:v", "libx264",
           "-g", "30", "-preset", "veryfast", "-crf", "0", "-pix_fmt", "yuv420p", cycle]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE) as encoder:
        for n, frame in enumerate(sequence(ff, source, close_up)):
            draw = ImageDraw.Draw(frame)
            for x in (16, 178):
                draw.rectangle((x, 80, x+17, 97), fill="#00ff00")
            for i in range(8):
                for row in (0, 1):
                    x, y = 34+i*18, 70+row*19
                    draw.rectangle((x, y, x+17, y+18), fill="white" if ((n >> i) & 1) ^ row else "black")
            encoder.stdin.write(frame.tobytes())
        encoder.stdin.close()
        check(encoder.wait() == 0, "Encoding failed")


def tagged(frame, alignment=None):
    if frame is None:
        return
    r, g, b = frame.crop((0, 24, frame.width//3, frame.height//2)).split()
    box = ImageChops.subtract(g, ImageChops.lighter(r, b)).point([0]*186 + [255]*70).getbbox()
    if not box:
        return
    adjusted = False
    if alignment is not None and "box" in alignment:
        # The right orientation mark can be inside a moving cheek. One
        # changed pixel here must not rescale the entire comparison.
        fixed = alignment["box"]
        if frame.size != alignment["size"] or max(abs(a-b) for a,b in zip(box, fixed)) > 4:
            return
        adjusted = box != fixed
        box = fixed
    left, top, right, bottom = box
    scale = (right-left)/180
    x = round((left+right)*.5-106*scale)
    y = round((top+bottom)*.5+24-89*scale)
    if scale < .45 or abs(bottom-top-18*scale) > 5 or x < -6 or x+768*scale > frame.width+6:
        return
    n = 0
    for i in range(8):
        a, b = [frame.getpixel((round(x+(43+i*18)*scale), round(y+v*scale)))[1] for v in (79, 98)]
        if abs(a-b) < 155:
            return
        n |= (a > b) << i
    if n < 240:
        if alignment is not None:
            alignment.setdefault("box", box)
            alignment.setdefault("size", frame.size)
            if adjusted:
                alignment.setdefault("ids", set()).add(n)
        # Exclude player chrome, the frame number and scaler edge on each side.
        roi = frame.crop((x+round(16*scale), y+round(12*scale), x+round(752*scale), y+round(404*scale)))
        roi = roi.convert("L").resize((368, 196))
        roi.paste(0, (0, 0, 96, 52))
        return n, roi


def capture(s, duration, alignment):
    samples, passes = {}, [{}]
    previous = None
    until = time.monotonic()+duration
    counters = struct.unpack_from("<17i", s.counter)
    buckets = {}
    missing = 0
    late = []
    misses = s.word(56)
    while time.monotonic() < until:
        shot = tagged(client_frame(s), alignment)
        if shot:
            if previous is not None and shot[0] < previous:
                passes.append({})
            previous = shot[0]
            passes[-1][previous] = shot[1]
            samples[shot[0]] = shot[1]
            now = struct.unpack_from("<17i", s.counter)
            j = shot[0]//60
            buckets[j] = buckets.get(j, 0) + now[2]-counters[2]
            counters = now
            if s.word(56) != misses:
                misses = s.word(56)
                late.append((previous, misses))
        else:
            missing += 1
        time.sleep(.003)
    print("samples", buckets, "invalid", missing, "absent", sorted(set(range(240))-samples.keys())[:60],
          "counters", counters, flush=True)
    if late:
        print("nearbyMissCounters", late[:24])
    return samples, passes


def vacated(old, current, adjusted):
    # Look for energy in the wake of a moving edge. Only score pixels that
    # changed substantially and are now surrounded by a flat original.
    spread = ImageChops.subtract(current.filter(ImageFilter.MaxFilter(5)),
                                 current.filter(ImageFilter.MinFilter(5)))
    flat = spread.point([255]*4 + [0]*252)
    moved = ImageChops.difference(current, old).point([0]*25 + [255]*231)
    mask = ImageChops.darker(flat, moved)
    histogram = ImageChops.difference(adjusted, current).histogram(mask)
    return sum(histogram), sum(histogram[5:])


def contour_error(n, cycle, off):
    """High-frequency change in signed effect on a moving edge, in luma levels.

    Track only on originals. Reject low texture, poor matches, cuts and
    absent effects. This is a screen-space proxy, not geometric ground truth.
    """
    original = off[n]
    delta = ImageChops.difference(cycle[n], original)
    # Follow one visibly affected, textured region per triplet.
    centers = delta.resize((23, 12), Image.Resampling.BOX)
    if centers.getextrema()[1] < 2:
        return
    _, x, y = max((centers.getpixel((x, y)), x, y) for y in range(1, 11) for x in range(1, 22))
    x, y = x*16, y*16+2
    block = original.crop((x, y, x+16, y+16))
    if ImageStat.Stat(block).stddev[0] < 10:
        return

    def residual(i):
        def cost(dx, dy):
            roi = (x+dx, y+dy, x+dx+16, y+dy+16)
            error = ImageChops.difference(block, off[i].crop(roi))
            return sum(error.tobytes()), abs(dx)+abs(dy), dx, dy

        dx = dy = score = 0
        if i != n:
            for step in (4, 2, 1):
                score, _, dx, dy = min(cost(dx+u, dy+v)
                                      for v in (-step, 0, step) for u in (-step, 0, step))
            if score > 8*256:
                return
        box = (x+dx, y+dy, x+dx+16, y+dy+16)
        effect = [a-b for a, b in zip(cycle[i].crop(box).tobytes(), off[i].crop(box).tobytes())]
        return effect if sum(map(abs, effect)) >= 256 else None

    a, b, c = (residual(i) for i in (n-1, n, n+1))
    if a and b and c:
        return sum(abs(2*v-u-w) for u, v, w in zip(a, b, c))/512


def compare(on, off, passes):
    valid = sorted(on.keys() & off.keys())
    diffs = {i: ImageChops.difference(on[i], off[i]) for i in valid}
    energy = {i: ImageStat.Stat(f).mean[0] for i, f in diffs.items()}
    events = []
    for j, name in enumerate(("turn", "group", "cross", "cover")):
        seq = [n for n in valid if n//60 == j]
        dips, spikes, triples = [], [], 0
        contour = []
        by_frame = {}
        steps = []
        shifted = residual = 0
        for n in seq:
            if n-2 not in off or (n-2)//60 != j:
                continue
            moved, changed = vacated(off[n-2], off[n], on[n])
            shifted += moved
            residual += changed
        # Adjacent frame measurements must come from one actual playback pass.
        for cycle in passes:
            observed = {i: ImageStat.Stat(ImageChops.difference(cycle[i], off[i])).mean[0]
                        for i in seq if i in cycle}
            if j == 0:
                print("turnEnergy", [(n, round(v, 3)) for n, v in observed.items() if v > .005])
            for n, value in observed.items():
                if n-1 in observed:
                    steps.append(abs(value-observed[n-1]))
                if n-1 not in observed or n+1 not in observed:
                    continue
                triples += 1
                error = contour_error(n, cycle, off)
                if error is not None:
                    contour.append(error)
                    by_frame.setdefault(n, []).append(error)
                before, after = observed[n-1], observed[n+1]
                if value < .2*min(before, after) and min(before, after) > .08:
                    dips.append(n)
                if value > 5*max(.08, before, after):
                    spikes.append(n)
        events.extend(dips + spikes)
        print("contourFrames", name, json.dumps({i: round(statistics.median(v), 4)
                                                 for i, v in sorted(by_frame.items())}))
        print("effectFrames", name, json.dumps({i: round(energy[i], 4) for i in seq}))
        print(name, json.dumps(dict(matched=len(seq), triples=triples,
              maxStep=round(max(steps, default=0), 4),
              active=sum(energy[n] > .005 for n in seq), dips=dips, spikes=spikes,
              edgeTriples=len(contour), edgeMedian=round(statistics.median(contour), 3) if contour else None,
              edgeP90=round(sorted(contour)[int(.9*len(contour))], 3) if len(contour) >= 10 else None,
              vacatedPixels=shifted, residualPixels=residual,
              median=round(statistics.median(energy[n] for n in seq), 4) if seq else None)), flush=True)
    covered, partial = [], []
    for cycle in passes:
        for n in cycle.keys() & off.keys():
            if n < 180:
                continue
            delta = ImageChops.difference(cycle[n], off[n])
            width = 48*(min(n-180, 239-n)-6)
            if width >= 768:
                covered.append(delta.getextrema()[1])
            elif width > 48:
                # Avoid the edge itself and measure only inside the moving occluder.
                partial.append(delta.crop((0, 0, (width-48)//2, 196)).getextrema()[1])
    print("opaque", len(covered), max(covered, default=None), "partial", len(partial),
          max(partial, default=None))
    check(all(sum(n//60 == i for n in valid) >= 24 for i in range(4)), "Insufficient aligned observations")
    check(covered and max(covered) < 5, "Residual on fully opaque frame")
    check(partial and max(partial) < 5, "Residual behind partial occluder")
    check(max(energy.values()) > .08, "No effect was visible")
    check(any(n<60 and d>.08 for n,d in energy.items()), "No visible adjustment on the turning face")
    check(not events, f"Isolated intensity changes at {events}")


def measure(s, face_only, installed=False):
    s.open_panel()
    s.owns(s.panel_hwnd)
    gui.SetWindowPos(s.panel_hwnd, 0, 990, 30, 0, 0, 0x11)
    s.owns(s.video)
    gui.SetWindowPos(s.video, -1, 20, 30, 960, 600, 0x51 if installed and not s.mpv else 0x50)
    s.panel_control("BodyGroup").expand()
    option = s.panel_control("Prerender")
    prior = option.get_toggle_state()
    try:
        if bool(prior) != (installed or s.filter):
            option.toggle()
        settings = dict(Smooth=0, Lift=0, Slim=80, SmallFace=45, Waist=85, ThinLeg=65, LegLength=65)
        if face_only:
            settings.update(Waist=0, ThinLeg=0, LegLength=0)
        for k, v in settings.items():
            s.panel_control(k).iface_range_value.SetValue(v)
        time.sleep(2)
        first = struct.unpack_from("<17i", s.counter)
        alignment = {}
        on, passes = capture(s, 16.5, alignment)
        delta = [a-b for a,b in zip(struct.unpack_from("<17i", s.counter), first)]
        print("activePass", delta, "client", gui.GetClientRect(s.video), flush=True)
        if installed:
            check(delta[2] > 0, "No confirmed pre-rendered effects")
        s.owns(s.panel_hwnd)
        s.effect.invoke()
        wait(lambda: not s.channel()[1] and not s.original_control.is_enabled(), "Withdraw")
        count = struct.unpack_from("<i", s.counter, 8)[0]
        off, _ = capture(s, 10, alignment)
        print("alignment", alignment["box"], "adjusted", sorted(alignment.get("ids", ())))
        print("aligned", len(on), len(off), "draws", count, flush=True)
        check(struct.unpack_from("<i", s.counter, 8)[0] == count, "Late draw after withdrawal")
        compare(on, off, passes)
    finally:
        if option.get_toggle_state() != prior:
            option.toggle()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("player", choices=("prepare", "pp", "mpv"))
    parser.add_argument("--filter", action="store_true")
    parser.add_argument("--installed", action="store_true")
    parser.add_argument("--close-up", action="store_true")
    parser.add_argument("--face-only", action="store_true")
    args = parser.parse_args()
    media = ROOT / "out/prerender/r1-media"
    if args.player == "prepare":
        create(media, args.close_up)
    else:
        from pathlib import Path
        site.addsitedir(str(ROOT / ".tools/python"))
        import imageio_ffmpeg
        if args.close_up:
            FIXTURE = "keys_studio_close.mp4"
        base = Path((ROOT / "out/motion/players" / (args.player + ".txt")).read_text(
            encoding="utf-8-sig").strip()).resolve(strict=True)
        check(base.parent == ROOT / "out" and re.fullmatch("pp-private-[a-f0-9]{32}", base.name),
              "Expected isolated test player")
        if not (base / FIXTURE).exists():
            subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), "-n", "-v", "error", "-stream_loop", "5",
                            "-i", media / ("cycle-close.mp4" if args.close_up else "cycle-studio.mp4"),
                            "-c", "copy", base / FIXTURE], check=True)
        check(not (args.installed and args.filter), "Select only one filter source")
        from studio_installed import Installed
        class ScenePlayer(Installed):
            def player_options(self):
                # Keep the same chroma interpolation during both passes.
                return [*super().player_options(), "--cscale=bilinear"]
        probe = session(ScenePlayer if args.installed else Lifetime, args.player, FIXTURE, args.filter, 30)
        try:
            measure(probe, args.face_only, args.installed)
        finally:
            probe.close()
            probe.counter.close()
