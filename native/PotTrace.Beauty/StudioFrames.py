"""Studio's YUV420P8 bridge. Only consumes the host's video_in."""
import ctypes as ct
import math
import os
from pathlib import Path
import threading


def timing(props, host):
    """PotPlayer 1.7.23172 reports segment PTS here. mpv 0.42 reports duration."""
    num = props.get("_DurationNum")
    den = props.get("_DurationDen")
    if not isinstance(num, int) or not isinstance(den, int) or num < 0 or den <= 0:
        return -1, 0
    us = (num * 1_000_000 + den // 2) // den
    if us >= 1 << 63:
        return -1, 0
    return (us, 0) if host == 1 else (-1, us)


def color_format(props, height, verified_sdr=False, mpv_profile=None):
    """mpv omits _Transfer. Only fill gaps from the player's checked SDR profile."""
    matrices = {props.get(k) for k in ("_Matrix", "_ColorSpace")} - {None, 2}
    color_range = props.get("_ColorRange", 1 if verified_sdr else None)
    if mpv_profile:
        matrix, full = mpv_profile
        # BT.470BG and SMPTE 170M use the same BT.601 coefficients.
        if matrices and not matrices.issubset({1} if matrix == 1 else {5, 6}):
            return None
        if color_range is not None and color_range != 1 - full:
            return None
        color_range = 1 - full
        matrices = {matrix}
    if not matrices and verified_sdr:
        matrices = {1 if height >= 720 else 6}
    if len(matrices) != 1 or not matrices.issubset({1, 5, 6}):
        return None
    transfer = props.get("_Transfer")
    if (color_range not in (0, 1) or props.get("_FieldBased", 0 if verified_sdr else None) != 0
            or props.get("_Primaries") not in (None, 1, 2, 5, 6)
            or (transfer not in (1, 4, 5, 6, 13) and not ((verified_sdr or mpv_profile) and transfer in (None, 2)))):
        return None
    return matrices.pop(), int(color_range == 0)


def mpv_plan(fps):
    """One in-flight request. Keep both the current frame and handoff in mpv."""
    if not 15 <= fps <= 120:
        return 0, 0
    # Ceiling only. The native worker requests a smaller window until
    # measured production jitter justifies additional originals.
    depth = min(60, int(fps * .75), math.ceil(fps * .5) + int(fps * .15) + 2)
    return depth, depth + 2


def matched_window(fps, ahead, buffered):
    # Keeping a VS reference does not keep all of mpv's native frame
    # attributes alive. Never let the host evict the frame being returned.
    if 0 < ahead <= mpv_plan(fps)[0] and ahead + 2 <= buffered <= 62:
        return ahead
    return 0


def mpv_options(fps, data):
    # vf_vapoursynth hands user-data to VSScript as UTF-8. Never trust a
    # larger window than the one negotiated with this particular filter.
    if isinstance(data, bytes):
        data = data.decode("ascii", errors="replace")
    parts = data.split("-") if isinstance(data, str) else []
    if (len(parts) != 4 or parts[0] != "pottrace1" or not parts[1].isascii()
            or not parts[1].isdecimal() or len(parts[1]) > 2
            or parts[2] not in ("1", "6") or parts[3] not in ("0", "1")):
        return 0, None
    buffered = int(parts[1])
    ahead = matched_window(fps, min(mpv_plan(fps)[0], buffered - 2), buffered)
    return ahead, (int(parts[2]), int(parts[3])) if ahead else None


def read_limit(n, fed, ahead, window, length):
    return min(n + min(ahead, max(0, window)), fed + 2, length - 1)


_TAGS = ("_ColorSpace", "_Matrix", "_ColorRange", "_Transfer", "_Primaries", "_FieldBased",
         "_ChromaLocation", "_SARNum", "_SARDen")


def compatible(previous, props):
    return all(previous.get(k) == props.get(k) for k in _TAGS)


class _Clock:
    """Keep the exact input timing until the associated output request."""
    def __init__(self, host):
        self.host = host
        self.reset()

    def reset(self):
        self.pending = {}
        self.next_pts = 0

    def input(self, n, stamp):
        pts, duration = stamp
        if self.host == 2:
            # mpv owns the segment offset. Losing a duration makes further
            # relative timestamps unknown until a fresh stream boundary.
            pts = self.next_pts
            self.next_pts = pts + duration if pts >= 0 and duration > 0 and pts + duration < 1 << 63 else -1
        self.pending[n] = stamp, (pts, duration)
        return pts, duration

    def output(self, n, stamp):
        expected, clock = self.pending.pop(n, (None, None))
        if expected != stamp:
            self.reset()
            return None
        return clock


class _Renderer:
    def __init__(self, width, height, fps, host):
        self.handle = None
        self.args = width, height, fps, host
        # LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32
        dll = ct.CDLL(str(Path(__file__).resolve().with_name("PotTrace.Render.dll")), winmode=0x900)
        self.dll = dll
        dll.PTCreate.argtypes = ct.c_int, ct.c_int, ct.c_double, ct.c_int
        dll.PTCreate.restype = ct.c_void_p
        dll.PTDestroy.argtypes = (ct.c_void_p,)
        dll.PTDestroy.restype = None
        dll.PTWindow.argtypes = (ct.c_void_p,)
        dll.PTWindow.restype = ct.c_int
        dll.PTFormat.argtypes = ct.c_void_p, ct.c_int, ct.c_int
        dll.PTFormat.restype = ct.c_int
        for fn in (dll.PTBorrowedInputV2, dll.PTOutput):
            fn.argtypes = (ct.c_void_p,) + (ct.c_int64,) * 3 + (ct.c_void_p, ct.c_int) * 3
            fn.restype = ct.c_int
        self.reset()

    def reset(self):
        self.close()
        self.handle = self.dll.PTCreate(*self.args)
        self.configured = None

    def configure(self, profile):
        if self.configured is None:
            self.configured = profile if self.handle and self.dll.PTFormat(self.handle, *profile) == 1 else False
        return self.configured == profile

    def window(self):
        return self.dll.PTWindow(self.handle) if self.handle else 0

    def close(self):
        if self.handle:
            handle, self.handle = self.handle, None
            self.dll.PTDestroy(handle)

    def transfer(self, n, f, clock, delivery=False):
        if not self.handle:
            return 0
        planes = tuple(x for i in range(3) for x in (f.get_read_ptr(i), f.get_stride(i)))
        fn = self.dll.PTOutput if delivery else self.dll.PTBorrowedInputV2
        return fn(self.handle, n, *clock, *planes)


class _Frames:
    def __init__(self, source, host, renderer, ahead, observe, verified_sdr, error_type, mpv_profile=None):
        self.source = source
        self.host = host
        self.renderer = renderer
        self.ahead = ahead
        self.observe = observe
        self.lock = threading.Lock()
        self.last = self.fed = -1
        self.end = False
        self.clock = _Clock(host)
        self.accepted = set()
        self.verified_sdr = verified_sdr
        self.mpv_profile = mpv_profile
        self.error_type = error_type
        self.profile = None
        self.held = {}
        self.closed = False

    def close(self):
        with self.lock:
            self.closed = True
            if self.renderer:
                self.renderer.close()
            self.held.clear()

    def fetch(self, n):
        if n not in self.held:
            self.held[n] = self.source.get_frame(n)
        return self.held[n]

    def forward(self, n, f):
        # One request in flight. The blank clip only schedules callbacks.
        # Return the untouched player frame even after cancelling the job.
        if not self.lock.acquire(blocking=False):
            return self.source.get_frame(n)
        try:
            if self.closed:
                return self.source.get_frame(n)
            if n != self.last + 1:
                self.reset(n)
                self.held.clear()
            original = self.fetch(n)
            result = self._select(n, original)
            del self.held[n]
            return result
        finally:
            self.lock.release()

    def reset(self, n, keep_renderer=False):
        if self.renderer and not keep_renderer:
            self.renderer.reset()
        self.end = False
        self.fed = n - 1
        self.clock.reset()
        self.accepted.clear()
        self.profile = None

    def valid(self, f):
        profile = color_format(f.props, f.height, self.verified_sdr, self.mpv_profile)
        return (profile is not None and timing(f.props, self.host)[1] > 0
                and (self.profile is None or compatible(self.profile, f.props))
                and self.renderer.configure(profile))

    def feed(self, n, f):
        clock = self.clock.input(n, timing(f.props, self.host))
        status = 0
        if self.renderer:
            if self.profile is None:
                self.profile = {k: f.props.get(k) for k in _TAGS}
            status = self.renderer.transfer(n, f, clock)
            if status > 0:
                self.accepted.add(n)
        self.fed = n
        if self.observe:
            self.observe("input", n, f, status)

    def select(self, n, f):
        # One player request at a time. Never guess an identity after a jump,
        # and never wait for a competing output callback.
        if not self.lock.acquire(blocking=False):
            return f
        try:
            return f if self.closed else self._select(n, f)
        finally:
            self.lock.release()

    def _select(self, n, f):
        if self.last + 1 != n:
            self.reset(n)
        self.last = n
        if self.renderer and (not self.valid(f) or not self.renderer.window()):
            if self.profile is not None:
                self.reset(n + 1)
            return f
        if self.fed < n:
            self.feed(n, f)
        clock = self.clock.output(n, timing(f.props, self.host))
        if clock is None:
            self.reset(n + 1)
            return f
        # Keep a single reference for each decoded original through
        # delivery. Grow by at most one extra frame per callback.
        # A failed optional request must not trim the remaining tail.
        window = self.ahead
        if self.renderer:
            window = self.renderer.window() if n in self.accepted else 0
        limit = read_limit(n, self.fed, self.ahead, window, self.source.num_frames)
        # Hand the first picture to mpv before asking it to decode more.
        # Its output graph may still be negotiating the first frame.
        if self.host == 2 and n == 0:
            limit = 0
        while self.fed < limit and not self.end:
            try:
                future = self.fetch(self.fed + 1)
            except (self.error_type, IndexError):
                self.end = True
                break
            if self.renderer and (not self.valid(future) or not self.renderer.window()):
                # A transient unbind or a format boundary is not EOF. Keep
                # the fetched original and retry it on the next callback.
                break
            self.feed(self.fed + 1, future)
            if self.renderer and (self.fed not in self.accepted or self.fed >= n + self.renderer.window()):
                break
        result, status = f, 0
        if n in self.accepted and self.renderer.window() > 0:
            status = self.renderer.transfer(n, f, clock, delivery=True)
            if status < 0:
                # The native stream owns the overload latch. Do not
                # recreate it or discard the already-read originals.
                self.reset(n + 1, keep_renderer=True)
        self.accepted.discard(n)
        if self.observe:
            self.observe("output", n, result, status)
        return result


def attach(source, host, fps, ahead=0, observe=None, probe_only=False, verified_sdr=False, mpv_profile=None):
    """Host 1 is PotPlayer, host 2 is mpv. Empty or unsupported inputs pass through."""
    import vapoursynth as vs

    if (host not in (1, 2) or not source.format or source.format.id != vs.YUV420P8
            or not source.width or not source.height or not math.isfinite(fps) or fps <= 0):
        return source
    # PotPlayer's input is a live stream. A future frame as a dependency
    # can hang teardown and loses the last pictures when the stream drains.
    ahead = min(max(0, ahead), 60, int(fps * .75)) if host == 2 else 0
    renderer = None
    if not probe_only:
        if not ahead:
            return source
        try:
            renderer = _Renderer(source.width, source.height, fps, host)
        except (OSError, AttributeError):
            return source
        if not renderer.handle:
            return source
    frames = _Frames(source, host, renderer, ahead, observe, verified_sdr, vs.Error, mpv_profile)
    if host == 2 and ahead:
        vs.register_on_destroy(frames.close)
        schedule = source.std.BlankClip(keep=True)
        output = schedule.std.ModifyFrame(clips=schedule, selector=frames.forward)
        # Keep only the references owned by this forward-only adapter.
        source.std.SetVideoCache(mode=0)
        output.std.SetVideoCache(mode=0)
        return output
    return source.std.ModifyFrame(clips=source, selector=frames.select)


if "video_in" in globals():
    _data = globals().get("user_data")
    _window, _profile = mpv_options(container_fps, _data)
    _fixture = False
    if not _data:
        # Legacy isolated probes explicitly pass --vf without user-data.
        _ahead = os.environ.get("POTTRACE_PRERENDER_AHEAD", "0")
        _buffered = os.environ.get("POTTRACE_PRERENDER_BUFFER", "0")
        _window = matched_window(container_fps, *(int(x) if x.isdecimal() and len(x)<3 else 0
                                                 for x in (_ahead, _buffered)))
        _fixture = os.environ.get("POTTRACE_VERIFIED_SDR_FIXTURE") == "1"
    attach(video_in, 2, container_fps, _window, verified_sdr=_fixture, mpv_profile=_profile).set_output()
