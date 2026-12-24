"""Offline PotPlayer clock audit and isolated mpv display/driver-clock comparison.

The mpv command is opt-in. Other commands only read local diagnostic JSON.
A decoder, a Present call, the desktop compositor and device output are
different observation points. Never infer physical output from these probes.
"""
import argparse
import json
import math
import statistics
from pathlib import Path


def decode(top, bottom):
    """Decode two complementary rows and reject unreadable or shifted bars."""
    if len(top) != 16 or len(bottom) != 16:
        return None
    # Some Windows compositions dim the upper video margin. Calibrate
    # black and white from all eight fixed guard cells, never the payload.
    white = (top[0], top[15], bottom[1], bottom[14])
    black = (bottom[0], bottom[15], top[1], top[14])
    high, low = statistics.median(white), statistics.median(black)
    if high - low < 64:
        return None
    tolerance = (high - low) / 4
    bits = []
    for a, b in zip(top, bottom):
        if abs(a - high) <= tolerance and abs(b - low) <= tolerance:
            bits.append(1)
        elif abs(a - low) <= tolerance and abs(b - high) <= tolerance:
            bits.append(0)
        else:
            return None
    if bits[:2] != [1, 0] or bits[-2:] != [0, 1]:
        return None
    return sum(b << i for i, b in enumerate(bits[2:-2]))


def bounds(n, fps, audio, c0, c1, q0, q1):
    """Signed audio lead past the marked frame's validity interval, in ms.

    For 1x playback project the IPC reading back to the BitBlt interval.
    This bounds call scheduling only. It cannot bound driver timestamp error
    or the delay between the desktop compositor and a physical display.
    """
    if not (all(map(math.isfinite, (n, fps, audio, c0, c1, q0, q1))) and
            fps > 0 and 0 <= n <= 4095 and n == int(n) and c0 <= c1 <= q0 <= q1):
        raise ValueError("Invalid marker or timestamps")
    start = n * 1000 / fps
    end = (n + 1) * 1000 / fps
    lo = audio + (c0 - q1)
    hi = audio + (c1 - q0)
    mid = (lo + hi) / 2
    gap = max(0, mid - end) + min(0, mid - start)
    minimum = max(0, lo - end) + min(0, hi - start)
    return gap, minimum, (hi - lo) / 2


