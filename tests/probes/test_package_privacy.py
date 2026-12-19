from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


class PackagePrivacyTests(unittest.TestCase):
    def scan(self, files):
        script = Path(__file__).resolve().parents[2] / "scripts" / "check-package-paths.py"
        with TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "manifest.json").write_bytes(b"{}")
            for name, data in files.items():
                (root / name).write_bytes(data)
            return subprocess.run([sys.executable, str(script), str(root)],
                                  capture_output=True, text=True)

    def test_application_payload(self):
        result = self.scan({"PotTrace.dll": b"release", "PotTrace.deps.json": b"{}"})
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_private_files_and_embedded_paths(self):
        files = {"settings.json": b"{}", "pottrace.db.before-v2-example": b"",
                 "privacy.enabled": b"", "privacy.capture": b"", "private.db-wal": b"",
                 "copy.ptbackup": b"", "password.wrap": b"", "example.binding": b"", "00001.sealed": b"",
                 "pottrace.db-wal": b"", "history.bin": b"SQLite format 3\x00",
                 "trace.PDB": b"", "plugin.ax": str(Path.home()).encode("utf-16-le")}
        result = self.scan(files)
        self.assertNotEqual(result.returncode, 0)
        for name in files:
            self.assertIn(name, result.stderr)
