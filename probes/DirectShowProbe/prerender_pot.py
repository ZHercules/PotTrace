"""Private decoded-input probe for PotPlayer."""
import argparse
import ctypes
from collections import Counter
from bisect import bisect_right
from contextlib import ExitStack
import json
import mmap
import os
from pathlib import Path
import shutil
import site
import statistics
import struct
import subprocess
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = ROOT / "out/prerender-pp"
BIN = SCRATCH / "marker-final/Release"
SECONDS = 5


def decode_marker(row, inverse):
    if len(row) != 12 or len(inverse) != 12:
        return None
    number = 0
    for bit, (a, b) in enumerate(zip(row, inverse)):
        if a >= 180 and b <= 65:
            number |= 1 << bit
        elif a > 65 or b < 180:
            return None
    return number


def check_sequence(sequence, expected):
    seen = Counter(sequence)
    return {
        "missing": [n for n in range(expected) if n not in seen],
        "repeated": [n for n, count in seen.items() if n is not None and count > 1],
        "unreadable": seen[None],
        "exact": expected > 0 and sequence == list(range(expected)),
    }



def describe(rows, expected):
    inputs, outputs, leads = [], [], []
    pending = {}
    unmatched = 0
    for kind, n, at, marker, pts, duration in rows:
        if kind == "input":
            inputs.append(marker)
            pending[n] = at, marker, pts, duration
        else:
            outputs.append(marker)
            entry = pending.pop(n, None)
            if marker is None or entry is None or entry[1:] != (marker, pts, duration) or at < entry[0]:
                unmatched += 1
            else:
                leads.append((at - entry[0]) / 1e6)
    return {
        "contiguous": bool(inputs) and inputs[0] is not None and inputs == outputs
                       and inputs == list(range(inputs[0], inputs[0] + len(inputs))),
        "endsAtTail": bool(outputs) and outputs[-1] == expected - 1,
        "inputCount": len(inputs), "outputCount": len(outputs),
        "firstMarker": outputs[0] if outputs else None,
        "lastMarker": outputs[-1] if outputs else None,
        "input": check_sequence(inputs, expected), "output": check_sequence(outputs, expected),
        "unmatched": unmatched, "unreturned": len(pending),
        "medianLeadMs": round(statistics.median(leads), 3) if leads else None,
    }


def segments(events, expected):
    groups = []
    for event in events:
        if event[0] not in ("input", "output"):
            continue
        if not groups or event[:2] == ["input", 0]:
            groups.append([])
        groups[-1].append(event)
    return [describe(rows, expected) for rows in groups]


def valid_seek(parts, target):
    return (len(parts) == 2 and parts[0]["firstMarker"] == 0
            and all(p["contiguous"] and not p["unreturned"] and not p["unmatched"] for p in parts)
            and parts[1]["firstMarker"] <= target and parts[1]["endsAtTail"])


def presentation(events, shown, total, restart=0):
    """Pair known test markers up to D3D11 Present, not physical scanout."""
    outputs = [(r[2], r[3]) for r in events if r[0] == "output" and r[2] >= restart]
    shown = [(t, marker) for t, marker in shown if t >= restart]
    ids = [m for _, m in shown]
    begin = outputs[0][1] if outputs and restart else 0
    sent = {marker: i for i, (_, marker) in enumerate(outputs)}
    times = [t for t, _ in outputs]
    leads, future = [], []
    for t, marker in shown:
        i = sent.get(marker)
        if marker is not None and i is not None and t >= times[i]:
            leads.append((t - times[i]) / 1e6)
            future.append(bisect_right(times, t) - i - 1)
    return dict(count=len(ids), first=ids[0] if ids else None, last=ids[-1] if ids else None,
                exact=bool(ids) and begin is not None and ids == list(range(begin, total))
                      and len(leads) == len(ids),
                matched=len(leads), medianLeadMs=round(statistics.median(leads), 3) if leads else None,
                medianFutureFrames=statistics.median(future) if future else None)


