"""Opt-in Windows probe. Use only with the disposable Studio fixtures."""
import mmap
import re
import site
import struct
import subprocess
import time
import uuid
from pathlib import Path

from studio_av import decode, summarize


def marker_filter(fps):
    # The face/body fixtures are 1920x1080 CFR. Rebase the first frame to
    # zero and add the binary marker in the top margin, outside the effect.
    filters = [f"settb=expr=1/{fps}", "setpts=N", "drawbox=704:8:512:32:black:t=fill",
               "drawbox=704:40:512:32:white:t=fill"]
    for i in [0, *range(2, 14), 15]:
        enable = "" if i in (0, 15) else f":enable='mod(floor(n/{1 << (i-2)}),2)'"
        for y, color in [(8, "white"), (40, "black")]:
            filters.append(f"drawbox={704 + 32*i}:{y}:32:32:{color}:t=fill{enable}")
    return ",".join(filters)


def now():
    return time.perf_counter_ns() / 1e6


def capture(s):
    from studio_reserve import gui, check
    import win32con
    import win32ui
    s.owns(s.video)
    active, bound = s.channel()
    check(abs(active) == bound == s.token, "Fixture changed")
    x, y = gui.ClientToScreen(s.video, (0, 0))
    _, _, w, h = gui.GetClientRect(s.video)
    scale = min(w / 1920, h / 1080)
    left, top = round(x + w / 2 - 256 * scale), round(y + h / 2 - 532 * scale)
    cw, ch = round(512 * scale), round(64 * scale)
    points = [(int((i + .5) * cw / 16), int((j + .5) * ch / 2)) for j in range(2) for i in range(16)]
    check(scale >= .2 and all(gui.GetAncestor(gui.WindowFromPoint((left + a, top + b)), 2) == s.video
                                for a, b in points), "Test marker not fully visible")
    handle = gui.GetDC(0)
    src = win32ui.CreateDCFromHandle(handle)
    dst = src.CreateCompatibleDC()
    bitmap = win32ui.CreateBitmap()
    bitmap.CreateCompatibleBitmap(src, cw, ch)
    old = dst.SelectObject(bitmap)
    try:
        c0 = now()
        dst.BitBlt((0, 0), (cw, ch), src, (left, top), win32con.SRCCOPY)
        raw = bitmap.GetBitmapBits(True)
        c1 = now()
        q0 = now()
        audio = s.ipc("get_property", "audio-pts")
        q1 = now()
        check(audio is not None and len(raw) == cw * ch * 4, "Missing audio position or BGRX marker")
        values = [raw[(b * cw + a) * 4 + 1] for a, b in points]
        n = decode(values[:16], values[16:])
        if n is not None:
            return n, audio * 1000, c0, c1, q0, q1
    finally:
        dst.SelectObject(old)
        gui.DeleteObject(bitmap.GetHandle())
        dst.DeleteDC()
        gui.ReleaseDC(0, handle)


def sample(s, args):
    from studio_reserve import check

    def prop(name):
        return s.ipc("get_property", name)

    def counts():
        return (prop("frame-drop-count"), prop("decoder-frame-drop-count"), s.word(48),
                s.word(52), s.word(56), struct.unpack_from("<9i", s.counter)[3], now(), prop("time-pos"))

    def check_source():
        check(prop("current-ao") == "wasapi" and prop("speed") == 1 and not prop("pause")
              and prop("audio-delay") == 0 and abs(prop("container-fps") - args.fps) < .001,
              "Expected WASAPI, original frame rate, 1x playback and no manual audio delay")
        check(bool(prop("vf")) == args.filter, "Unexpected video filter state")

    rows = []
    missed = 0
    check_source()
    start = counts()
    until = now() + args.seconds * 1000
    while now() < until:
        row = capture(s)
        if row is None:
            missed += 1
        else:
            rows.append(row)
        time.sleep(.032)
    end = counts()
    check_source()
    check(missed <= .05 * (len(rows) + missed), "Too many unreadable markers")
    drops, decoder, callbacks, rendered, missed_views, verified, wall, elapsed = (
        b - a for a, b in zip(start, end))
    result = summarize(rows, args.fps)
    result.update(fps=args.fps, effect=s.kind, filtered=s.filter, source="desktop-vs-mpv-audio-pts",
                  unreadable=missed, drops=drops, decoderDrops=decoder, callbacks=callbacks,
                  rendered=rendered, missedViews=missed_views, verifiedDraws=verified,
                  viewFps=round(callbacks * 1000 / wall, 3), mediaMs=round(elapsed * 1000, 3))
    if args.samples:
        result["observations"] = rows
    return result


def run(args):
    from studio_reserve import Probe, ROOT, gui, check
    base = Path((ROOT / "out/motion/players/mpv.txt").read_text(encoding="utf-8-sig").strip()).resolve(strict=True)
    source = base / f"keys_{args.effect}{args.fps}.mp4"
    check(base.parent == (ROOT / "out").resolve() and re.fullmatch("pp-private-[a-f0-9]{32}", base.name)
          and (base / "app/mpv.id").is_file() and source.resolve(strict=True) == source,
          "Expected isolated local fixture")
    key = uuid.uuid4().hex
    movie = base / f"keys_av_{key}.mp4"
    site.addsitedir(str(ROOT / ".tools/python"))
    import imageio_ffmpeg
    # Reserve the name before writing. Remove only our generated test file.
    with movie.open("xb"):
        pass
    try:
        subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), "-y", "-v", "error", "-i", source,
                        "-f", "lavfi", "-i", "sine=frequency=480:sample_rate=48000",
                        "-t", "30", "-af", "volume=-60dB", "-vf", marker_filter(args.fps),
                        "-c:v", "libx264", "-preset", "ultrafast", "-crf", "14", "-pix_fmt", "yuv420p",
                        "-threads", "4", "-c:a", "aac", movie], check=True, timeout=120)
        s = Probe(base, movie, "default")
        s.counter = mmap.mmap(-1, 17 * 4, tagname="Local\\PotTrace.Draw." + key)
        s.env["POTTRACE_DRAW_COUNTERS"] = key
        s.monitor = False
        s.fps = args.fps
        s.filter = args.filter
        s.kind = args.effect
        try:
            s.open_panel()
            s.owns(s.panel_hwnd)
            gui.SetWindowPos(s.panel_hwnd, 0, 1020, 30, 0, 0, 0x11)
            s.owns(s.video)
            gui.SetWindowPos(s.video, -1, 20, 30, 960, 600, 0x50)
            if s.kind == "body":
                s.panel_control("BodyGroup").expand()
            settings = dict(Slim=80, SmallFace=45) if s.kind == "face" else dict(Waist=85, ThinLeg=65, LegLength=65)
            for k in ("Smooth", "Lift", *settings):
                s.panel_control(k).iface_range_value.SetValue(0)
            option = s.panel_control("Prerender")
            prior = option.get_toggle_state()
            try:
                if bool(prior) != args.filter:
                    option.toggle()
                for k, value in settings.items():
                    s.panel_control(k).iface_range_value.SetValue(value)
                time.sleep(1.6)
                return sample(s, args)
            finally:
                if option.get_toggle_state() != prior:
                    option.toggle()
        finally:
            s.close()
            s.counter.close()
    finally:
        if movie.resolve() == movie:
            movie.unlink(missing_ok=True)
