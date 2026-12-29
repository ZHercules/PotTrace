"""Self-contained release test. No private media, installer downloads or player required."""
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from zipfile import ZipFile

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'scripts'))
from launchers import write_launchers


def digest(buf):
    return hashlib.sha256(buf).hexdigest()


class MaintenancePackages(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / 'output'
        self.make_sources('potplayer')

    def make_sources(self, player):
        self.prefix = f'v0.7.0-win11-x64-{player}-dev'
        self.sources = []
        for product in ['Standard', 'Studio']:
            for edition in ['Full', 'Lite']:
                name = f'{self.prefix}-{product.lower()}-{edition.lower()}'
                payload = {'app/PotTrace.exe': b'app', 'app/PotTrace.dll': b'core',
                           'app/PotTrace.Storage.dll': b'storage',
                           'app/SQLitePCLRaw.provider.e_sqlcipher.dll': b'provider',
                           'app/PotTrace.runtimeconfig.json': b'{"runtimeOptions":{"configProperties":{"PotTrace.HistoryFormat":"PTC1"}}}',
                           'app/PotTrace.deps.json': edition.encode(), 'app/e_sqlite3.dll': b'sqlite',
                           'app/e_sqlcipher.dll': b'sqlcipher', 'app/libsodium.dll': b'sodium',
                           'app/Sodium.Core.dll': b'managed-sodium'}
                if edition == 'Full':
                    payload['app/coreclr.dll'] = b'framework'
                if product == 'Studio' and player == 'mpv':
                    payload['app/prerender/python312.zip'] = b'private'
                    payload['app/prerender/portable.vs'] = b''
                    if edition == 'Full':
                        payload['app/ReShade64.dll'] = b'graphics'
                elif product == 'Studio':
                    payload['studio/PotTrace.BeautyPreview.exe'] = b'beauty'
                    if edition == 'Full':
                        payload['studio/offline/ReShade64.dll'] = b'graphics'
                files = [dict(Path=k, Sha256=digest(v)) for k, v in payload.items()]
                meta = dict(Product=product, Edition=edition, Channel='dev', Version='0.7.0',
                            CaptureBackend='DirectShow', HistoryProbe=True, Files=files)
                if player == 'mpv':
                    meta['Player'] = player
                    del meta['CaptureBackend']
                prefix = name + ('/payload/' if player == 'mpv' else '/')
                path = self.root / (name + '.zip')
                with ZipFile(path, 'w') as archive:
                    for key, data in payload.items():
                        archive.writestr(prefix + key, data)
                    archive.writestr(name + '/manifest.json', json.dumps(meta))
                path.with_suffix('.zip.sha256').write_text(digest(path.read_bytes()) + '  ' + path.name)
                self.sources.append(path)

    def test_invalid_minimum_or_missing_resource_source_cannot_ship(self):
        self.assertNotEqual(self.build('0.3.2').returncode, 0)
        self.assertNotEqual(self.build('0.3.3-rc.1').returncode, 0)
        self.assertNotEqual(self.build('0.8.0').returncode, 0)
        self.assertNotEqual(self.build('0.7.0-01').returncode, 0)
        self.sources = [p for p in self.sources if 'studio-full' not in p.name]
        self.assertNotEqual(self.build().returncode, 0)

    def build(self, minimum=None):
        args = ['--minimum', minimum] if minimum else []
        return subprocess.run([sys.executable, REPO / 'scripts/build-maintenance.py', *args,
                               '--output', self.out, *self.sources], capture_output=True, text=True)

    def test_single_target_package_keeps_distinct_runtime_metadata_and_skips_shared_core(self):
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        index = json.loads((self.out / (self.prefix + '-index.json')).read_bytes())
        self.assertEqual(index['Minimum'], '0.3.3')
        self.assertEqual(len(index['Targets']), 4)
        for kind in ('Update', 'Upgrade'):
            name = f'{self.prefix}-{kind.lower()}'
            package = self.out / (name + '.zip')
            self.assertEqual(index[kind]['Sha256'], digest(package.read_bytes()))
            with ZipFile(package) as z:
                meta = json.loads(z.read(name + '/maintenance.json'))
                self.assertEqual(meta['Minimum'], index['Minimum'])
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

    def test_setup_launchers_keep_player_specific_uninstall_and_cli_behavior(self):
        for mpv in (False, True):
            folder = self.root / ('mpv' if mpv else 'potplayer')
            folder.mkdir()
            write_launchers(folder, mpv=mpv)
            self.assertEqual((folder / 'Install.cmd').exists(), not mpv)
            for name in ('Uninstall.cmd', '快速卸载.cmd'):
                commands = [line for line in (folder / name).read_text('ascii').splitlines()
                            if line.startswith('powershell.exe')]
                action = 'QuickRemove' if mpv else 'Uninstall'
                path = '-MpvDirectory' if mpv else '-ConfirmRemoval -PotPlayerPath'
                self.assertTrue(commands[0].endswith(f'-Action {action} {path} "%~1"'))
                self.assertTrue(commands[1].endswith(f'-Action {action}'))

    def test_maintenance_launchers_isolate_powershell_and_propagate_failure(self):
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        for kind, label in [('Update', '快速更新'), ('Upgrade', '同版本升级')]:
            name = f'{self.prefix}-{kind.lower()}'
            with ZipFile(self.out / (name + '.zip')) as bundle:
                for entry in (kind, label, 'Uninstall', '卸载'):
                    with self.subTest(entry=entry, kind=kind):
                        launcher = bundle.read(f'{name}/{entry}.cmd')
                        before, command, after = launcher.decode('ascii').partition('powershell.exe')
                        self.assertTrue(command)
                        self.assertIn('setlocal', before)
                        self.assertIn('set "PSModulePath="', before)
                        self.assertIn('exit /b', after)
                        if sys.platform != 'win32':
                            continue
                        # Exercise the generated wrapper without opening a picker or modifying a player.
                        (self.root / 'start.cmd').write_bytes(launcher)
                        (self.root / 'MaintenanceEntry.ps1').write_text(
                            'param([switch]$Interactive,[string]$Language,[switch]$Uninstall)\n'
                            'if (!$Interactive -or $env:PSModulePath -like "*foreign-modules*") {exit 2}\n'
                            'Get-Command Get-FileHash -ErrorAction Stop | Out-Null\n'
                            'exit 19\n', encoding='ascii')
                        run = subprocess.run(['cmd.exe', '/d', '/c', 'start.cmd'], cwd=self.root,
                                             env=dict(os.environ, PSModulePath=str(self.root / 'foreign-modules')),
                                             input=b'\r\n', capture_output=True, timeout=20)
                        self.assertEqual(run.returncode, 19, run.stderr)

    def test_mpv_private_files_ship_in_studio_updates_and_upgrades(self):
        self.make_sources('mpv')
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        for operation in ('update', 'upgrade'):
            name = f'{self.prefix}-{operation}'
            with ZipFile(self.out / (name + '.zip')) as package:
                meta = json.loads(package.read(name + '/maintenance.json'))
                for target in meta['Targets']:
                    private = [f for f in target['Files'] if f['Path'].startswith('app/prerender/')]
                    self.assertEqual(len(private), 2 if target['Product'] == 'Studio' else 0)
                    for item in private:
                        self.assertEqual(item['Group'], 'program')
                        self.assertEqual(digest(package.read(f"{name}/files/{item['Sha256']}")), item['Sha256'])
                    if target['Edition'] == 'Lite':
                        self.assertNotIn('runtime', {f['Group'] for f in target['Files']})

    def test_incomplete_protected_history_cannot_ship(self):
        source = self.sources[0]
        with ZipFile(source) as archive:
            original = {name: archive.read(name) for name in archive.namelist()}
        prefix = source.stem + '/'
        for missing in ('HistoryProbe', 'app/PotTrace.Storage.dll', 'app/libsodium.dll', 'app/Sodium.Core.dll',
                        'app/SQLitePCLRaw.provider.e_sqlcipher.dll',
                        'app/e_sqlcipher.dll', 'app/PotTrace.runtimeconfig.json'):
            with self.subTest(missing=missing):
                files = original.copy()
                meta = json.loads(files[prefix + 'manifest.json'])
                if missing == 'HistoryProbe':
                    del meta[missing]
                elif missing.endswith('.json'):
                    files[prefix + missing] = b'{"runtimeOptions":{}}'
                    next(f for f in meta['Files'] if f['Path'] == missing)['Sha256'] = digest(files[prefix + missing])
                else:
                    del files[prefix + missing]
                    meta['Files'] = [f for f in meta['Files'] if f['Path'] != missing]
                files[prefix + 'manifest.json'] = json.dumps(meta)
                with ZipFile(source, 'w') as archive:
                    for name, content in files.items():
                        archive.writestr(name, content)
                source.with_suffix('.zip.sha256').write_text(digest(source.read_bytes()) + '  ' + source.name)
                self.out = self.root / ('out-' + Path(missing).name)
                self.assertNotEqual(self.build().returncode, 0)
                self.assertFalse(list(self.out.glob('*-index.json')))

    def test_no_upgrade_when_only_studio_is_published(self):
        self.sources = self.sources[2:]
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(list(self.out.glob('*-upgrade.zip')))


if __name__ == '__main__':
    unittest.main()
