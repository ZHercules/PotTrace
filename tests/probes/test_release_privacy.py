import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

CHECK = Path(__file__).resolve().parents[2] / "scripts/check-package-paths.py"


class ReleasePrivacy(unittest.TestCase):
    def check(self, payload):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "manifest.json").write_text("{}")
            (root / "component.dll").write_bytes(payload)
            return subprocess.run([sys.executable, CHECK, folder], capture_output=True)

    def test_other_machine_profile_in_binary_is_not_public(self):
        data = ("X:" + "\\Users\\" + "fixture\\secret.txt").encode("utf-16-le")
        self.assertNotEqual(self.check(data).returncode, 0)

    def test_access_token_not_printed_on_rejection(self):
        fake = b"ghp_" + b"x" * 36
        result = self.check(fake)
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn(fake, result.stderr + result.stdout)

    def test_public_repository_and_synthetic_paths_allowed(self):
        self.assertEqual(self.check(b"https://github.com/example/repo D:\\Fixture\\video.avi").returncode, 0)
