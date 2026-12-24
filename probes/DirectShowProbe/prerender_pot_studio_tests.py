import unittest
from unittest.mock import patch
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prerender_pot_studio as studio


@patch.object(studio.probe, "qpc_frequency", return_value=10**7)
class StudioTests(unittest.TestCase):
    def test_parallel_fit_budget_only_for_model_modes(self, _):
        self.assertEqual(studio.worker_defaults(1, 60), (1, 4))
        self.assertEqual(studio.worker_defaults(4, 60), (1, 4))
        self.assertEqual(studio.worker_defaults(2, 30), (2, 4))
        self.assertEqual(studio.worker_defaults(2, 60), (2, 4))
        self.assertEqual(studio.worker_defaults(3, 60), (3, 4))
        self.assertEqual(studio.worker_defaults(3, 120), (4, 2))
        self.assertEqual(studio.worker_defaults(3, 60, 1, 2), (1, 2))

    def evaluate(self, *rows, toggle=False):
        count = len(rows)
        header = (1, 1, 0, 1, count, count, 0, count, 0, count, 2, 1000)
        samples = [(8,) + (0,)*11, (11, 1, 0, 0, 0, 0, 10, 11, 0, 0, 7, 0)]
        return studio.studio_result(header, rows, [(0, 7)]*count, samples, toggle, False)["passed"]

    def test_unchanged_and_failed_readback_do_not_pass(self, _):
        self.assertFalse(self.evaluate((80, 30, 10, 1, 1, 1, 4, 0, 4)))
        self.assertFalse(self.evaluate((80, 30, 10, 1, 1, 1, 4, 1, 5)))

    def test_cannot_substitute_another_frame_or_count_late_work(self, _):
        self.assertTrue(self.evaluate((80, 30, 10, 1, 1, 1, 4, 1, 6)))
        self.assertFalse(self.evaluate((80, 30, 11, 1, 1, 1, 4, 1, 6)))
        self.assertFalse(self.evaluate((80, 90, 10, 1, 1, 1, 4, 1, 6)))

    def test_both_sides_of_off_are_required(self, _):
        before = (80, 30, 10, 1, 1, 1, 4, 1, 6)
        off = (90, 0, 0, 1, 0, 0, 0, 0, 0)
        after = (100, 90, 10, 1, 2, 2, 4, 1, 6)
        self.assertTrue(self.evaluate(before, off, after, toggle=True))
        self.assertFalse(self.evaluate(before, after, toggle=True))
        self.assertFalse(self.evaluate(before, off, toggle=True))
        self.assertFalse(self.evaluate(before, off, (95, 93, 10, 1, 0, 1, 4, 1, 6), after, toggle=True))

    def test_one_good_frame_does_not_mask_late_frames(self, _):
        hit = (80, 30, 10, 1, 1, 1, 4, 90210, 6)
        miss = (90, 0, 0, 1, 1, 0, 0, 0, 2)
        self.assertFalse(self.evaluate(*([hit]*7 + [miss])))

    def test_flush_only_generation_is_not_a_segment(self, _):
        header = (1, 3, 0, 1, 2, 2, 0, 2, 0, 3, 2, 1000)
        samples = [(8,) + (0,)*11, (11, 1, 10, 0, 0, 0, 0, 11, 0, 0, 7, 0),
                   (9, 1, 40) + (0,)*9, (8, 1, 50) + (0,)*9,
                   (11, 1, 60, 0, 0, 0, 0, 11, 0, 0, 42, 0)]
        frames = [(30, 7), (45, 7), (80, 42)]
        rows = [(30, 20, 0, 1, 1, 1, 4, 1, 6), (45, 0, 0, 2, 1, 0, 0, 0, 2),
                (80, 65, 0, 3, 1, 2, 4, 1, 6)]
        self.assertTrue(studio.studio_result(header, rows, frames, samples, False, True)["passed"])
        rows[1] = (45, 20, 0, 1, 1, 1, 4, 1, 6)
        self.assertFalse(studio.studio_result(header, rows, frames, samples, False, True)["passed"])

    def test_clean_run_requires_matching_serial_pts_and_real_tail(self, _):
        header = (1, 1, 0, 1, 2, 2, 0, 2, 0, 2, 4, 1000)
        samples = [(8,) + (0,)*11, (11, 1, 10, 0, 0, 0, 0, 5000000, 0, 0, -1, 0),
                   (11, 1, 20, 0, 0, 0, 5000000, 10000000, 0, 0, -1, 0), (12,) + (0,)*11]
        frames = [(30, -1), (40, -1)]
        rows = [(30, 20, 0, 1, 1, 1, 4, 1, 6), (40, 35, 5000000, 1, 1, 2, 0, 1, 6)]
        self.assertTrue(studio.studio_result(header, rows, frames, samples, False, False, True)["passed"])
        self.assertTrue(studio.clean_result(samples, rows, frames, 2, 2)["complete"])
        rows[1] = (40, 35, 5000000, 1, 1, 1, 0, 1, 6)
        self.assertFalse(studio.studio_result(header, rows, frames, samples, False, False, True)["passed"])
        self.assertFalse(studio.clean_result(samples, rows, frames, 2, 2)["complete"])

    @patch.object(studio.probe, "run", return_value=True)
    @patch.object(studio.probe, "BIN")
    @patch.object(studio.probe, "SCRATCH")
    def test_high_rate_models_default_to_passive_graph(self, scratch, binary, run, _):
        for effect in ("face", "body"):
            args = studio.argparse.Namespace(effect=effect, fps=120, stress=False, clean=False, toggle=False, seek=False)
            self.assertTrue(studio.run(args))
            self.assertTrue(run.call_args.args[0].fallbackOriginal)
            self.assertEqual(run.call_args.args[0].fixture, effect)


if __name__ == "__main__":
    unittest.main()
