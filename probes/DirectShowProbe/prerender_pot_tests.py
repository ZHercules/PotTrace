"""Frame identity checks for the isolated PotPlayer probe."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "native/PotTrace.Beauty"))
import prerender_pot as probe
import StudioFrames as frames


class EvidenceTests(unittest.TestCase):
    def test_mpv_owns_every_source_until_output_is_accepted(self):
        self.assertEqual(frames.mpv_plan(120), (60,62))
        self.assertEqual(frames.mpv_plan(60), (41,43))
        self.assertEqual(frames.mpv_plan(30), (21,23))
        for fps in (0, 14, 121, float("nan")):
            self.assertEqual(frames.mpv_plan(fps), (0,0))
        for capacity in (0, 2, 50, 51):
            self.assertEqual(frames.matched_window(120, 50, capacity), 0)
        self.assertEqual(frames.matched_window(120, 50, 52), 50)
        self.assertEqual(frames.matched_window(120, 61, 63), 0)

    def test_staging_skips_non_video_speech_engines(self):
        with tempfile.TemporaryDirectory() as root:
            source = Path(root, "source")
            target = Path(root, "test")
            for relative in ("Engine/Whisper-Faster/model", "Module/Whisper/Vulkan/compute",
                             "Module/OpenCodec/decoder", "PotPlayerMini64.exe"):
                path = source / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(relative)
            probe.copy_player(source, target, ["Engine", "Module", "PotPlayerMini64.exe"])
            self.assertFalse((target / "Engine/Whisper-Faster").exists())
            self.assertFalse((target / "Module/Whisper").exists())
            self.assertEqual((target / "Module/OpenCodec/decoder").read_text(), "Module/OpenCodec/decoder")
            self.assertTrue((target / "PotPlayerMini64.exe").is_file())

    def test_marker_rejects_missing_or_corrupt_inverse(self):
        row = [235, 16, 235] + [16] * 9
        inverse = [16, 235, 16] + [235] * 9
        self.assertEqual(probe.decode_marker(row, inverse), 5)
        self.assertIsNone(probe.decode_marker(row, row))
        self.assertIsNone(probe.decode_marker(row[:-1], inverse))
        self.assertIsNone(probe.decode_marker(row, [100] + inverse[1:]))

    def test_hole_and_duplicate_cannot_cancel_each_other(self):
        result = probe.check_sequence([0, 1, 3, 3, None], 5)
        self.assertEqual(result["missing"], [2, 4])
        self.assertEqual(result["repeated"], [3])
        self.assertEqual(result["unreadable"], 1)
        self.assertFalse(result["exact"])

    def test_order_and_tail_are_required(self):
        self.assertFalse(probe.check_sequence([0, 2, 1], 3)["exact"])
        self.assertFalse(probe.check_sequence([0, 1], 3)["exact"])
        self.assertTrue(probe.check_sequence([0, 1, 2], 3)["exact"])

    def test_a_seek_restarts_the_clock_and_never_matches_an_old_input(self):
        events = [["input", 0, 1, 0, 0, 0], ["output", 0, 2, 0, 0, 0],
                  ["input", 1, 3, 1, 16600, 0], ["input", 0, 4, 120, 0, 0],
                  ["output", 0, 5, 120, 0, 0], ["output", 1, 6, 1, 16600, 0]]
        first, second = probe.segments(events, 300)
        self.assertEqual(first["unreturned"], 1)
        self.assertEqual(second["firstMarker"], 120)
        self.assertEqual(second["unmatched"], 1)

    def test_clock_mismatch_is_reported_even_on_exact_markers(self):
        result, = probe.segments([["input", 0, 100, 0, 0, 0], ["input", 1, 200, 1, 16600, 0],
                                  ["output", 0, 1_000_100, 0, 0, 0],
                                  ["output", 1, 2_000_200, 1, 33300, 0]], 2)
        self.assertEqual(result["unmatched"], 1)
        self.assertEqual(result["medianLeadMs"], 1)

    def test_seek_requires_complete_restart_and_contiguous_tail(self):
        def parts(first, restart):
            rows = []
            for ids in (first, restart):
                for n, marker in enumerate(ids):
                    for kind in ("input", "output"):
                        rows.append([kind, n, len(rows), marker, n * 100, 0])
            return probe.segments(rows, 8)

        # The decoder may restart at the preceding keyframe, including
        # frames that were already returned before the seek.
        self.assertTrue(probe.valid_seek(parts([0, 1, 2], [2, 3, 4, 5, 6, 7]), 5))
        for invalid in ([2, 4, 5, 6, 7], [3, 4, 4, 5, 6, 7], [5, 6], [6, 7], [7]):
            self.assertFalse(probe.valid_seek(parts([0, 1], invalid), 5))
        self.assertFalse(probe.valid_seek(parts([0, 2], [5, 6, 7]), 5))

    def test_presented_sequence_must_match_outputs_by_identity_and_order(self):
        outputs = [["output", n, n * 10_000_000, n, 0, 0] for n in range(4)]
        def present(markers):
            return probe.presentation(outputs, [(25_000_000 + i * 10_000_000, n)
                                                 for i, n in enumerate(markers)], 4)

        measured = present([0, 1, 2, 3])
        self.assertTrue(measured["exact"])
        self.assertEqual(measured["medianLeadMs"], 25)
        self.assertEqual(measured["medianFutureFrames"], 1.5)
        self.assertFalse(present([0, 1, 3])["exact"])
        self.assertFalse(present([0, 2, 1, 3])["exact"])
        self.assertFalse(present([0, 1, 2, 2, 3])["exact"])
        self.assertFalse(present([0, None, 2, 3])["exact"])

    def test_seek_presentation_does_not_reuse_prior_markers(self):
        outputs = [["output", 0, 1, 0, 0, 0], ["output", 1, 2, 1, 0, 0],
                   ["output", 0, 6, 1, 0, 0], ["output", 1, 7, 2, 0, 0]]
        measured = probe.presentation(outputs, [(3, 0), (4, 1), (8, 1), (9, 2)], 3, 6)
        self.assertEqual(measured["count"], 2)
        self.assertTrue(measured["exact"])
        self.assertFalse(probe.presentation(outputs, [(3, 0), (4, 1), (9, 2)], 3, 6)["exact"])

    def test_graph_observer_requires_timed_raw_frames_and_a_drained_tail(self):
        def event(kind, at, start=0, stop=0, marker=-1):
            return [kind, 3, at, 842094158, 640, 360, start, stop, 0, 345600, marker, 0]

        rows = [event(8, 0), event(11, 1, 0, 416666, 0), event(11, 2, 416666, 833333, 1),
                event(11, 3, 833333, 1250000, 2), event(12, 4)]
        valid = probe.graph_result(rows, [(2,0),(3,1),(4,1),(5,2)], 3, 24, False)
        self.assertTrue(valid["complete"])
        self.assertEqual(valid["redraws"], 1)
        self.assertFalse(valid["exact"])
        for bad in (rows[:-1], rows[:2] + rows[3:], rows[:3] + [event(11,3,0,416666,2)] + rows[4:]):
            self.assertFalse(probe.graph_result(bad, [(2,0),(3,1),(5,2)], 3, 24, False)["complete"])
        for shown in ([(2,0),(3,1)], [(2,0),(3,1),(4,0),(5,2)], [(2,0),(3,None),(4,1),(5,2)]):
            self.assertFalse(probe.graph_result(rows, shown, 3, 24, False)["complete"])

        restart = rows[:3] + [event(9,3), event(10,4), event(8,5,416666),
                              event(11,6,0,416666,1), event(11,7,416666,833333,2),event(12,8)]
        self.assertTrue(probe.graph_result(restart, [(2,0),(7,1),(8,2)], 3, 24, True)["complete"])
        self.assertFalse(probe.graph_result(restart[0:3]+restart[5:], [(2,0),(7,1),(8,2)], 3, 24, True)["complete"])
        self.assertFalse(probe.graph_result(restart, [(2,0),(3,1),(8,2)], 3, 24, True)["complete"])
        self.assertFalse(probe.graph_result(restart, [(2,1),(7,1),(8,2)], 3, 24, True)["complete"])
        self.assertFalse(probe.graph_result(restart, [(2,0),(4,1),(7,1),(8,2)], 3, 24, True)["complete"])
        repaint = probe.graph_result(restart, [(2,0),(4,0),(7,1),(8,2)], 3, 24, True)
        self.assertTrue(repaint["complete"])
        self.assertEqual(repaint["flushRepaints"], 1)

    def test_clock_offset_ignores_warmup_and_repaints(self):
        # The second decoded frame reaches Present 30 ms after its callback,
        # 10 ms before the graph clock would reach its scheduled time.
        samples = [(0, 0, -1, 0), (1_000_000, 400_000, 0, 1)]
        shown = [(600_000, 0), (31_000_000, 1), (51_000_000, 1)]
        self.assertEqual(probe.graph_clock(samples, shown),
                         {"samples": 1, "medianMs": -10.0, "absoluteP95Ms": 10.0})
        self.assertEqual(probe.graph_clock(samples, []), {"samples": 0})

    def test_baseline_counts_redraws_but_rejects_gaps_and_replays(self):
        baseline = probe.coverage([0, 0, 1, 2], 0, 3)
        self.assertEqual(baseline["redraws"], 1)
        self.assertTrue(baseline["complete"])
        self.assertFalse(probe.coverage([0, 1, 0, 1, 2], 0, 3)["complete"])
        self.assertFalse(probe.coverage([0, 1, None, 2], 0, 3)["complete"])
        self.assertFalse(probe.coverage([0, 2, 2], 0, 3)["complete"])
        self.assertFalse(probe.coverage([0, 1], 0, 3)["complete"])

    def test_segment_time_is_not_packet_duration(self):
        props = {"_DurationNum": 333, "_DurationDen": 10000}
        self.assertEqual(frames.timing(props, 1), (33300, 0))
        self.assertEqual(frames.timing(props, 2), (-1, 33300))
        self.assertEqual(frames.timing({"_DurationNum": 0, "_DurationDen": 10000}, 1), (0, 0))
        self.assertEqual(frames.timing({"_DurationNum": 1, "_DurationDen": 0}, 2), (-1, 0))
        self.assertEqual(frames.timing({}, 1), (-1, 0))

    def test_relative_mpv_clock_uses_actual_durations_and_resets_on_seek(self):
        clock = frames._Clock(2)
        self.assertEqual(clock.input(0, (-1, 16666)), (0, 16666))
        self.assertEqual(clock.input(1, (-1, 16700)), (16666, 16700))
        self.assertEqual(clock.input(2, (-1, 33333)), (33366, 33333))
        self.assertEqual(clock.output(0, (-1, 16666)), (0, 16666))
        self.assertIsNone(clock.output(1, (-1, 16666)))
        clock.reset()
        self.assertIsNone(clock.output(2, (-1, 33333)))
        self.assertEqual(clock.input(0, (-1, 0)), (0, 0))
        self.assertEqual(clock.input(1, (-1, 25000)), (-1, 25000))

    def test_color_tags_override_resolution_while_unknown_or_conflicting_profiles_are_rejected(self):
        hd = {"_ColorSpace": 1, "_ColorRange": 1, "_Transfer": 1, "_FieldBased": 0}
        self.assertEqual(frames.color_format(hd, 360), (1, 0))
        self.assertEqual(frames.color_format({**hd, "_ColorSpace": 6, "_ColorRange": 0}, 1080), (6, 1))
        self.assertEqual(frames.color_format({**hd, "_ColorSpace": 5}, 1080), (5, 0))
        self.assertIsNone(frames.color_format({}, 1080))
        self.assertEqual(frames.color_format({}, 360, verified_sdr=True), (6, 0))
        self.assertEqual(frames.color_format({}, 720, verified_sdr=True), (1, 0))
        for invalid in ({"_Transfer": 16}, {"_Transfer": 18}, {"_ColorRange": 3}, {"_FieldBased": 1},
                        {"_Matrix": 6}, {"_ColorSpace": 9}, {"_Primaries": 9}):
            self.assertIsNone(frames.color_format({**hd, **invalid}, 1080, verified_sdr=True))

    def test_native_window_can_immediately_close_the_optional_input(self):
        self.assertEqual(frames.read_limit(15, 16, 30, 0, 500), 15)
        self.assertEqual(frames.read_limit(15, 16, 30, 2, 500), 17)
        self.assertEqual(frames.read_limit(15, 16, 30, 30, 500), 18)
        self.assertEqual(frames.read_limit(15, 16, 30, 30, 17), 16)

    def test_bad_time_or_new_color_cannot_reuse_prefed_results(self):
        interval = (-1, 16667)
        clock = frames._Clock(2)
        clock.input(0, interval)
        clock.input(1, interval)
        self.assertIsNone(clock.output(0, (-1, 10000)))
        self.assertIsNone(clock.output(1, interval))
        self.assertFalse(frames.compatible({"_ColorSpace": 1}, {"_ColorSpace": 6}))
        self.assertFalse(frames.compatible({"_Transfer": 1}, {"_Transfer": 6}))
        self.assertTrue(frames.compatible({"_DurationNum": 1}, {"_DurationNum": 2}))

    def test_optional_requests_cannot_remove_or_repeat_tail_frames(self):
        import vapoursynth as vs
        src = vs.core.std.BlankClip(width=32, height=16, length=6, format=vs.YUV420P8)

        def number(n, f):
            copy = f.copy()
            copy[0][0, 0] = n + 30
            return copy

        src = src.std.ModifyFrame(clips=src, selector=number)
        events = []

        def record(event, n, f, status):
            events.append((event, n, f[0][0, 0]))

        clip = frames.attach(src, 2, 24, ahead=3, observe=record, probe_only=True)
        self.assertEqual([clip.get_frame(n)[0][0, 0] for n in range(6)], [30, 31, 32, 33, 34, 35])
        self.assertEqual([row[1:] for row in events if row[0] == "input"],
                         [(0, 30), (1, 31), (2, 32), (3, 33), (4, 34), (5, 35)])
        self.assertLess(events.index(("output", 0, 30)), events.index(("input", 1, 31)))
        self.assertLess(events.index(("input", 3, 33)), events.index(("output", 2, 32)))


if __name__ == "__main__":
    unittest.main()