def p95(values):
    ordered = sorted(values)
    return round(ordered[(95 * len(ordered) - 1) // 100], 3)


def summarize(rows, fps):
    if len(rows) < 20:
        raise ValueError("Insufficient paired samples")
    if any(b[0] < a[0] or b[1] < a[1] - 5 or b[2] <= a[-1] for a, b in zip(rows, rows[1:])):
        raise ValueError("Backward or overlapping observations")
    elapsed = rows[-1][2] - rows[0][2]
    for delta in (rows[-1][1] - rows[0][1], (rows[-1][0] - rows[0][0]) * 1000 / fps):
        if delta <= 0 or abs(elapsed - delta) > max(100, 0.05 * elapsed):
            raise ValueError("A clock stalled or playback was not at 1x")
    gaps, minimum, uncertainties = zip(*(bounds(n, fps, *times) for n, *times in rows))
    return dict(samples=len(rows), unique=len({r[0] for r in rows}),
                firstMarker=rows[0][0], lastMarker=rows[-1][0],
                signedMedianMs=round(statistics.median(gaps), 3),
                absoluteGapP95Ms=p95(map(abs, gaps)),
                absoluteGapMaxMs=round(max(map(abs, gaps)), 3),
                minimumGapP95Ms=p95(map(abs, minimum)),
                uncertaintyP95Ms=p95(uncertainties))


def present_timing(rows, fps):
    """Count the first Present entry per distinct consecutive marker."""
    times = []
    prev = last = None
    for at, n, _, _, readback in rows:
        if n < 0 or readback < 0 or (last is not None and at <= last):
            raise ValueError("Unreadable marker or nonmonotonic Present clock")
        if prev != n:
            if prev is not None and n != prev + 1:
                raise ValueError("Marker skipped or out of order")
            times.append(at)
            prev = n
        last = at
    if len(times) < 2:
        raise ValueError("Insufficient distinct frames")
    return dict(distinct=len(times), redraws=len(rows) - len(times),
                submitFps=round((len(times) - 1) * 1e9 / (times[-1] - times[0]), 3),
                firstIntervalMs=round((times[1] - times[0]) / 1e6, 3),
                steadySubmitFps=(round((len(times) - 2) * 1e9 / (times[-1] - times[1]), 3)
                                 if len(times) >= 3 else None),
                intervalErrorP95Ms=p95(abs((b - a) / 1e6 - 1000 / fps) for a, b in zip(times, times[1:])),
                readbackP95Ms=p95(r[-1] / 1000 for r in rows))


def reserve_timing(report):
    """Separate the original mpv avsync metric from effect and view counts."""
    seconds = report["seconds"]
    views, rendered, missed, _ = report["counts"]
    if not math.isfinite(seconds) or seconds <= 0 or min(views, rendered, missed) < 0:
        raise ValueError("Invalid reserve measurement")
    return dict(fps=report["fps"], effect=report.get("effect"), filtered=report.get("filtered"),
                viewFps=round(views / seconds, 3), views=views, rendered=rendered, missed=missed,
                verifiedDraws=report["delivery"][3] if "delivery" in report else None, drops=report["drops"],
                decoderDrops=report.get("decoderDrops"), internalAvP95Ms=report["avP95Ms"])


def read_json(file):
    return json.loads(file.read_text(encoding="utf-8-sig"))


def graph_drift(samples):
    """Compare elapsed graph-clock time against elapsed QPC, in milliseconds."""
    pairs = [(at, clock) for at, _, clock, _ in samples if clock >= 0]
    if len(pairs) < 2 or any(b[0] < a[0] or b[1] < a[1] for a, b in zip(pairs, pairs[1:])):
        raise ValueError("Missing or backward graph clock")
    origin, zero = pairs[0]
    elapsed = pairs[-1][0] - origin
    graph_ns = (pairs[-1][1] - zero) * 100
    if not elapsed / 2 < graph_ns < elapsed * 2:
        raise ValueError("Inconsistent QPC timebase or stalled graph clock")
    return round(max(abs((at - origin) - (clock - zero) * 100) for at, clock in pairs) / 1e6, 3)


def graph(folder, frequency):
    from prerender_pot import graph_result, graph_clock
    info = read_json(folder / "report.json")
    fps, seek = info["fps"], info["seek"]
    if info["mpv"] or not info["present"] or info.get("mode", "graph") != "graph":
        raise ValueError("Expected a PotPlayer graph capture with Present IDs")
    if (folder / "decoded.json").exists():
        events = read_json(folder / "decoded.json")
    else:
        if not frequency or frequency <= 0:
            raise ValueError("Supply the recording machine's --frequency for legacy QPC ticks")
        events = read_json(folder / "graph.json")
        for row in events:
            row[2] = row[2] * 1_000_000_000 // frequency
    rows = read_json(folder / "present.json")
    shown = [(at, marker if marker >= 0 else None) for at, marker, *_ in rows]
    result = graph_result(events, shown, 5 * fps, fps, seek)
    result.update(folder=folder.name, fps=fps, seek=seek, stopped=info.get("stopped"))
    result["complete"] &= (info["exitCode"] == 0 and not info["forced"] and info.get("stopped", True))
    if not result["complete"]:
        return result
    start = max(i for i, row in enumerate(events) if row[0] == 8)
    samples = [(r[2], r[6], r[8], r[10]) for r in events[start:] if r[0] == 11]
    final = [row for row in rows if row[0] >= samples[0][0]]
    result.update(present_timing(final, fps))
    result["graphQpcMaxDriftMs"] = graph_drift(samples)
    pos = [v for t, state, v in info.get("positionSamples", []) if t >= final[0][0] and state == 2]
    steps = [b - a for a, b in zip(pos, pos[1:]) if b > a]
    result["playerPositionStepMs"] = statistics.median(steps) if steps else None
    # Instrumentation delays the real call. Show sensitivity to that delay.
    result["afterReadbackClock"] = graph_clock(samples, [(r[0] + r[4] * 1000, r[1]) for r in final])
    if result["graphClock"]["samples"] < 2:
        raise ValueError("No usable graph clock")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(required=True, dest="command")
    pot = sub.add_parser("graph", help="PotPlayer marked folder or graph-results matrix JSON")
    pot.add_argument("path", type=Path)
    pot.add_argument("--frequency", type=int, help="Legacy QueryPerformanceFrequency in Hz")
    live = sub.add_parser("mpv", help="Start the isolated player and measure the visible test marker")
    live.add_argument("effect", choices=["face", "body"])
    live.add_argument("--fps", type=int, choices=[30, 60, 120], required=True)
    live.add_argument("--filter", action="store_true")
    live.add_argument("--seconds", type=int, choices=range(2, 11), default=5)
    live.add_argument("--samples", action="store_true", help="Also print numeric observations")
    logs = sub.add_parser("reserve", help="Existing mpv studio_reserve.py logs (internal clock only)")
    logs.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()
    if args.command == "mpv":
        from studio_av_live import run
        print(json.dumps(run(args)))
        return
    if args.command == "reserve":
        for file in args.files:
            lines = file.read_text(encoding="utf-8-sig").splitlines()
            reports = [json.loads(line[9:]) for line in lines if line.startswith("measured ")]
            if len(reports) != 1:
                parser.error(f"Expected one mpv measurement in {file.name}")
            result = reserve_timing(reports[0])
            result.update(file=file.name, traceback=any(line.startswith("Traceback") for line in lines))
            print(json.dumps(result))
        return
    if args.path.is_dir():
        folders = [args.path]
    else:
        folders = [args.path.parent / r["folder"] for r in read_json(args.path)]
    if not folders:
        parser.error("Empty graph matrix")
    passed = True
    for folder in folders:
        result = graph(folder, args.frequency)
        print(json.dumps(result))
        passed &= bool(result["complete"])
    if not passed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
