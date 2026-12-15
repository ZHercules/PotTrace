import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'probes/BeautyProbe'))


class BeautyModelsTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue((ROOT / 'probes/BeautyProbe/models.py').exists(), 'missing model verification')
        import models
        self.m = models

    def test_verification_does_not_fetch_or_replace_tampered_assets(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'model.task'
            expected = hashlib.sha256(b'approved').hexdigest()
            self.assertFalse(self.m.available(path, expected))
            self.assertFalse(path.exists())
            path.write_bytes(b'modified')
            with self.assertRaises(ValueError):
                self.m.available(path, expected)
            self.assertEqual(path.read_bytes(), b'modified')
            path.write_bytes(b'approved')
            self.assertTrue(self.m.available(path, expected))

    def test_malformed_download_never_activates(self):
        (ROOT / 'out').mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT / 'out') as directory:
            path = Path(directory) / 'test.bin'
            expected = hashlib.sha256(b'approved').hexdigest()
            with self.assertRaises(ValueError):
                self.m.install(path, b'broken', expected)
            self.assertFalse(path.exists())
            self.m.install(path, b'approved', expected)
            self.assertTrue(self.m.available(path, expected))
