import unittest

from studio_continuity import summarize, verified, delivered


def sample(n, x, energy=100, residual=0, raw=0, center=0, epoch=1):
    return (epoch, n, x, energy, residual, raw, center * energy, 0, 1, 0, 0)


class ContinuityTests(unittest.TestCase):
    def test_steady_mpv_requires_effect_delivery_even_without_decoder_drops(self):
        r = dict(gaps=0, switches=0)
        report = dict(counts=[960, 960, 0, 960], delivery=[960]*4 + [0]*13)
        report["delivery"][16] = 2
        self.assertTrue(delivered(r, report))
        for i in (4, 5, 6, 8):
            report["delivery"][i] = 1
            self.assertFalse(delivered(r, report))
            report["delivery"][i] = 0
        self.assertFalse(delivered(dict(r, gaps=1), report))
        self.assertFalse(delivered(dict(r, switches=1), report))
        report["counts"][2] = 1
        self.assertFalse(delivered(r, report))

    def test_opposite_passes_are_compared_at_the_same_position(self):
        rows = [sample(1, 10), sample(2, 12, center=3), sample(3, 14),
                sample(4, 12, center=5), sample(5, 10)]
        self.assertEqual(summarize(rows)["directionBiasPx"], [1, 1, 1, 1])
        self.assertEqual(summarize(rows[:3])["directionBiasPx"], [])

    def test_forecast_counts_require_both_samples_and_changes(self):
        r = summarize([sample(1, 10)[:9] + (2, 0), sample(2, 12)[:9] + (2, 9, 1),
                       sample(3, 14)[:9] + (1, 6)])
        self.assertEqual((r["twoAhead"], r["jointAdjusted"]), (2, 1))
        self.assertEqual(r["symmetric"], 1)

    def test_persistent_effect_can_alternate_without_going_dark(self):
        r = summarize([sample(0, 12), sample(1, 14, 110, 30, center=3), sample(2, 16, 100, 30)])
        self.assertEqual(r["switches"], 0)
        self.assertEqual(r["moving"]["pairs"], 2)
        self.assertEqual(r["moving"]["variationPct"][1], 30)
        self.assertEqual(r["moving"]["energyPct"][1], 10)
        self.assertEqual(r["moving"]["centroidPx"][1], 3)
        self.assertEqual(r["reversals"], 1)

    def test_no_bridging_gaps_commands_or_unverified_translation(self):
        r = summarize([sample(0, 10), sample(0, 10), sample(2, 18), sample(3, 18, raw=1),
                       sample(4, 20, epoch=2), sample(5, 20, epoch=2)])
        self.assertEqual(r["still"]["pairs"], 1)
        self.assertEqual(r["moving"]["pairs"], 0)
        self.assertEqual(r["unaligned"], 1)

    def test_requires_both_controls(self):
        rows = [sample(n, 20) for n in range(12)]
        self.assertFalse(verified(summarize(rows)))
        rows.extend(sample(n, n*2) for n in range(12, 26))
        self.assertFalse(verified(summarize(rows)), "missing joint analysis on moving subjects")
        rows = [r[:9] + (2, 5) for r in rows]
        self.assertTrue(verified(summarize(rows)))
        self.assertFalse(verified(summarize(rows+[sample(26, 54, raw=2)])))

    def test_zero_effect_is_counted_separately(self):
        r = summarize([sample(0, 10), sample(1, 10, 0), sample(2, 10)])
        self.assertEqual(r["switches"], 2)
        self.assertEqual(r["still"]["pairs"], 0)
        self.assertEqual(r["reversals"], 0)


if __name__ == "__main__":
    unittest.main()
