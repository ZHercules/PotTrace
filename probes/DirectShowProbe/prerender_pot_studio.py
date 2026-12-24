"""Render copied PotPlayer graph samples with Studio and verify at Present.

No registration, source-file reopening, keyboard automation, model downloads or
player installation. See prerender_pot_present/README.md for the build and limits.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import json
import mmap
import os
import site
import statistics
import struct
import subprocess
import threading
import time
import uuid

import prerender_pot as probe
import studio_continuity as continuity


def clean_clip(media, fps, motion=None):
    """Full-body public fixture. No barcodes over the image or subject."""
    import imageio_ffmpeg

    # A smooth subpixel pan in a static scene with a little film grain.
    # Keep the whole subject in view, including the wrists and ankles.
    graph = ("scale=-2:600,pad=1536:720:(ow-iw)/2:(oh-ih)/2:color=0x302530,"
             "format=yuv444p,crop=1280:720:'128+84*sin(t*3.141593)':0,"
             "scale=640:360,format=yuv420p,noise=alls=2:allf=t")
    picture = "pose.jpg"
    if motion:
        # The top eight rows distinguish otherwise identical samples for the
        # normal whole-frame match. They never enter the measurement window.
        picture = "pose.jpg" if motion == "body" else "astronaut.png"
        graph = (f"scale=-2:{300 if motion == 'body' else 360},format=yuv420p,"
                 "pad=768:360:(ow-iw)/2:(oh-ih)/2:color=0x302530,"
                 "drawbox=144:8:16:10:color=0x00FF00:t=fill,"
                 "crop=640:360:'64+2*round(21*sin(PI*max(0,min(t-1,3))))':0,"
                 "drawbox=0:0:88:6:black:t=fill")
        for bit in range(10):
            graph += f",drawbox={8*bit}:0:8:6:white:t=fill:enable='mod(floor(n/{1<<bit}),2)'"
    subprocess.run([
        imageio_ffmpeg.get_ffmpeg_exe(), "-hide_banner", "-loglevel", "error", "-loop", "1",
        "-framerate", str(fps), "-i", str(probe.ROOT / ".tools/beauty-runtime" / picture),
        "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
        "-af", "volume=-45dB", "-t", str(probe.SECONDS), "-vf", graph, "-c:v", "libx264",
        "-preset", "ultrafast", "-qp", "0", "-g", str(fps), "-colorspace", "smpte170m",
        "-color_range", "tv", "-color_trc", "bt709", "-c:a", "aac", str(media),
    ], check=True, timeout=30)


def clean_result(decoded, receipts, shown, total, fps):
    """Validate only the interval with a verified whole-frame match."""
    samples = [(r[2], r[6], r[8], i) for i, r in enumerate(r for r in decoded if r[0] == 11)]
    graph_good = (len(samples) == total and sum(r[0] == 12 for r in decoded) == 1 and
                  all(abs(pts * fps - i * 10_000_000) <= 2 * fps for _, pts, _, i in samples))
    exact = [(at, receipt[5] - 1) for (at, *_), receipt in zip(shown, receipts) if receipt[-1] >= 4]
    first = exact[0][1] if exact else None
    last = exact[-1][1] if exact else None
    complete = bool(graph_good and exact and probe.coverage([i for _, i in exact], first, total)["complete"])
    return dict(decoded=len(samples), first=first, last=last, matched=len(exact),
                count=len(shown), decodedComplete=graph_good, complete=complete,
                independentMarkers=False, graphClock=probe.graph_clock(samples, exact))


def studio_result(counts, receipts, shown, samples, toggle, seek, clean=False):
    """Independent post-run audit. The renderer never decodes either marker."""
    _, _, _, started, _, submitted, overflow, rendered, errors, count, _, pid = counts
    shown_count = len(shown)
    matched = [r for r in receipts if r[-1] >= 4]
    applied = [r for r in receipts if r[-1] == 6]
    commands = set(r[4] for r in applied)
    off = [r for r in receipts if not r[4]]
    qpc = probe.qpc_frequency()
    lookup = []
    for event, _, ns, _, _, _, start, _, _, _, marker, _ in samples:
        if event == 8:
            lookup.append([ns, None, {}])
        elif event == 11 and lookup:
            lookup[-1][2][start] = len(lookup[-1][2]) + 1 if clean else marker
        elif event == 9 and lookup:
            lookup[-1][1] = ns
    complete = len(lookup) == 1 + int(seek)
    epochs = {}
    wrong = 0
    for receipt, (ns, marker, *_) in zip(receipts, shown):
        at, finished, pts, epoch, command, number, reserve, changed, status = receipt
        if status < 4:
            continue
        # A flush can itself span one presentation without any adjustment.
        # Only a decoded segment may authorize a changed output.
        segment = next((i for i, (first, last, _) in enumerate(lookup)
                        if first <= ns and (last is None or ns < last)), None)
        if (not command or not number or finished > at or segment is None or
                lookup[segment][2].get(pts) != (number if clean else marker) or
                epochs.setdefault(segment, epoch) != epoch or
                (status == 6) != bool(changed)):
            wrong += 1
    complete &= len(epochs) == len(set(epochs.values())) == len(lookup)
    # Drop only the explicit resize/disabled receipts and the bounded drain
    # after a command or a flush. Once the source is eligible, a missed
    # delivery remains a miss even when Studio computed a result later.
    eligible, missed, unmodified, run, longest = 0, 0, 0, 0, 0
    prior = None
    energy = []
    switches = 0
    last_delta = None
    for receipt in receipts:
        state = receipt[3:5]
        if prior != state:
            prior = state
            run = 0
            last_delta = None
            settling = 7
        if receipt[-1] < 2:
            continue
        if settling:
            settling -= 1
            continue
        eligible += 1
        missed += int(receipt[-1] < 4)
        unmodified += int(receipt[-1] != 6)
        delta = receipt[-2] if receipt[-1] == 6 else 0
        if last_delta is not None and bool(delta) != bool(last_delta):
            switches += 1
        energy.append(delta)
        last_delta = delta
        run = run + 1 if receipt[-1] < 4 else 0
        longest = max(longest, run)
    good = (pid > 0 and started and submitted >= rendered > 0 and applied and
            count == len(receipts) == shown_count and complete and not wrong and
            not overflow and not errors and not missed and
            not any(r[-1] == 5 for r in receipts) and
            (not toggle or (off and commands == {1, 2} and all(not r[-1] for r in off))))
    return dict(submitted=submitted, overflows=overflow, rendered=rendered, workerErrors=errors,
                presents=count, matched=len(matched), applied=len(applied), off=len(off),
                eligible=eligible, missed=missed, longestMiss=longest, unmodified=unmodified,
                switches=switches, rgbAbsSumMedian=statistics.median(energy) if energy else None,
                status=dict(Counter(r[-1] for r in receipts)), wrong=wrong,
                reserveMedian=statistics.median(r[6] for r in applied) if applied else None,
                leadMedianMs=round(statistics.median((r[0] - r[1]) * 1000 / qpc for r in applied), 3)
                if applied else None, appliedCommands=sorted(commands), passed=bool(good))


def worker_defaults(mode, fps, lanes=None, threads=None):
    # Precise models can share an ordered next fit. Keep a single owner
    # for interval tracking and retain the passive 120 fps default.
    if not lanes:
        lanes = 1 if mode in (1, 4) else 4 if fps > 60 else 3 if mode == 3 and fps == 60 else 2
    return lanes, threads or (2 if lanes >= 4 else 4)


def run(args):
    site.addsitedir(str(probe.ROOT / ".tools/python"))
    import psutil
    probe.BIN = (probe.SCRATCH / "pp-stage/Release").resolve(strict=True)
    if args.effect in ("face", "body") and args.fps > 60 and not args.stress:
        if args.clean or args.toggle:
            raise ValueError("120 fps model effects are disabled. Clean and toggle diagnostics require --stress")
        print("120 fps model effects are experimental. Verifying the original graph only.", flush=True)
        return probe.run(argparse.Namespace(mode="graph", present=True, ahead=0, mpv=False,
                                            fps=args.fps, seek=args.seek, fixture=args.effect,
                                            fallbackOriginal=True))
    root = probe.SCRATCH / ("studio-" + uuid.uuid4().hex)
    if root.resolve().parent != probe.ROOT / "out/prerender-pp":
        raise RuntimeError("Unexpected lab folder")
    root.mkdir()
    player = root / "player"
    probe.stage(player, False, "graph")
    probe.install_marker_probe(player)
    media = root / "markers.mp4"
    if args.clean:
        clean_clip(media, args.fps, args.effect if args.continuity else None)
    else:
        probe.marked_clip(media, args.fps, None if args.effect == "basic" else args.effect)
    (root / "local").mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("POTTRACE_")}
    env.update(LOCALAPPDATA=str(root / "local"), WEBVIEW2_USER_DATA_FOLDER=str(root / "webview"))
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 4  # SW_SHOWNOACTIVATE

    with ExitStack() as stack:
        def mapping(key, prefix, size):
            env["POTTRACE_PP_" + key] = "Local\\PotTrace." + prefix + "." + uuid.uuid4().hex
            return stack.enter_context(mmap.mmap(-1, size, tagname=env["POTTRACE_PP_" + key]))

        trace = stack.enter_context(continuity.connect(env, args.effect == "body")) if args.continuity else None
        queue = mapping("RENDER", "PPRender", 34 * 1024 * 1024)
        view = mapping("MARKERS", "Marker", 8 + 24 * 4096)
        graph = mapping("GRAPH", "PPProbe", 8 + 96 * 8192)
        struct.pack_into("<i", queue, 0, 1)
        mode = {"basic": 1, "face": 2, "body": 3}[args.effect]
        if args.effect == "body" and args.geometry_only:
            mode = 4
        struct.pack_into("<i", queue, 40, mode)
        lanes, threads = worker_defaults(mode, args.fps, args.lanes, args.pose_threads)
        done = threading.Event()
        ready = threading.Event()
        metrics = []
        monitor = None
        init_ms = None
        # Process creation itself may block during a cold executable scan.
        # Keep it off the launch thread as well as the decoder.
        pool = stack.enter_context(ThreadPoolExecutor(max_workers=1))
        begin = time.perf_counter()
        creating = pool.submit(subprocess.Popen, [
            probe.BIN / "DecodedStudio.exe", probe.ROOT / ".tools/beauty-runtime", str(lanes), str(threads)
        ], cwd=root, env=env, creationflags=subprocess.CREATE_NO_WINDOW)

        def watch():
            nonlocal init_ms
            proc = psutil.Process(creating.result().pid)
            state = 1
            while not done.wait(.013):
                if init_ms is None and struct.unpack_from("<i", queue, 12)[0]:
                    init_ms = round((time.perf_counter() - begin) * 1000, 2)
                    ready.set()
                count, = struct.unpack_from("<i", queue, 36)
                if args.toggle and state == 1 and count >= args.fps * 2:
                    state = 0
                    struct.pack_into("<i", queue, 0, state)
                if args.toggle and not state and count >= args.fps * 3:
                    state = 2
                    struct.pack_into("<i", queue, 0, state)
                try:
                    cpu = proc.cpu_times()
                    metrics.append((count, time.perf_counter(), cpu.system + cpu.user, proc.memory_info().private))
                except psutil.Error:
                    return
        try:
            # Warm in parallel with player startup. A slow worker cannot
            # delay the graph or hold on to the player's first sample.
            monitor = threading.Thread(target=watch)
            monitor.start()
            # One launch budget including setup. Keep headroom for scheduler
            # jitter. Never delay the graph if the worker is already ready.
            ready.wait(max(0, .94 - (time.perf_counter() - begin)))
            if creating.done() and creating.result().poll() is not None:
                raise RuntimeError("Studio worker startup failed")
            extra_wait = round((time.perf_counter() - begin) * 1000, 2)
            info = probe.play_pot(player, media, env, startup, args.seek)
        finally:
            done.set()
            struct.pack_into("<i", queue, 8, 1)
            if monitor:
                monitor.join()
            worker = creating.result()
            try:
                worker.wait(timeout=5)
            except subprocess.TimeoutExpired:
                worker.terminate()
                worker.wait(timeout=5)
        rows = probe.marker_rows(view)
        decoded = probe.graph_rows(graph)
        counts = struct.unpack_from("<12i", queue)
        verified, rejected = struct.unpack_from("<2i", queue, 48)
        if not 0 < counts[9] <= 4096:
            raise RuntimeError("Missing delivery trace")
        receipts = list(struct.iter_unpack("<3q6i", queue[56:56+counts[9]*48]))

        observations = continuity.read(trace) if trace else []
    ids = [(at, marker if marker >= 0 else None) for at, marker, *_ in rows]
    if args.clean:
        result = clean_result(decoded, receipts, rows, args.fps * probe.SECONDS, args.fps)
    else:
        result = probe.graph_result(decoded, ids, args.fps * probe.SECONDS, args.fps, args.seek)
    studio = studio_result(counts, receipts, rows, decoded, args.toggle, args.seek, args.clean)
    if observations:
        studio["continuity"] = continuity.summarize(observations)
        (root / "continuity.json").write_text(json.dumps(observations))
        print("continuity", json.dumps(studio["continuity"]), flush=True)
    studio.update(workerExit=worker.returncode, lanes=lanes, poseThreads=threads,
                  workerInitMs=init_ms, extraWaitMs=extra_wait,
                  poseVerified=verified, poseRejected=rejected,
                  presentMedianUs=statistics.median(row[-1] for row in rows),
                  workerPeakPrivateMiB=round(max(m[3] for m in metrics) / 1048576, 2))
    active = [r for r in metrics if 0 < r[0] < len(receipts)]
    if len(active) > 1:
        studio["workerCpuCores"] = round((active[-1][2]-active[0][2])/(active[-1][1]-active[0][1]), 3)
    good = bool(studio["passed"] and result["complete"] and extra_wait <= 1000 and
                (not args.continuity or continuity.verified(studio["continuity"])) and
                info["exitCode"] == worker.returncode == 0
                and not info["forced"] and info["stopped"])
    report = dict(**vars(args), **info, mode="graph-clean" if args.clean else "graph", present=True, mpv=False, studio=studio,
                  presentation=result, displayVerified=False, passed=good)
    for name, data in (("report", report), ("decoded", decoded), ("present", rows), ("receipts", receipts)):
        (root / (name + ".json")).write_text(json.dumps(data, indent=2 if name == "report" else None))
    print(root, good, result, studio, flush=True)
    return good


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--effect", choices=["basic", "face", "body"], default="basic")
    parser.add_argument("--fps", type=int, choices=[30, 60, 120], default=60)
    parser.add_argument("--toggle", action="store_true")
    parser.add_argument("--lanes", type=int, choices=range(1, 5))
    parser.add_argument("--pose-threads", type=int, choices=range(1, 5))
    parser.add_argument("--geometry-only", action="store_true", help="Background detection and per-frame verification")
    parser.add_argument("--continuity", action="store_true", help="Lossless translation with adjacent frame metrics")
    parser.add_argument("--clean", action="store_true", help="Unmarked full-body private test clip")
    parser.add_argument("--stress", action="store_true", help="Opt in to unsupported 120 fps model experiments")
    parser.add_argument("--seek", action="store_true")
    args = parser.parse_args()
    if args.continuity:
        if args.effect == "basic" or args.toggle or args.seek:
            parser.error("Continuity requires an uninterrupted model effect")
        args.clean = True
    if args.geometry_only and (args.effect != "body" or args.lanes not in (None, 1)):
        parser.error("Continuous geometry requires --effect body and exactly one ordered stream")
    if args.clean and not args.continuity and (args.effect != "body" or args.toggle or args.seek):
        parser.error("Unmarked quality checks are continuous body runs only")
    if args.effect in ("face", "body") and args.fps > 60 and not args.stress and (args.clean or args.toggle):
        parser.error("120 fps model effects are disabled. Clean and toggle diagnostics require --stress")
    raise SystemExit(0 if run(args) else 1)
