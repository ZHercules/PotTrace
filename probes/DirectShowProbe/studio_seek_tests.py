"""Regression checks for the isolated real-player recovery and motion probes."""
import unittest
from studio_motion import Image

from studio_installed import Installed, opening_drawn, recovered
from studio_scenes import contour_error, tagged, vacated


class SeekTests(unittest.TestCase):
    def test_strict_conflict_check_includes_seek_transition(self):
        probe = object.__new__(Installed)
        probe.errors = []
        probe.verify_first = probe.verify_recovery = False
        probe.no_conflicts = True
        rows = [dict(conflict=1), dict(conflict=0)]
        probe.check_seek(2000, rows, 16, 1, 0xffff)
        self.assertEqual(len(probe.errors), 1)
        self.assertIn("2000", probe.errors[0])
        probe.errors.clear()
        probe.no_conflicts = False
        probe.check_seek(2000, rows, 16, 1, 0xffff)
        self.assertFalse(probe.errors)

    def test_marker_warp_does_not_move_entire_comparison_area(self):
        frame = Image.new("RGB", (768, 432), "#424242")
        for x in (16, 178):
            frame.paste("#00ff00", (x, 80, x+18, 98))
        frame.paste("white", (34, 89, 178, 108))
        frame.paste("black", (34, 70, 178, 89))
        frame.paste("white", (451, 210, 490, 370))
        lock = {}
        first = tagged(frame, lock)
        frame.paste("#00ff00", (196, 85, 197, 90))
        second = tagged(frame, lock)
        self.assertEqual(first[0], 0)
        self.assertEqual(first[1].tobytes(), second[1].tobytes())
        frame.paste("#00ff00", (215, 85, 217, 90))
        self.assertIsNone(tagged(frame, lock))

    def test_opening_requires_a_new_segment_and_all_sixteen_draws(self):
        rows = [dict(sessions=1), dict(sessions=0)]
        self.assertTrue(opening_drawn(rows, 17, 1, 0xffff))
        for bits in (0, 0xfffe, 0xf7ff, 0x7fff):
            self.assertFalse(opening_drawn(rows, 17, 1, bits))
        self.assertFalse(opening_drawn(rows, 15, 1, 0xffff))
        self.assertFalse(opening_drawn(rows, 17, 2, 0xffff))
        self.assertFalse(opening_drawn(rows[1:], 17, 1, 0xffff))
        self.assertFalse(opening_drawn(rows*2, 17, 1, 0xffff))

    def test_motion_compensated_probe_rejects_gaps_and_detects_small_edge_changes(self):
        raw, on = {}, {}
        for i in range(3):
            raw[i] = Image.new("L", (368, 196), 32)
            raw[i].paste(180, (160+2*i, 64, 213+2*i, 122))
            on[i] = raw[i].copy()
            on[i].paste(192, (160+2*i, 64, 166+2*i, 122))
        self.assertEqual(contour_error(1, on, raw), 0)
        on[1].paste(198, (162, 64, 168, 122))
        self.assertGreater(contour_error(1, on, raw), 1)
        on[1] = raw[1]
        self.assertIsNone(contour_error(1, on, raw))

    def test_late_fallback_is_not_success(self):
        rows = [dict(views=12, applied=12, sessions=0, pressure=0, conflict=0) for _ in range(15)]
        rows[0].update(applied=0, sessions=1)
        rows[1].update(applied=4)
        self.assertTrue(recovered(rows, 120))
        self.assertFalse(recovered(rows[:-1], 120))
        rows[5].update(applied=0)
        self.assertFalse(recovered(rows, 120))
        rows[5].update(applied=12, pressure=1)
        self.assertFalse(recovered(rows, 120))
        rows[5].update(pressure=0, conflict=1)
        self.assertFalse(recovered(rows, 120))
        rows[5].update(conflict=0, sessions=1)
        self.assertFalse(recovered(rows, 120))

    def test_detects_old_contour_only_on_vacated_flat_background(self):
        flat = Image.new("L", (32, 32), 64)
        old = flat.copy()
        old.paste(170, (8, 8, 16, 16))
        self.assertEqual(vacated(old, flat, flat), (64, 0))
        ghost = flat.copy()
        ghost.paste(69, (8, 8, 16, 16))
        self.assertEqual(vacated(old, flat, ghost), (64, 64))
        self.assertEqual(vacated(flat, flat, ghost), (0, 0))
        self.assertEqual(vacated(old, old, ghost), (0, 0))


if __name__ == "__main__":
    unittest.main()
