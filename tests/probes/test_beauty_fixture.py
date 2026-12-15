import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'probes/BeautyProbe'))
from face_fixture import bootstrap, updated, SCRIPT


class FaceFixtureTests(unittest.TestCase):
    def test_real_statistics_callback_body_survives_bootstrap(self):
        original = (ROOT / 'plugin' / SCRIPT).read_bytes()
        enabled = bootstrap(original)
        self.assertEqual(enabled.count(b"ReShade64.dll"), 1)
        self.assertEqual(enabled[enabled.index(b"    bridge ="):],
                         original[original.index(b"    bridge ="):])
        with self.assertRaises(ValueError):
            bootstrap(enabled)
        with self.assertRaises(ValueError):
            bootstrap(original + b"// local configuration")

    def test_test_copy_can_upgrade_the_existing_preview_without_changing_statistics(self):
        original = (ROOT / 'plugin' / SCRIPT).read_bytes()
        legacy = bootstrap(original, hotkeys=False)
        with_keys = bootstrap(original)
        self.assertNotIn(b'PotTrace.PreviewStart.dll', legacy)
        self.assertEqual(with_keys.count(b'PotTrace.PreviewStart.dll'), 1)
        self.assertEqual(with_keys.count(b'PotTrace_StartPreview'), 1)
        self.assertEqual(with_keys[with_keys.index(b"    bridge ="):],
                         legacy[legacy.index(b"    bridge ="):])

    def test_launcher_requires_one_unambiguous_test_target(self):
        target = b"live\\PotTrace.BeautyPreview.exe"
        self.assertEqual(updated(b"prefix " + target), b"prefix face-preview\\PotTrace.BeautyPreview.exe")
        for other in (b"Other.exe", target + target, b"other-live\\PotTrace.BeautyPreview.exe"):
            with self.assertRaises(ValueError):
                updated(other)
