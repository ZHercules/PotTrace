"""Run with the isolated VapourSynth interpreter."""
import sys
import unittest
import threading
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'native/PotTrace.Beauty'))
import StudioFrames as frames
import vapoursynth as vs


class DeliveryTests(unittest.TestCase):
    def test_mpv_data_matches_the_host_buffer_including_the_handoff(self):
        for fps, capacity in ((30, 23), (60, 43), (120, 62)):
            data = f"pottrace1-{capacity}-6-0"
            for value in (data, data.encode()):
                self.assertEqual(frames.mpv_options(fps, value), (capacity - 2, (6, 0)))
        self.assertEqual(frames.mpv_options(120, "pottrace1-23-1-1"), (21, (1, 1)))
        self.assertEqual(frames.mpv_options(30, "pottrace1-62-1-1"), (21, (1, 1)))
        for invalid in (None, b"", "pottrace1-23-9-0", "pottrace1-23-6-2", "pottrace1-63-6-0",
                        "pottrace1-2-6-0", "pottrace1-23-1-0-extra", b"pottrace1-\xff-1-1"):
            self.assertEqual(frames.mpv_options(30, invalid), (0, None))

    def test_mpv_profile_fills_missing_tags_without_overriding_frame_evidence(self):
        def profile(**props):
            return frames.color_format({"_FieldBased": 0, **props}, 360, mpv_profile=(1, 1))
        self.assertEqual(profile(), (1, 1))
        self.assertEqual(profile(_ColorSpace=1, _ColorRange=0), (1, 1))
        for invalid in ({"_Transfer": 16}, {"_Transfer": 18}, {"_ColorRange": 1}, {"_FieldBased": 2},
                        {"_Primaries": 9}, {"_ColorSpace": 6}, {"_Matrix": 9}):
            self.assertIsNone(profile(**invalid))
        self.assertIsNone(frames.color_format({}, 720, mpv_profile=(1, 1)))

    def test_window_lost_during_prefetch_is_not_end_of_clip(self):
        clip = vs.core.std.BlankClip(width=160, height=90, length=24, format=vs.YUV420P8)

        class Transient:
            stop = False
            def configure(self, profile):
                return True
            def window(self):
                if self.stop:
                    self.stop = False
                    return 0
                return 6
            def transfer(self, n, f, clock, delivery=False):
                return 1
            def reset(self):
                pass

        renderer = Transient()
        class Source:
            num_frames = clip.num_frames
            def get_frame(self, n):
                if n == 5:
                    renderer.stop = True
                return clip.get_frame(n)

        stream = frames._Frames(Source(), 2, renderer, 6, None, True, vs.Error)
        for n in range(15):
            stream.forward(n, None)
        self.assertEqual(stream.fed, 20)

    def test_close_cannot_release_borrowed_frames_during_callback(self):
        clip = vs.core.std.BlankClip(width=160, height=90, length=3, format=vs.YUV420P8)
        entered = threading.Event()
        finish = threading.Event()
        closed = threading.Event()
        def observe(kind, n, frame, status):
            if kind == 'output':
                entered.set()
                finish.wait(2)
        f = frames._Frames(clip, 2, None, 1, observe, True, vs.Error)
        worker = threading.Thread(target=f.forward, args=(0, None))
        worker.start()
        self.assertTrue(entered.wait(1))
        shutdown = threading.Thread(target=lambda: (f.close(), closed.set()))
        shutdown.start()
        try:
            self.assertFalse(closed.wait(.1))
        finally:
            finish.set()
            worker.join()
            shutdown.join()
        self.assertTrue(closed.is_set())
        self.assertFalse(f.held)

    def test_overload_returns_held_originals_without_restart(self):
        clip = vs.core.std.BlankClip(width=160, height=90, length=16, format=vs.YUV420P8)
        def number(n, f):
            result = f.copy()
            result[0][0, 0] = 31+n
            result.props._DurationNum = 1
            result.props._DurationDen = 30
            return result

        class Limited:
            active = True
            def configure(self, profile):
                return True
            def window(self):
                return 6 if self.active else 0
            def transfer(self, n, f, clock, delivery=False):
                if delivery and n == 6:
                    self.active = False
                    return -1
                return 1
            def reset(self):
                raise AssertionError("Overload latch reset")

        renderer = Limited()
        stream = frames._Frames(clip.std.ModifyFrame(clips=clip, selector=number),
                                2, renderer, 6, None, True, vs.Error)
        seen = []
        for n in range(16):
            seen.append(stream.forward(n, None)[0][0,0])
            if n == 6:
                self.assertFalse(renderer.active)
                self.assertGreater(len(stream.held), 0)
        self.assertEqual(seen, list(range(31, 47)))
        self.assertFalse(stream.held)

    def test_originals_survive_turning_off_after_forward_read(self):
        clip = vs.core.std.BlankClip(width=160, height=90, length=21, format=vs.YUV420P8)
        def number(n, f):
            result = f.copy()
            result[0][0, 0] = n + 10
            return result

        class ForwardOnly:
            num_frames = clip.num_frames
            last = -1
            def get_frame(self, n):
                if n != self.last + 1:
                    raise AssertionError("Read the same decoded original twice")
                self.last = n
                return video.get_frame(n)

        video = clip.std.ModifyFrame(clips=clip, selector=number)
        src = ForwardOnly()
        frameset = frames._Frames(src, 2, None, 6, None, True, vs.Error)
        output = []
        for n in range(clip.num_frames):
            if n == 9:
                self.assertGreater(src.last, n)
                frameset.reset(n)
                frameset.ahead = 0
            out = frameset.forward(n, None)
            output.append(out[0][0, 0])
        self.assertEqual(output, list(range(10, 31)))
        self.assertFalse(frameset.held)


if __name__ == "__main__":
    unittest.main()
