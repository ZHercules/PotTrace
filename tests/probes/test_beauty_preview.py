import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "probes/BeautyProbe"))
from preview_trace import verify


class PreviewTraceTests(unittest.TestCase):
    def trace(self):
        return dict(start=0, release=1.8, reset=2.2, steps=[35, 80],
                    inputs=[(i/20, 35 + i) for i in range(36)],
                    samples=[(i/100, 20, 141+i//20 if i < 190 else 156 if i < 225 else 133)
                             for i in range(250)],
                    clocks=[(i/50, 1, 666) for i in range(125)])

    def test_sustained_drag_and_stable_release(self):
        result = verify(self.trace())
        self.assertAlmostEqual(result['final_ms'], 100)
        self.assertAlmostEqual(result['reset_ms'], 50)
        self.assertEqual(result['updates'], 8)

    def test_regressions_even_when_final_value_matches(self):
        for index, value in [(53, 133), (210, 141), (243, 156)]:
            trace = self.trace()
            trace['samples'][index] = (index/100, 20, value)
            with self.subTest(index=index), self.assertRaises(ValueError):
                verify(trace)
        trace = self.trace()
        trace['clocks'][10] = (.2, 1, 667)
        with self.assertRaises(ValueError):
            verify(trace)

    def test_stalls_and_late_steps(self):
        for key, value in [('steps', [1001]), ('samples', self.trace()['samples'][100:]),
                           ('clocks', [(i/50, 2, 666) for i in range(125)])]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify(self.trace() | {key: value})
