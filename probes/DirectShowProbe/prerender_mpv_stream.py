"""Exercise a forward-only VS clip without any rendering or Studio model.

Use only the isolated 36-second lossless fixtures created by studio_reserve.
The host invokes this same file as a VapourSynth script. Keep only frame
numbers and counters. No image is copied out of the filter.
"""
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def attach_probe(source, fps):
    import vapoursynth as vs
    sys.path.insert(0, str(ROOT / "native/PotTrace.Beauty"))
    from StudioFrames import attach
    sys.path.pop(0)
    trace = Path(os.environ["POTTRACE_FRAME_AUDIT"]).open("x", buffering=1)
    vs.register_on_destroy(trace.close)

    def observe(kind, n, frame, status):
        trace.write(f"{kind} {n}\n")

    attach(source, 2, fps, int(os.environ["POTTRACE_TEST_DEPTH"]), observe, probe_only=True).set_output()


def run():
    import argparse
    import json
    import re
    import subprocess
    import tempfile
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("effect", choices=["body", "face"])
    parser.add_argument("--depth", type=int, choices=range(61), default=50)
    parser.add_argument("--buffer", type=int, choices=range(2, 63))
    args = parser.parse_args()
    if args.buffer is None:
        args.buffer = args.depth + 2
    if args.buffer < args.depth + 2:
        parser.error("mpv must retain the full lookahead plus two frames")
    out = (ROOT / "out").resolve()
    base = Path((out / "motion/players/mpv.txt").read_text(encoding="utf-8-sig").strip()).resolve(strict=True)
    movie = base / f"keys_lossless_keys_{args.effect}120.mp4"
    if not (base.parent == out and re.fullmatch("pp-private-[a-f0-9]{32}", base.name)
            and (base / "app/mpv.id").is_file() and movie.resolve(strict=True) == movie
            and (base / "mpv.exe").resolve(strict=True).parent == base):
        raise ValueError("Expected isolated local fixture")
    runtime = out / "prerender-pp/r70"
    if not (runtime / "VSScript.dll").is_file():
        raise FileNotFoundError("Missing workspace VSScript runtime")
    env = dict(os.environ, PATH=str(runtime) + ";" + os.environ["PATH"])
    script = "../../probes/DirectShowProbe/prerender_mpv_stream.py"
    vf = f"--vf=vapoursynth={script}:buffered-frames={args.buffer}:concurrent-frames=1"
    with tempfile.TemporaryDirectory(dir=out / "prerender") as temp:
        trace = Path(temp) / "events"
        env.update(POTTRACE_FRAME_AUDIT=str(trace), POTTRACE_TEST_DEPTH=str(args.depth))
        result = subprocess.run([base / "mpv.exe", "--no-config", "--no-resume-playback",
                                 "--no-save-position-on-quit", "--vo=null", "--no-audio", "--idle=no",
                                 "--untimed", "--no-osc", "--hwdec=no", "--no-terminal", vf, "--", movie],
                                cwd=base, env=env, timeout=60)
        rows = trace.read_text().splitlines() if trace.exists() else []
    counts = {"input": 0, "output": 0}
    peak = 0
    valid = True
    for row in rows:
        kind, number = row.split()
        valid &= int(number) == counts[kind]
        counts[kind] += 1
        peak = max(peak, counts["input"] - counts["output"] - 1)
    valid &= (result.returncode == 0 and counts["input"] == counts["output"] == 36*120
              and peak == min(58, args.depth))
    print(json.dumps(dict(**vars(args), **counts, lead=peak, exitCode=result.returncode, passed=valid)))
    return 0 if valid else 1


if "video_in" in globals():
    attach_probe(video_in, container_fps)
elif __name__ == "__main__":
    sys.exit(run())
