"""Windows integration probe for the Face8 + Makeup1 handshake. No player or saved face data."""
import argparse
import ctypes
import json
import mmap
import os
from pathlib import Path
import site
import statistics
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
site.addsitedir(str(ROOT / '.tools/python'))
import win32event
import imageio_ffmpeg
from PIL import Image, ImageOps

# These offsets are frozen by FaceChannel.h and MakeupChannel.h.
INPUT = 16664
JOB = INPUT + 384 * 384 * 7 + 4 * 468 * 8 + 16
TICKET = JOB + 616 + 8 + 136
NEUTRAL = 0x6565656565
WIDTH, HEIGHT = 384, 216
DATA = 688


def check(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def pictures(path, start, frames):
    if path is None:
        with Image.open(ROOT / '.tools/beauty-runtime/astronaut.png') as image:
            # Keep the original aspect ratio and the complete face.
            rgb = ImageOps.pad(image.convert('RGB'), (WIDTH, HEIGHT)).tobytes()
        for _ in range(frames):
            yield rgb
        return
    check(path.is_file(), 'Need a local test clip')
    args = [imageio_ffmpeg.get_ffmpeg_exe(), '-nostdin', '-v', 'error', '-ss', str(start),
            '-i', str(path.resolve()), '-vf', 'scale=384:216:flags=area', '-frames:v', str(frames),
            '-fps_mode', 'passthrough', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-']
    with subprocess.Popen(args, stdout=subprocess.PIPE) as decoder:
        try:
            for _ in range(frames):
                rgb = decoder.stdout.read(WIDTH * HEIGHT * 3)
                check(len(rgb) == WIDTH * HEIGHT * 3, 'Test clip ended early')
                yield rgb
            check(not decoder.wait(5), 'Decoder failed')
        finally:
            if decoder.poll() is None:
                decoder.terminate()


def probe(args):
    kernel = ctypes.windll.kernel32
    kernel.GetTickCount64.restype = ctypes.c_ulonglong
    times = (ctypes.c_longlong * 4)()
    check(kernel.GetProcessTimes(ctypes.c_void_p(-1), *[ctypes.byref(times, i) for i in range(0, 32, 8)]),
          'Process clock unavailable')
    pid = os.getpid()
    name = f'Local\\PotTrace.Face8.{pid}.{times[0]}'
    events = [win32event.CreateEvent(None, False, False, name + '.' + part) for part in ('in', 'out', 'idle')]
    request, done, _ = events
    with mmap.mmap(-1, 2_000_000, tagname=name) as channel, \
            mmap.mmap(-1, 3 * 1024 * 1024, tagname=name + '.Makeup1') as paint:
        def put(offset, value, fmt='i'):
            struct.pack_into('<' + fmt, channel, offset, value)

        def get(offset):
            return struct.unpack_from('<i', channel, offset)[0]

        def heartbeat():
            put(8, kernel.GetTickCount64(), 'q')

        put(0, times[0], 'q')
        put(88, pid)
        put(92, int(args.video is None))  # Hold one verified fit while flipping its finish.
        put(15904, 1, 'q')
        put(JOB + 4, 64)  # Retain the neutral fit for decoded-frame replay.
        struct.pack_into('<4i', paint, 0, 0x31554D50, 1, 256, pid)
        heartbeat()
        cmd = [ROOT / 'out/beauty/Release/PotTrace.FaceHost.exe', str(pid), str(pid), ROOT / '.tools/beauty-runtime']
        source = pictures(args.video, args.start, args.frames)
        sample = None
        costs, sizes, lips, faces, empty, failed = [], [], [], [], 0, 0
        with subprocess.Popen(cmd) as host:
            try:
                deadline = time.monotonic() + 15
                while get(44) != 1:
                    check(time.monotonic() < deadline and host.poll() is None, 'Host did not start')
                    heartbeat()
                    time.sleep(.02)
                check(struct.unpack_from('<i', paint, 16)[0] == host.pid, 'Wrong host generation')
                for i, rgb in enumerate(source, 1):
                    rev = i if not args.video else 1
                    packed = NEUTRAL + (args.slim << 24)
                    put(32, packed + (rev << 41), 'q')
                    put(128, rev)
                    put(JOB, rev)
                    mask = args.mask if args.video else (1, 1, 63, 0)[(i - 1) % 4]
                    struct.pack_into('<ii', paint, 32, rev, mask)
                    for layer in range(6):
                        active = mask & (1 << layer)
                        amount = (-100 if not args.video and i % 4 == 2 else 100) if active else 0
                        struct.pack_into('<iIIBBBB', paint, 48 + 16 * layer, amount, 0xb45362, 0, 0, 0, 45, 0)
                    paint[256:352] = paint[48:144]
                    struct.pack_into('<i', paint, 352, rev)
                    struct.pack_into('<3i', channel, 64, i, WIDTH, HEIGHT)
                    struct.pack_into('<iiiqqq', channel, TICKET + 4, i, i - 1, 60, (i - 1) * 1000 // 60 + 1, -7, packed)
                    channel[INPUT:INPUT + len(rgb)] = rgb
                    heartbeat()
                    t = time.perf_counter()
                    put(80, 1)
                    win32event.SetEvent(request)
                    check(win32event.WaitForSingleObject(done, 2000) == 0 and get(76) == i, 'Stale result')
                    costs.append((time.perf_counter() - t) * 1000)
                    frame, version, count = struct.unpack_from('<iii', paint, 356)
                    ready = get(80) == 2
                    empty += get(80) == 4
                    failed += get(80) not in (2, 4)
                    if mask and ready:
                        check((frame, version) == (i, rev) and paint[368:464] == paint[256:352], 'Torn paint packet')
                    else:
                        check((frame, version, count) == (0, 0, 0), 'Stale tiles after bypass')
                    sizes.append(count * 4)
                    check(0 <= count <= 655360, 'Tile overflow')
                    for base, target, planes in ((464, lips, 1), (576, faces, 2)):
                        visible = 0
                        for person in range(4):
                            w, h, at = struct.unpack_from('<3I', paint, base + 28 * person + 16)
                            check(at + w * h * planes <= count, 'Bad tile offset')
                            visible += bool(w * h)
                        target.append(visible)
                    if not args.video:
                        check(not failed and (mask == 0 or lips[-1] == 1) and (mask != 63 or faces[-1] == 1),
                              f'Missing static fixture coverage at {i}, state {get(80)}')
                        if mask == 1:
                            pixels = paint[DATA:DATA + count * 4]
                            check(any(pixels[::4]), 'No lipstick on the fixture')
                            if i % 4 == 1:
                                sample = pixels
                            else:
                                check(sample == pixels, 'Signed recolor changed the static mask')
            finally:
                put(44, 0)
                win32event.SetEvent(request)
                source.close()
                try:
                    host.wait(10)
                except subprocess.TimeoutExpired:
                    host.kill()
                    raise
        check(host.returncode == 0, 'Host returned a failure')
        print(json.dumps(dict(frames=len(costs), empty=empty, failures=failed,
                              lip_frames=sum(bool(n) for n in lips), multi_lip=sum(n >= 2 for n in lips),
                              face_frames=sum(bool(n) for n in faces), peak_mask_bytes=max(sizes),
                              median_ms=round(statistics.median(costs), 2),
                              p95_ms=round(sorted(costs)[int(.95 * (len(costs) - 1))], 2))))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--video', type=Path, help='Local 16:9 60 fps sample, decoded to FaceHost input')
    parser.add_argument('--start', type=float, default=0)
    parser.add_argument('--frames', type=int, default=12)
    parser.add_argument('--mask', type=int, choices=(0, 1, 63), default=63)
    parser.add_argument('--slim', type=int, choices=(0, 100), default=0)
    options = parser.parse_args()
    check(options.frames >= 4 and options.start >= 0, 'Use at least four frames and a positive time or zero')
    probe(options)
