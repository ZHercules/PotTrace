"""VapourSynth diagnostic script. Never use video filenames or enumerate opaque properties."""
import json
import os
from pathlib import Path
import sys
import time

import vapoursynth as vs

case = Path(os.environ["POTTRACE_PP_PROBE"])
root = case.parents[2]
sys.path[:0] = [str(root / "native/PotTrace.Beauty"), str(root / "probes/DirectShowProbe")]
from prerender_pot import decode_marker
from StudioFrames import attach, timing
del sys.path[:2]
host = int(os.environ["POTTRACE_PP_HOST"])
ahead = int(os.environ["POTTRACE_PP_AHEAD"])
trace = (case / "events.jsonl").open("a", buffering=65536)
vs.register_on_destroy(trace.close)
trace.write(json.dumps(["open", container_fps, str(video_in)]) + "\n")


def observe(kind, n, f, status):
    now = time.perf_counter_ns()
    y = f[0]
    marker = decode_marker([y[8, 8 + i * 16] for i in range(12)], [y[24, 8 + i * 16] for i in range(12)])
    trace.write(json.dumps([kind, n, now, marker, *timing(f.props, host)]) + "\n")
    if n % 60 == 0:
        trace.flush()


attach(video_in, host, container_fps, ahead, observe, probe_only=True).set_output()
