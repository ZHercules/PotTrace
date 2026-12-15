import site
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'probes/BeautyProbe'))
sys.path.insert(0, str(ROOT / 'probes/PotPlayerProbe'))
from probe_tools import TOOLS
site.addsitedir(str(TOOLS / 'python'))

import subprocess
import tempfile
from PIL import Image
import imageio_ffmpeg


class BeautyPatternTests(unittest.TestCase):
    def setUp(self):
        self.assertTrue((ROOT / 'probes/BeautyProbe/pattern.py').is_file(), 'missing test video generator')
        import pattern
        self.pattern = pattern

    def test_identity_survives_letterbox_and_scaling(self):
        for index in (0, 15, 16, 255, 256, 1350, 4095):
            picture = Image.new('RGB', (840, 620))
            picture.paste(self.pattern.frame(index).resize((800,450)), (18,104))
            reading = self.pattern.read(picture)
            self.assertEqual(reading.frame, index)
            self.assertEqual(reading.delta, 0)
        with self.assertRaises(ValueError):
            self.pattern.frame(4096)

    def test_relative_level_is_distinct_from_full_screen_gain(self):
        picture = self.pattern.frame(25)
        picture.paste((152,)*3, (118,148,212,202))
        self.assertEqual(self.pattern.read(picture).delta, 64)
        picture.paste((152,)*3, (268,148,362,202))
        with self.assertRaises(ValueError):
            self.pattern.read(picture)

    def test_invalid_or_obscured_frames_are_not_brightness_evidence(self):
        for rect in [(0,0,480,270), (45,52,70,76), (90,80,110,104), (125,150,205,195)]:
            picture = self.pattern.frame(0)
            picture.paste((235,)*3, rect)
            with self.assertRaises(ValueError):
                self.pattern.read(picture)

    def test_h264_roundtrip_full_hd(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'fixture.mp4'
            self.pattern.make_video(path, 30, 1)
            result = subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), '-loglevel','error',
                '-i', str(path), '-vf', 'select=eq(n\\,0)+eq(n\\,16)+eq(n\\,29)', '-fps_mode','passthrough',
                '-f','rawvideo','-pix_fmt','rgb24','-'], capture_output=True, check=True, timeout=30)
            size = 1920*1080*3
            self.assertEqual(len(result.stdout), 3*size)
            for i, index in enumerate((0,16,29)):
                image = Image.frombytes('RGB',(1920,1080),result.stdout[i*size:(i+1)*size])
                sample = self.pattern.read(image)
                self.assertEqual(sample.frame,index)
                self.assertLessEqual(abs(sample.delta), 3)
