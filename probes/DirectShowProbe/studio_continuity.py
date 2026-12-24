"""Measure adjacent frames of the controlled translation fixtures only."""
import math
import mmap
import statistics
import struct
import uuid

ROW = struct.Struct("<12q")
CAPACITY = 4096


def connect(env, body):
    key = uuid.uuid4().hex
    view = mmap.mmap(-1, 8 + ROW.size * CAPACITY, tagname="Local\\PotTrace.Continuity." + key)
    struct.pack_into("<ii", view, 0, 0, int(body))
    env["POTTRACE_CONTINUITY"] = key
    return view


def count(view):
    return struct.unpack_from("<i", view)[0]


def read(view, start=0):
    n = count(view)
    if not 0 <= start < n <= CAPACITY:
        raise RuntimeError("Missing or full continuity trace. Check diagnostic build and test marker.")
    return list(ROW.iter_unpack(view[8 + ROW.size * start:8 + ROW.size * n]))


def verified(result):
    # A trace without a matched control, or with failed marker alignment,
    # cannot substantiate a continuity comparison.
    return (not result["unaligned"] and result["still"]["pairs"] >= 10 and
            result["moving"]["pairs"] >= 10 and result["movingJoint"] >= 10)


def delivered(result, report):
    """The isolated mpv pan fixture has one continuously visible subject."""
    draws = report["delivery"]
    # Unmatched upload, conflicting proposals, no subject, or no receipt.
    # Reverified redraws are allowed. Sampling need not start at a frame boundary.
    return (not result["gaps"] and not result["switches"] and not report["counts"][2]
            and draws[3] > 0 and not any(draws[i] for i in (4, 5, 6, 8)))


def summarize(rows):
    def quantiles(values):
        a = sorted(values)
        return [round(a[math.ceil(p * len(a)) - 1], 3) for p in (.5, .95, .99, 1)] if a else []

    def center(row):
        return row[6] / row[3], row[7] / row[3]

    norm = statistics.median([r[3] for r in rows if r[2] >= 0 and r[3]] or [1])
    groups = {k: [] for k in ("still", "moving")}
    passes = {}
    switches = unaligned = gaps = reversals = moving_joint = 0
    previous = None
    for a, b in zip(rows, rows[1:]):
        prior, previous = previous, None
        if a[0] != b[0] or a[1]+1 != b[1]:
            gaps += 1
            continue
        if b[5] or a[2] < 0 or b[2] < 0:
            unaligned += 1
            continue
        if not a[3] or not b[3]:
            switches += bool(a[3]) != bool(b[3])
            continue
        group = "still" if a[2] == b[2] else "moving"
        if group == "moving":
            moving_joint += len(b) > 10 and b[9] == 2 and b[10] > 0
            # At equal subject position, a trailing effect tends to move
            # its center in opposite directions on the two passes.
            side = passes.setdefault((b[0], b[2]), ([], []))
            side[b[2] > a[2]].append(center(b)[0])
        signed = (b[3] - a[3]) * 100 / norm
        groups[group].append((abs(signed), b[4] * 100 / norm, math.dist(center(a), center(b))))
        if prior is not None and signed * prior < 0 and min(abs(prior), abs(signed)) >= 2:
            reversals += 1
        previous = signed

    bias = [abs(statistics.median(left) - statistics.median(right)) / 2
            for left, right in passes.values() if left and right]
    result = dict(frames=len(rows), gaps=gaps, unaligned=unaligned, switches=switches,
                  matchedPositions=len(bias), directionBiasPx=quantiles(bias), movingJoint=moving_joint,
                  twoAhead=sum(len(r) > 9 and r[9] == 2 for r in rows),
                  jointAdjusted=sum(len(r) > 10 and r[9] == 2 and r[10] > 0 for r in rows),
                  symmetric=sum(len(r) > 11 and r[11] and r[10] > 0 for r in rows),
                  reversals=reversals, medianEnergy=norm, percentiles=[50, 95, 99, 100])
    for k, triples in groups.items():
        result[k] = dict(pairs=len(triples), **{
            name: quantiles(t[i] for t in triples)
            for i, name in enumerate(("energyPct", "variationPct", "centroidPx"))})
    return result
