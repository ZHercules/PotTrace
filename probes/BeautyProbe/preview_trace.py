"""Recheck numeric observations of the SDR test panel, independent of its UI.

The lift-only run starts above zero, drags through nonzero values, ends
at 100, holds and resets to 0. All times except steps are monotonic seconds.
The two green levels are calibrated against the flat patch of the fixture.
"""
import json
import sys
from itertools import pairwise
from math import isfinite
from pathlib import Path


def verify(trace, *, original=133, final=156):
    start, release, reset = (trace[k] for k in ('start', 'release', 'reset'))
    frames, clocks, steps = trace['samples'], trace['clocks'], trace['steps']
    if not start < release < reset or not steps or not all(0 < t <= 1000 for t in steps):
        raise ValueError('missing or slow step response')
    for series in (frames, clocks):
        if (not series or series[0][0] > start + .1 or series[-1][0] < reset + .1
                or any(not all(map(isfinite, row)) for row in series)
                or any(not 0 < b[0]-a[0] <= .1 for a, b in pairwise(series))):
            raise ValueError('incomplete observation interval')

    states = {state for _, state, _ in clocks}
    for series, index in ((frames, 1), (clocks, 2)):
        values = [row[index] for row in series]
        if states == {1}:
            if len(set(values)) != 1:
                raise ValueError('paused frame or clock changed')
        elif states == {2}:
            if values[-1] <= values[0] or any(b < a for a, b in pairwise(values)):
                raise ValueError('playback stopped or moved backwards')
        else:
            raise ValueError('unexpected playback state')

    if any(g <= original or g > final for t, _, g in frames if t < reset):
        raise ValueError('unexpected original or out-of-range sample during nonzero adjustment')
    changes = [b[0] for a, b in pairwise(frames) if start <= b[0] < release and a[2] != b[2]]
    gap = max(b-a for a, b in pairwise([start, *changes, release]))
    if not changes or gap > 1:
        raise ValueError('no visible updates for a second during drag')

    def settle(begin, end, expected):
        first = next((t for t, _, g in frames if begin <= t < end and g == expected), None)
        if first is None or first-begin > 1 or end-first < .1:
            raise ValueError('missing stable response within one second')
        if any(g != expected for t, _, g in frames if first <= t < end):
            raise ValueError('stale result after release or reset')
        return round((first-begin)*1000, 2)

    return dict(samples=len(frames), updates=len(changes), max_step_ms=max(steps),
                max_gap_ms=round(gap*1000, 2), final_ms=settle(release, reset, final),
                reset_ms=settle(reset, frames[-1][0]+1e-6, original))


if __name__ == '__main__':
    if not sys.argv[1:]:
        raise SystemExit('Pass one or more numeric trace JSON files')
    for path in map(Path, sys.argv[1:]):
        print(path.name, json.dumps(verify(json.loads(path.read_text(encoding='utf-8')))))
