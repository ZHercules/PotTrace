"""Self-contained release test. No private media, installer downloads or player required."""
import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from zipfile import ZipFile

REPO = Path(__file__).resolve().parents[2]


def digest(buf):
    return hashlib.sha256(buf).hexdigest()


class MaintenancePackages(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / 'output'
        self.prefix = 'v0.7.0-win11-x64-potplayer-dev'
        self.sources = []
        for product in ['Standard', 'Studio']:
            for edition in ['Full', 'Lite']:
                name = f'{self.prefix}-{product.lower()}-{edition.lower()}'
                payload = {'app/PotTrace.exe': b'app', 'app/PotTrace.dll': b'core',
                           'app/PotTrace.deps.json': edition.encode(), 'app/e_sqlite3.dll': b'sqlite',
                           'app/e_sqlcipher.dll': b'sqlcipher', 'app/libsodium.dll': b'sodium',
                           'app/Sodium.Core.dll': b'managed-sodium'}
                if edition == 'Full':
                    payload['app/coreclr.dll'] = b'framework'
                if product == 'Studio':
                    payload['studio/PotTrace.BeautyPreview.exe'] = b'beauty'
                    if edition == 'Full':
                        payload['studio/offline/ReShade64.dll'] = b'graphics'
                files = [dict(Path=k, Sha256=digest(v)) for k, v in payload.items()]
                meta = dict(Product=product, Edition=edition, Channel='dev', Version='0.7.0',
                            CaptureBackend='DirectShow', Files=files)
                path = self.root / (name + '.zip')
                with ZipFile(path, 'w') as archive:
                    for key, data in payload.items():
                        archive.writestr(name + '/' + key, data)
                    archive.writestr(name + '/manifest.json', json.dumps(meta))
                path.with_suffix('.zip.sha256').write_text(digest(path.read_bytes()) + '  ' + path.name)
                self.sources.append(path)

    def test_invalid_minimum_or_missing_resource_source_cannot_ship(self):
        self.assertNotEqual(self.build('0.3.3').returncode, 0)
        self.assertNotEqual(self.build('0.8.0').returncode, 0)
        self.assertNotEqual(self.build('0.7.0-01').returncode, 0)
        self.sources = [p for p in self.sources if 'studio-full' not in p.name]
        self.assertNotEqual(self.build().returncode, 0)

    def build(self, minimum='0.3.4'):
        return subprocess.run([sys.executable, REPO / 'scripts/build-maintenance.py', '--minimum', minimum,
                               '--output', self.out, *self.sources], capture_output=True, text=True)

    def test_single_target_package_keeps_distinct_runtime_metadata_and_skips_shared_core(self):
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        index = json.loads((self.out / (self.prefix + '-index.json')).read_bytes())
        self.assertEqual(index['Minimum'], '0.3.4')
        self.assertEqual(len(index['Targets']), 4)
        for kind in ('Update', 'Upgrade'):
            name = f'{self.prefix}-{kind.lower()}'
            package = self.out / (name + '.zip')
            self.assertEqual(index[kind]['Sha256'], digest(package.read_bytes()))
            with ZipFile(package) as z:
                meta = json.loads(z.read(name + '/maintenance.json'))
                for target in meta['Targets']:
                    if target['Edition'] == 'Lite':
                        self.assertNotIn('runtime', {entry['Group'] for entry in target['Files']})
                self.assertEqual(meta['PackageKind'], kind)
                self.assertIn(name + '/' + kind + '.cmd', z.namelist())
                self.assertIn(b'-Uninstall', z.read(f'{name}/Uninstall.cmd'))
                for retired in ('Rollback.cmd', '回退上一版.cmd', 'Rollback.ps1'):
                    self.assertNotIn(f'{name}/{retired}', z.namelist())
                blobs = [z.read(x) for x in z.namelist() if '/files/' in x]
                self.assertIn(b'beauty', blobs)
                self.assertNotIn(b'framework', blobs)
                self.assertNotIn(b'graphics', blobs)
                if kind == 'Update':
                    self.assertEqual(blobs.count(b'core'), 1)
                    self.assertIn(b'Lite', blobs)
                    self.assertIn(b'Full', blobs)
                else:
                    self.assertNotIn(b'core', blobs)
                    self.assertEqual(len(meta['Targets']), 2)
        self.assertEqual(len(list(self.out.glob('*-runtime-*.zip'))), 1)

    def test_corrupt_source_cannot_produce_an_index(self):
        with self.sources[0].open('ab') as stream:
            stream.write(b'changed')
        self.assertNotEqual(self.build().returncode, 0)
        self.assertFalse(self.out.exists() and list(self.out.glob('*-index.json')))

    def test_no_upgrade_when_only_studio_is_published(self):
        self.sources = self.sources[2:]
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(list(self.out.glob('*-upgrade.zip')))


if __name__ == '__main__':
    unittest.main()
