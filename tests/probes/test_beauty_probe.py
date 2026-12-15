import site
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'probes/BeautyProbe'))
sys.path.insert(0, str(ROOT / 'probes/PotPlayerProbe'))
from probe_tools import TOOLS
site.addsitedir(str(TOOLS / 'python'))

import hashlib
import json
import subprocess
import tempfile

SID = 'S-1-5-21-112233-445566-778899-1001'
OTHER = 'S-1-5-21-112233-445566-778899-1002'


class BeautyProbeTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue((ROOT / 'probes/BeautyProbe/probe.py').exists(), 'missing player probe')
        import probe
        self.p = probe

    def test_launch_requires_distinct_account_exact_renderer_and_binaries(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            player = root / 'copy'
            player.mkdir()
            hashes = {}
            for name in ('PotPlayerMini64.exe','PotPlayer64.dll'):
                (player / name).write_bytes(name.encode())
                hashes[name] = hashlib.sha256(name.encode()).hexdigest()
            fixture = dict(source_sid=SID,renderer=15,hashes=hashes)
            check = self.p.check_target
            self.assertEqual(check(root,player,fixture,OTHER), player/'PotPlayerMini64.exe')
            for bad in (SID, '', 'invalid'):
                with self.assertRaises(ValueError):
                    check(root,player,fixture,bad)
            for fields in (dict(source_sid=''),dict(renderer=0),dict(hashes={}),dict(source_sid=OTHER)):
                with self.assertRaises(ValueError):
                    check(root,player,fixture | fields,OTHER)
            with self.assertRaises(ValueError):
                check(root/'unrelated',player,fixture,OTHER)
            ini = player/'PotPlayerMini64.ini'
            ini.touch()
            with self.assertRaises(ValueError):
                check(root,player,fixture,OTHER)
            ini.unlink()
            (player/'PotPlayer64.dll').write_bytes(b'different')
            with self.assertRaises(ValueError):
                check(root,player,fixture,OTHER)

    def experiment(self, mode='paused', fault=None):
        # Replay an independent virtual clock and visible samples, including
        # stale output before a command becomes visible on the next refresh.
        clock = 0.0
        level = previous = 0
        changed = -1.0
        count = 0

        def advance(seconds):
            nonlocal clock
            clock += max(0, seconds)

        def send(value):
            nonlocal changed, previous, level, count
            previous, level = level, value
            count += 1
            changed = clock

        def sample():
            advance(.004)
            elapsed = clock-changed
            visible = previous if elapsed < (.115 if fault == 'slow' else .01) else level
            if fault == 'never' or (fault == 'stalls' and count > 100):
                visible = 0
            if fault == 'cannot_reset' and count and level == 0:
                visible = 64
            running = mode == 'playing'
            moving = running and fault != 'frozen'
            progress = min(clock,2.1) if fault == 'freeze_during_drag' else clock
            return self.p.Sample(2 if running or fault == 'state' and count else 1,
                1000 + (int(progress*1000) if moving else int(bool(count and fault == 'clock'))),
                30 + (int(progress*30) if moving else int(bool(count and fault == 'frame'))), visible)

        rows = []
        result = self.p.measure(mode, send, sample, rows, now=lambda:clock, sleep=advance)
        return result, rows

    def test_visible_changes_with_constant_frame_and_playing_progress(self):
        for mode in ('paused','playing'):
            result, rows = self.experiment(mode)
            self.assertTrue(result['signal_passed'])
            self.assertGreaterEqual(result['settled'],100)
            self.assertLessEqual(result['p95_ms'],100)
            self.assertGreaterEqual(result['visible_hz'],10)
            self.assertEqual(rows[-1]['delta'],0)
            self.assertFalse(result['deployment_eligible'])

    def test_fails_closed_on_timing_or_pixel_mismatch(self):
        for fault in ('state','clock','frame','never','cannot_reset','slow','stalls'):
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                self.experiment(fault=fault)
        with self.assertRaises(ValueError):
            self.experiment('playing','frozen')
        with self.assertRaises(ValueError):
            self.experiment('playing','freeze_during_drag')

    def test_shader_updates_only_owned_file_and_rejects_invalid_levels(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder).resolve()/'test.txt'
            writer = self.p.ProbeShader(path)
            original = path.read_bytes()
            writer.write(96)
            self.assertNotEqual(path.read_bytes(),original)
            writer.write(0)
            self.assertEqual(path.read_bytes(),original)
            with self.assertRaises(ValueError):
                writer.write(256)
            with self.assertRaises(FileExistsError):
                self.p.ProbeShader(path)
            path.write_bytes(b'unrelated edit')
            with self.assertRaises(ValueError):
                writer.write(64)
            self.assertEqual(path.read_bytes(),b'unrelated edit')

    def test_offline_entrypoint_produces_real_clip_but_no_player_claims(self):
        script = ROOT / 'probes/BeautyProbe/run.py'
        self.assertTrue(script.exists(), 'missing isolated runner')
        completed = subprocess.run([sys.executable, str(script), 'offline', '--fps', '60'],
                                   capture_output=True, check=True, timeout=40)
        report = json.loads(completed.stdout)
        self.assertTrue(report['fixture_verified'])
        self.assertEqual(report['decoded_frames'], 60)
        self.assertIsNone(report['signal_passed'])
        self.assertFalse(report['deployment_eligible'])
        self.assertNotIn('source_sid', report)