def coverage(ids, first, total):
    # Adjacent repaints are counted separately. A duplicated Present can
    # never hide a gap, an undecodable marker or an out-of-order replay.
    ordered = []
    for n in ids:
        if not ordered or n != ordered[-1]:
            ordered.append(n)
    return dict(count=len(ids), redraws=len(ids) - len(ordered), unreadable=ids.count(None),
                complete=bool(ids) and ordered == list(range(first, total)),
                exact=bool(ids) and ids == list(range(first, total)))


def graph_clock(samples, shown):
    """Estimate Present arrival relative to graph PTS, not audio-device output."""
    times = {marker: (at, start, stream) for at, start, stream, marker in samples if stream >= 0}
    offsets = []
    for t, marker in shown:
        entry = times.pop(marker, None)
        if entry:
            at, start, stream = entry
            if t >= at:
                offsets.append((t - at) / 1e6 + (stream - start) / 10000)
    if not offsets:
        return dict(samples=0)
    absolute = sorted(map(abs, offsets))
    return dict(samples=len(offsets), medianMs=round(statistics.median(offsets), 3),
                absoluteP95Ms=round(absolute[(95 * len(absolute) - 1) // 100], 3))


def graph_result(rows, shown, total, fps, seek):
    """Check complete decoded runs, flush isolation and delivery up to Present."""
    streams = []
    samples = []
    valid = True
    flushing = flushed = ended = False
    first_flush = None
    origin = 0
    for event, instance, at, subtype, w, h, start, stop, clock, size, marker, flags in rows:
        if event == 9:
            if first_flush is None:
                first_flush = at
            flushing = True
        elif event == 10:
            flushed, flushing = flushing, False
        elif event == 8:
            if streams and not flushed:
                valid = False
            streams.append([])
            samples.clear()
            active, origin, flushed = instance, start, False
        elif event == 11:
            if not streams or ended or flushed or flushing or instance != active:
                valid = False
                continue
            stream = streams[-1]
            # This observer sees segment-relative timestamps in 100 ns units.
            # Require both the independent pixel ID and the absolute PTS.
            valid &= (0 <= marker < total and 0 <= start < stop and
                      abs((origin + start) * fps - 10_000_000 * marker) <= 2 * fps
                      and (not stream or (stream[-1][3] + 1 == marker and stream[-1][2] <= at)))
            stream.append(["output", len(stream), at, marker])
            samples.append((at, start, clock, marker))
        elif event == 12:
            valid &= bool(streams) and active == instance and not ended and not flushing
            ended = True
    if not streams or not all(streams):
        return dict(complete=False, exact=False, reason="No decoded segment")
    final = streams[-1]
    first = final[0][3]
    valid &= (ended and len(streams) == 1 + int(seek) and streams[0][0][3] == 0
              and final[-1][3] == total - 1 and (not seek or 0 < first <= 3 * fps))
    repaints = 0
    if seek:
        prefix = [(t, n) for t, n in shown if t < final[0][2]]
        # At a seek, the previously submitted prefix must be complete. Its
        # unsent lookahead is expected to be cancelled by BeginFlush.
        if not prefix or prefix[-1][1] is None or first_flush is None:
            valid = False
        else:
            # PotPlayer repaints the last displayed original while awaiting
            # the first new sample. It must never advance to an in-flight
            # old marker after BeginFlush, or return to it after the restart.
            before = [n for t, n in prefix if t < first_flush]
            repaints = len(prefix) - len(before)
            valid &= (bool(before) and all(n == before[-1] for t, n in prefix if t >= first_flush) and
                      coverage([n for _, n in prefix], 0, prefix[-1][1] + 1)["complete"] and
                      presentation(streams[0], prefix, total)["matched"] == len(prefix))
        shown = [(t, n) for t, n in shown if t >= final[0][2]]
    result = presentation(final, shown, total, final[0][2] if seek else 0)
    markers = coverage([n for _, n in shown], first, total)
    result.update(decoded=len(final), firstDecoded=first, lastDecoded=final[-1][3], eos=ended,
                  graphClock=graph_clock(samples, shown), flushRepaints=repaints,
                  redraws=markers["redraws"], unreadable=markers["unreadable"], decodedComplete=valid,
                  complete=valid and markers["complete"] and result["matched"] == len(shown))
    return result


def marked_clip(path, fps, fixture=None):
    import imageio_ffmpeg

    # Twelve bits in luma plus their inverse. This survives compression and
    # does not require trusting the player's local frame number after a seek.
    boxes = []
    # Keep the original input barcode and a centred counterpart which is
    # readable in a scaled letterbox without interference from the player OSD.
    for left, top in ((0, 0), (224, 164)):
        boxes.extend([f"drawbox={left}:{top}:192:32:black:t=fill",
                      f"drawbox={left}:{top+16}:192:16:white:t=fill"])
        for bit in range(12):
            for y, color in ((0, "white"), (16, "black")):
                boxes.append(f"drawbox={left+bit*16}:{top+y}:16:16:{color}:t=fill:enable='mod(floor(n/{1<<bit}),2)'")
    source = ["-f", "lavfi", "-i", f"testsrc2=size=640x360:rate={fps}"]
    if fixture:
        picture = {"face": "astronaut.png", "body": "pose.jpg"}[fixture]
        source = ["-loop", "1", "-framerate", str(fps), "-i", str(ROOT / ".tools/beauty-runtime" / picture)]
        # Keep both telemetry strips intact while a public model fixture
        # moves behind them. The renderer receives no fixture information.
        origin = 42 if fixture == "face" else 130
        boxes[:0] = ["scale=-2:360", "pad=832:360:0:0", f"crop=640:360:'{origin}+12*sin(t*3)':0"]
    subprocess.run([
        imageio_ffmpeg.get_ffmpeg_exe(), "-hide_banner", "-loglevel", "error",
        *source,
        "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
        "-af", "volume=-45dB", "-t", str(SECONDS), "-vf", ",".join(boxes),
        "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-g", str(fps),
        "-colorspace", "smpte170m", "-color_range", "tv", "-color_trc", "bt709",
        "-c:a", "aac", str(path),
    ], check=True, timeout=30)


def copy_player(source, folder, names):
    # The supplied player may have GiBs of transcription models and runtimes
    # unrelated to the local AVC/AAC fixture. Never duplicate those per run.
    if shutil.disk_usage(folder.parent).free < 512 * 1024 * 1024:
        raise RuntimeError("Insufficient free space for a disposable player")
    folder.mkdir()
    for name in names:
        src = source / name
        if src.is_dir():
            shutil.copytree(src, folder / name, ignore=shutil.ignore_patterns("Whisper", "Whisper-Faster"))
        else:
            shutil.copyfile(src, folder / name)


def stage(folder, mpv, mode="vs"):
    if mpv:
        source = ROOT / "out/live040/mpv-source"
        names = ["mpv.exe", "LICENSE.GPL"]
    else:
        source = ROOT / "out/beauty-player"
        names = ["Engine", "Language", "Menus", "Module", "PxShader", "Skins", "ATextOut64.dll",
                 "d3dcompiler_43.dll", "d3dcompiler_47.dll", "d3dx9_43.dll", "ffcodec64.dll",
                 "KakaoUtil64.dll", "LGPL.TXT", "License.txt", "MediaDB64.dll", "PotIcons64.dll",
                 "PotPlayer64.dll", "PotPlayerMini64.exe", "WebView2Loader64.dll"]
    copy_player(source, folder, names)
    if mpv:
        (folder / "portable_config").mkdir()
    script = Path(__file__).with_suffix(".vpy")
    use_vs = mode in ("vs", "fast")
    if use_vs:
        shutil.copyfile(script, folder / script.name)
    if not mpv:
        ini = ("[Settings]\nVideoRen2=15\nRepeatPlay2=0\nSeamlessPlay=0\nPauseOnMin=0\n"
               f"AutoPauseResume=0\nIntDXVAUseMode=0\nVapoursynthUse={int(use_vs)}\n")
        if use_vs:
            ini += ("VapoursynthUseProgressive=0\n"
                    f"VapoursynthFastOutput={int(mode == 'fast')}\nVapoursynthDelayUse=0\n"
                    f'VapoursynthScript=exec(open(r"{folder / script.name}",encoding="utf-8").read())\n')
        ini += "[PotTraceFixture]\nIsolated=1\n"
        if mode == "graph":
            ax = (BIN / "DecodedProbe.ax").resolve(strict=True)
            if ax.parent != BIN:
                raise RuntimeError("Unexpected graph component")
            ini += (f"[Override\\0000]\nType=1\nPath={ax}\n"
                    "CLSID={BCEF8FB6-31A0-46F4-A94D-3B0BF2E4C393}\nName=PotTrace isolated decoded probe\n"
                    "Disabled=0\nFilterType=0\nMerit=2097152\nMeritHi=0\n"
                    "mod0000={73646976-0000-0010-8000-00AA00389B71}\n"
                    "mod0001={00000000-0000-0000-0000-000000000000}\n[Override\\0001]\nType=-2\n")
        (folder / "PotPlayerMini64.ini").write_text(ini, encoding="utf-16")


def install_marker_probe(player):
    import hashlib
    base = Path((ROOT / "out/motion/players/pp.txt").read_text(encoding="utf-8-sig").strip()).resolve(strict=True)
    runtime = (base / "player/Extension/Playback/Statistics/ReShade64.dll").resolve(strict=True)
    if (base.parent != ROOT / "out" or not base.name.startswith("pp-private-")
            or not runtime.is_relative_to(base) or hashlib.sha256(runtime.read_bytes()).hexdigest()
            != "3077d9683d2a567dc86c2d936d817b6e9cb7bdd31f060eb8223f6abd6addc75b"):
        raise RuntimeError("Expected the isolated ReShade 6.9.0 add-on library")
    plugin = player / "Extension/Playback/Statistics"
    plugin.mkdir(parents=True)
    shutil.copyfile(runtime, plugin / "ReShade64.dll")
    shutil.copyfile(BIN / "PotTraceMarker.addon64", player / "PotTraceMarker.addon64")
    name = "PlaybackStatistics - PotTraceMarker.as"
    (plugin / name).write_text(
        'string GetTitle() { return "Fixture"; }\nstring GetVersion() { return "1"; }\n'
        'string GetDesc() { return "Presentation probe"; }\n'
        'uintptr graphics = 0;\n'
        'void OnInitialize() { graphics = HostLoadLibrary(HostGetScriptFolder() + "\\\\ReShade64.dll"); }\n'
        'void OnFinalize() {}\nvoid PlaybackOpen(const string &in path) {}\n'
        'void PlaybackStart(const string &in path, int duration) {}\n'
        'void PlaybackTime(const string &in path,int duration,int position) {}\n'
        'void PlaybackPause(const string &in path) {}\nvoid PlaybackResume(const string &in path) {}\n'
        'void PlaybackComplete(const string &in path) {}\nvoid PlaybackClose(const string &in path) {}\n')
    with (player / "PotPlayerMini64.ini").open("a", encoding="utf-16") as ini:
        ini.write(f"[ExtensionInfoList]\n0={name}\n0DN=1\n[ExtensionSection]\nPlaybackStatistics={name}\n")
    (player / "ReShade.ini").write_text(
        "[GENERAL]\nNoEffectCache=1\nNoReloadOnInit=1\n[OVERLAY]\nShowForceLoadEffectsButton=0\n"
        "[INPUT]\nKeyOverlay=0,0,0,0\nKeyScreenshot=0,0,0,0\n")


def qpc_frequency():
    frequency = ctypes.c_longlong()
    if not ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(frequency)):
        raise RuntimeError("QPC unavailable")
    return frequency.value


def graph_rows(view):
    frequency = qpc_frequency()
    count, = struct.unpack_from("<i", view)
    if not 0 < count <= 8192:
        raise RuntimeError("Missing or incomplete decoded video trace")
    rows = [list(row) for row in struct.iter_unpack("<12q", view[8:8 + 96 * count])]
    for row in rows:
        row[2] = row[2] * 1_000_000_000 // frequency
    return rows


def marker_rows(view):
    frequency = qpc_frequency()
    count, = struct.unpack_from("<i", view)
    if not 0 < count <= 4096:
        raise RuntimeError("Missing or incomplete marker reader trace")
    return [(at * 1_000_000_000 // frequency, marker, w, h, duration * 1_000_000 // frequency)
            for at, marker, w, h, duration in struct.iter_unpack("<q4i", view[8:8 + 24 * count])]


def play_pot(player, media, env, startup, seek):
    import psutil
    import win32gui as gui
    import win32process

    exe = player / "PotPlayerMini64.exe"
    proc = subprocess.Popen([exe, media, "/new"], cwd=player, env=env, startupinfo=startup)
    handle = None
    samples, commands = [], []
    active = False

    def owned(h):
        return (proc.poll() is None and gui.IsWindow(h)
                and win32process.GetWindowThreadProcessId(h)[1] == proc.pid
                and Path(psutil.Process(proc.pid).exe()).resolve() == exe)

    def find(h, _):
        nonlocal handle
        if gui.GetClassName(h) == "PotPlayer64" and owned(h):
            handle = h

    def query(code):
        if not owned(handle):
            raise RuntimeError("Player changed during probe")
        return gui.SendMessageTimeout(handle, 0x400, code, 0, 3, 1500)[1]

    deadline = time.monotonic() + SECONDS + 7
    forced = False
    try:
        while proc.poll() is None and time.monotonic() < deadline:
            time.sleep(.07)
            if handle is None:
                gui.EnumWindows(find, None)
                if not handle:
                    continue
                gui.SetWindowPos(handle, 0, 1750, 620, 540, 350, 0x14)
            state, pos = query(0x5006), query(0x5004)
            samples.append([time.perf_counter_ns(), state, pos])
            active |= pos > 0
            if seek and not commands and 1000 <= pos < 2500 and owned(handle):
                commands.append([time.perf_counter_ns(), 3000])
                gui.PostMessage(handle, 0x400, 0x5005, 3000)
            if active and state == 0:
                break
    finally:
        if handle and owned(handle):
            gui.PostMessage(handle, 16, 0, 0)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            forced = True
            proc.terminate()
            proc.wait(timeout=4)
    return dict(exitCode=proc.returncode, forced=forced, positionSamples=samples, seeks=commands,
                stopped=active and samples[-1][1] == 0)


def run(args):
    site.addsitedir(str(ROOT / ".tools/python"))
    runtime = SCRATCH / "r70"
    use_vs = args.mode in ("vs", "fast")
    if use_vs and not (runtime / "VSScript.dll").is_file():
        raise RuntimeError("Prepare the isolated R70 + embedded CPython 3.12 runtime first")
    root = SCRATCH / ("marked-" + uuid.uuid4().hex)
    if root.resolve().parent != ROOT / "out/prerender-pp":
        raise RuntimeError("Unexpected fixture location")
    root.mkdir()
    player = root / "player"
    stage(player, args.mpv, args.mode)
    media = root / "markers.mp4"
    marked_clip(media, args.fps, getattr(args, "fixture", None))
    (root / "local").mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("POTTRACE_")}
    env.update(LOCALAPPDATA=str(root / "local"), WEBVIEW2_USER_DATA_FOLDER=str(root / "webview"))
    if use_vs:
        env.update(PATH=str(runtime) + ";" + os.environ["PATH"], POTTRACE_PP_PROBE=str(root),
                   POTTRACE_PP_HOST="2" if args.mpv else "1", POTTRACE_PP_AHEAD=str(args.ahead))
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 4
    if args.mpv:
        result = subprocess.run([
            player / "mpv.exe", "--no-config", "--player-operation-mode=cplayer", "--idle=no",
            "--keep-open=no", "--geometry=480x270+1750+620", "--vo=gpu-next", "--gpu-api=d3d11",
            "--hwdec=no", "--mute=yes", "--no-terminal", "--log-file=" + str(root / "mpv.log"),
            f"--vf=vapoursynth=prerender_pot.vpy:buffered-frames={args.ahead+2}:concurrent-frames=1", media,
        ], env=env, cwd=player, startupinfo=startup, timeout=SECONDS + 10)
        info = dict(exitCode=result.returncode)
    elif args.present:
        install_marker_probe(player)
        env["POTTRACE_PP_MARKERS"] = "Local\\PotTrace.Marker." + uuid.uuid4().hex
        with ExitStack() as resources:
            view = resources.enter_context(mmap.mmap(-1, 8 + 24 * 4096, tagname=env["POTTRACE_PP_MARKERS"]))
            if args.mode == "graph":
                env["POTTRACE_PP_GRAPH"] = "Local\\PotTrace.PPProbe." + uuid.uuid4().hex
                graph = resources.enter_context(mmap.mmap(-1, 8 + 96 * 8192, tagname=env["POTTRACE_PP_GRAPH"]))
            info = play_pot(player, media, env, startup, args.seek)
            rows = marker_rows(view)
            (root / "present.json").write_text(json.dumps(rows))
            if args.mode == "graph":
                decoded = graph_rows(graph)
                (root / "decoded.json").write_text(json.dumps(decoded))
    else:
        info = play_pot(player, media, env, startup, args.seek)
    trace = root / "events.jsonl"
    events = list(map(json.loads, trace.read_text().splitlines())) if trace.exists() else []
    parts = segments(events, SECONDS * args.fps)
    good = info["exitCode"] == 0 and not info.get("forced") and info.get("stopped", True)
    if args.seek and not info["seeks"]:
        good = False
    if args.seek and use_vs:
        good = (good and bool(info["seeks"])
                and valid_seek(parts, int(info["seeks"][0][1] * args.fps / 1000)))
    elif use_vs:
        good = (good and len(parts) == 1 and parts[0]["input"]["exact"] and parts[0]["output"]["exact"]
                and not parts[0]["unmatched"] and not parts[0]["unreturned"])
    report = dict(**vars(args), **info, segments=parts, callbackCheck=good if use_vs else None, displayVerified=False)
    if args.present:
        starts = [r[2] for r in events if r[:2] == ["input", 0]]
        restart = starts[-1] if args.seek and starts else 0
        ids = [(at, m if m >= 0 else None) for at, m, *_ in rows]
        if args.mode == "graph":
            result = graph_result(decoded, ids, SECONDS * args.fps, args.fps, args.seek)
        elif args.mode == "native":
            result = coverage([n for _, n in ids], 0, SECONDS * args.fps)
        else:
            result = presentation(events, ids, SECONDS * args.fps, restart)
        result["readbackMedianUs"] = statistics.median(row[-1] for row in rows)
        report["presentation"] = result
        print(result)
        good &= result.get("complete", result["exact"])
    report["passed"] = good
    (root / "report.json").write_text(json.dumps(report, indent=2))
    print(root, info["exitCode"], good, flush=True)
    for part in parts:
        print({k: v for k, v in part.items() if k not in ("input", "output")})
    return good


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mpv", action="store_true")
    parser.add_argument("--fps", type=int, choices=(24, 60, 120), default=60)
    parser.add_argument("--ahead", type=int, default=0)
    parser.add_argument("--seek", action="store_true")
    parser.add_argument("--present", action="store_true", help="Sample the synthetic marker in PotPlayer's D3D11 Present")
    parser.add_argument("--mode", choices=("vs", "fast", "graph", "native"), default="vs",
                        help="PotPlayer pipeline. Graph uses a private decoded-frame observer, native is the baseline.")
    args = parser.parse_args()
    if args.mode != "vs":
        args.present = True
    if not 0 <= args.ahead <= 60 or (args.ahead and not args.mpv) or ((args.seek or args.present) and args.mpv):
        parser.error("Use --ahead 0..60 with mpv. PotPlayer observes only frames supplied by the player.")
    if args.mode == "native" and args.seek:
        parser.error("Use --mode graph for a segment clock after a seek.")
    raise SystemExit(0 if run(args) else 1)
