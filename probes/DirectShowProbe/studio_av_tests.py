"""Offline tests. No player, real media or audio device is needed."""
import unittest

from studio_av import decode, bounds, summarize, present_timing, reserve_timing, graph_drift


class RecordingTests(unittest.TestCase):
    def test_frame_marker_protects_against_overlay_or_bad_reads(self):
        for n in (0, 39, 4095):
            bits = [1, 0] + [(n >> j) & 1 for j in range(12)] + [0, 1]
            top = [255 * b for b in bits]
            bottom = [255 - x for x in top]
            self.assertEqual(decode(top, bottom), n)
            top[6] = bottom[6]
            self.assertIsNone(decode(top, bottom))
            self.assertIsNone(decode(bottom, [255 - x for x in bottom]))

    def test_marker_can_calibrate_from_both_ends_of_a_dimmed_row(self):
        bits = [1, 0] + [(885 >> j) & 1 for j in range(12)] + [0, 1]
        top = [21 + 76 * b for b in bits]
        bottom = [97 - 76 * b for b in bits]
        self.assertEqual(decode(top, bottom), 885)
        for i in (0, 6, 15):
            bad = top.copy()
            bad[i] = 53
            self.assertIsNone(decode(bad, bottom))
        self.assertIsNone(decode([21+20*b for b in bits], [41-20*b for b in bits]))
        self.assertIsNone(decode(bottom, top))

    def test_frame_duration_and_observation_uncertainty(self):
        # At 100 fps, frame 100 covers [1000,1010) ms. The IPC query
        # started 0..4 ms after the sample. A 1012 ms audio observation
        # is therefore insufficient to claim an A/V gap.
        self.assertEqual(bounds(100, 100, 1012, 0, 2, 2, 4), (0, 0, 2))
        self.assertEqual(bounds(100, 100, 1020, 0, 2, 2, 4), (8, 6, 2))
        self.assertEqual(bounds(100, 100, 990, 0, 2, 2, 4), (-12, -10, 2))
        with self.assertRaises(ValueError):
            bounds(100, 100, 1020, 0, 6, 2, 4)

    def test_stuck_or_wrong_clock_cannot_pass(self):
        with self.assertRaises(ValueError):
            summarize([], 60)
        with self.assertRaises(ValueError):
            summarize([(n, 0, n * 16, n * 16, n * 16, n * 16) for n in range(60)], 60)
        with self.assertRaises(ValueError):
            summarize([(n, n * 16, n * 16, n * 16, n * 16, n * 16) for n in range(60)][::-1], 60)
        rows = [(n, n * 10, n * 10, n * 10, n * 10, n * 10) for n in range(60)]
        self.assertEqual(summarize(rows, 100)["absoluteGapP95Ms"], 0)

    def test_present_uses_first_distinct_not_adjacent_repaints(self):
        rows = [(0, 0, 1, 1, 10), (1000000, 0, 1, 1, 100), (10000000, 1, 1, 1, 100)]
        self.assertEqual(present_timing(rows, 100)["submitFps"], 100)
        for bad in [[*rows, rows[0]], [rows[0], (10000000, 2, 1, 1, 100)], [rows[0], (0, 1, 1, 1, 100)]]:
            with self.assertRaises(ValueError):
                present_timing(bad, 100)

    def test_slow_first_present_is_preserved_and_separated(self):
        rows = [(t * 1000000, n, 1, 1, 10) for n, t in enumerate([0, 40, 50, 60])]
        result = present_timing(rows, 100)
        self.assertEqual(result["submitFps"], 50)
        self.assertEqual(result["firstIntervalMs"], 40)
        self.assertEqual(result["steadySubmitFps"], 100)

    def test_internal_clock_does_not_verify_effect_coverage(self):
        report = dict(fps=120, seconds=6, counts=[720, 662, 28, 703], drops=0, decoderDrops=0,
                      avP95Ms=.02, delivery=[401, 454, 399, 400, 12, 4, 39, 40, 281])
        result = reserve_timing(report)
        self.assertEqual(result["viewFps"], 120)
        self.assertEqual(result["verifiedDraws"], 400)
        self.assertEqual(result["internalAvP95Ms"], .02)
        self.assertNotIn("absoluteGapP95Ms", result)
        with self.assertRaises(ValueError):
            reserve_timing(dict(report, seconds=0))
        del report["delivery"], report["decoderDrops"]
        self.assertIsNone(reserve_timing(report)["decoderDrops"])
        self.assertIsNone(reserve_timing(report)["verifiedDraws"])

    def test_graph_clock_requires_valid_timebase(self):
        samples = [(0, 0, -1, 0), (10000000, 0, 0, 1), (20010000, 0, 100000, 2)]
        self.assertEqual(graph_drift(samples), .01)
        with self.assertRaises(ValueError):
            graph_drift(samples[:2])
        with self.assertRaises(ValueError):
            graph_drift(samples + [(21000000, 0, 90000, 3)])


if __name__ == "__main__":
    unittest.main()
