"""Calibration experiment. A positive signal never authorizes installation."""
import hashlib
import math
import os
from dataclasses import asdict, dataclass
import re
import tempfile
import time


def check_target(root, player, descriptor, current_sid):
    source = descriptor.get('source_sid')
    for sid in (source, current_sid):
        if not isinstance(sid, str) or not re.fullmatch(r'S-1-5-21-(?:[1-9][0-9]*-){3}[1-9][0-9]*', sid):
            raise ValueError('missing Windows account identity')
    if current_sid == source:
        raise ValueError('a separate Windows user is required')
    if descriptor.get('renderer') != 15:
        raise ValueError('expected the D3D11 source profile')
    root, player = root.resolve(), player.resolve()
    if player == root or not player.is_relative_to(root):
        raise ValueError('disposable player under out/ required')
    if (player/'PotPlayerMini64.ini').exists():
        raise ValueError('registry mode required')
    for name in ('PotPlayerMini64.exe','PotPlayer64.dll'):
        path = player / name
        if (not path.is_file() or path.resolve().parent != player or
                hashlib.sha256(path.read_bytes()).hexdigest() != descriptor['hashes'].get(name)):
            raise ValueError('source and fixture binary mismatch')
    return player/'PotPlayerMini64.exe'


class ProbeShader:
    """Only this experiment's synthetic signal zone changes. No frame storage."""
    def __init__(self, path):
        self.path = path
        self.last = self.source(0)
        with path.open('xb') as stream:
            stream.write(self.last)

    @staticmethod
    def source(level):
        if type(level) is not int or not 0 <= level <= 120:
            raise ValueError('unsafe probe level')
        return f"""// PotTraceCalibration=ps_3_0
sampler s0 : register(s0);
float4 main(float2 uv : TEXCOORD0) : COLOR {{
    float4 color = tex2D(s0,uv);
    if (uv.x > 0.25 && uv.x < 0.4375 && uv.y > 0.55556 && uv.y < 0.74074)
        color.rgb = saturate(color.rgb + {level}.0 / 255.0);
    return color;
}}
""".encode('ascii')

    def write(self, level):
        content = self.source(level)
        if self.path.is_symlink() or self.path.read_bytes() != self.last:
            raise ValueError('probe file changed outside this run')
        with tempfile.NamedTemporaryFile(dir=self.path.parent, delete=False) as tmp:
            tmp.write(content)
        try:
            os.replace(tmp.name, self.path)
            self.last = content
        finally:
            if os.path.exists(tmp.name):
                os.unlink(tmp.name)

    def remove(self):
        if not self.path.is_symlink() and self.path.read_bytes() == self.last:
            self.path.unlink()
        else:
            raise ValueError('probe file changed, retained for manual review')


@dataclass(frozen=True)
class Sample:
    state: int
    position: int
    frame: int
    delta: int


def measure(mode, send, sample, rows, *, hold=10, now=time.perf_counter, sleep=time.sleep):
    """Measure actual observations, never command responses. Times in seconds."""
    if mode not in ('paused', 'playing') or hold not in (10, 60):
        raise ValueError('invalid scenario')
    paused = mode == 'paused'
    start = frame_changed = position_changed = now()
    baseline = sample()
    previous = baseline
    if baseline.state != (1 if paused else 2) or baseline.position < 0 or abs(baseline.delta) > 5:
        raise ValueError('invalid player baseline')

    def observe(phase, level, sent):
        nonlocal previous, frame_changed, position_changed
        current = sample()
        at = now()
        rows.append(dict(phase=phase, expected=level, at_ms=round((at-start)*1000, 3),
                         elapsed_ms=round((at-sent)*1000, 3), **asdict(current)))
        if current.state != baseline.state:
            raise ValueError('playback state changed')
        if paused and (current.frame != baseline.frame or current.position != baseline.position):
            raise ValueError('paused frame or clock changed')
        if current.frame < previous.frame or current.position < previous.position:
            raise ValueError('playback restarted or jumped backwards')
        if not paused:
            if current.frame != previous.frame:
                frame_changed = at
            if current.position != previous.position:
                position_changed = at
            if at - min(frame_changed, position_changed) > .5:
                raise ValueError('video or clock stalled during calibration')
        previous = current
        return abs(current.delta-level) <= 6

    observe('baseline', 0, start)
    if paused:
        until = now()+hold
        while now() < until:
            sleep(min(.25, until-now()))
            if not observe('hold', 0, start):
                raise ValueError('original changed during hold')

    def settle(level, phase):
        sent = now()
        send(level)
        while True:
            matched = observe(phase, level, sent)
            ms = (now()-sent)*1000
            if ms > 300:
                raise ValueError('no matching visible response within 300 ms')
            if matched:
                return ms
            sleep(.003)

    # Separate step response from throughput. Each step differs from its predecessor.
    delays = [settle(level,'step') for level in (32, 96, 64, 0)*25]
    p95 = sorted(delays)[math.ceil(.95*len(delays))-1]
    if p95 > 100:
        raise ValueError('step p95 exceeded 100 ms')
    seen = []
    started = now()
    last = 0
    for index,level in enumerate((32,96,64,0)*10):
        due = started + .05*index
        sleep(max(0, due-now()))
        sent = now()
        if sent-due > .025:
            raise ValueError('unable to sustain 20 inputs/s')
        send(level)
        while True:
            matched = observe('drag',level,sent)
            if matched and level != last:
                seen.append(now()-started)
                last = level
                break
            if now() >= due + .045:
                break
            sleep(.002)
    # End on a non-zero value before measuring the actual release to zero.
    settle(96, 'comparison')
    final_ms = settle(0, 'release')
    if final_ms > 150:
        raise ValueError('release exceeded 150 ms')
    for _ in range(3):
        sleep(.04)
        if not observe('restored',0,start):
            raise ValueError('late result replaced original')
    if min(sum(i <= t < i+1 for t in seen) for i in (0,1)) < 10:
        raise ValueError('fewer than 10 visible changes in one second')
    if not paused and (previous.position - baseline.position < 1500 or previous.frame - baseline.frame < 30):
        raise ValueError('playing signal did not advance')
    return dict(signal_passed=True, settled=len(delays), p95_ms=round(p95,3),
                visible_hz=len(seen)/2, release_ms=round(final_ms,3), deployment_eligible=False)
