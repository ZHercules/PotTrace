"""Verify the mpv ZIP matrix, including the installed app and runtime identity."""
import argparse
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile
from verify_editions import cet_enabled, require_history_reader


def verify_prerender(payload, studio, read):
    prefix = 'app/prerender/'
    private = {k.removeprefix(prefix) for k in payload if k.startswith(prefix)}
    expected = {'PotTrace.Render.dll', 'StudioFrames.py', 'VSScript.dll', 'vapoursynth.dll',
                'vapoursynth.cp312-win_amd64.pyd', 'portable.vs', 'vs-coreplugins/README.md',
                'python312.dll', 'python312._pth', 'python312.zip', 'libffi-8.dll', '_ctypes.pyd',
                'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll',
                'Python-LICENSE.txt', 'VapourSynth-LICENSE.txt'} if studio else set()
    assert private == expected, private ^ expected
    for key in payload:
        if not key.startswith(prefix):
            assert Path(key).name not in {'StudioFrames.py', 'PotTrace.Render.dll', 'VSScript.dll',
                                           'python312.dll', 'vapoursynth.dll', 'python.exe'}, key
    if studio:
        path = read(prefix + 'python312._pth').decode('ascii')
        assert [s.strip() for s in path.splitlines() if s.strip() and not s.startswith('#')] == ['python312.zip', '.']
        assert read(prefix + 'portable.vs') == b''


def verify(folder, version, product, edition):
    name = f'v{version}-win11-x64-mpv-dev-{product.lower()}-{edition.lower()}'
    path = folder / (name + '.zip')
    expected = path.with_suffix('.zip.sha256').read_text('ascii').strip()
    assert expected == f'{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}', 'Bad archive digest'
    with ZipFile(path) as archive:
        prefix = name + '/'
        assert all(k.startswith(prefix) for k in archive.namelist())
        files = {k.removeprefix(prefix) for k in archive.namelist()}
        assert len(files) == len(archive.namelist())
        assert {'Install.ps1', 'Install.cmd', 'manifest.json', 'README.md'} <= files
        assert not any(k.endswith(('.pdb', '.db', '.log', '/mpv.exe', '/mpv.id')) for k in files)
        manifest = json.loads(archive.read(prefix + 'manifest.json'))
        assert manifest['Player'] == 'mpv'
        require_history_reader(manifest, lambda name: archive.read(prefix + 'payload/' + name))
        payload = {f['Path']: f['Sha256'] for f in manifest['Files']}
        assert set(payload) == {k[8:] for k in files if k.startswith('payload/')}
        for key, digest in payload.items():
            assert hashlib.sha256(archive.read(prefix + 'payload/' + key)).hexdigest() == digest, key
        assert {'app/PotTrace.exe', 'portable_config/scripts/PotTrace.dll'} <= payload.keys()
        info = json.loads(archive.read(prefix + 'payload/app/installation.json'))
        for record in (manifest, info):
            assert (record['Product'], record['Edition'], record['Version']) == (product, edition, version)
        lite = edition == 'Lite'
        studio = product == 'Studio'
        verify_prerender(payload, studio, lambda name: archive.read(prefix + 'payload/' + name))
        for host in ['PotTrace.exe'] + (['PotTrace.BeautyPreview.exe'] if studio else []):
            assert cet_enabled(archive.read(prefix + 'payload/app/' + host)), host
        assert info['Components'] == (['Core', 'Beauty', 'Face', 'Body', 'Person'] if studio else ['Core'])
        for key in ('coreclr.dll', 'hostfxr.dll', 'PresentationFramework.dll'):
            assert ('app/' + key in payload) == (not lite), key
        for key in ('app/PotTrace.BeautyPreview.exe', 'app/PotTrace.FaceHost.exe', 'PotTraceFace.addon64',
                    'ReShade.ini', 'portable_config/mpv.conf'):
            assert (key in payload) == studio, key
        for key in ('PackageResources.ps1', 'Language.ps1', 'Setup.en-US.json', 'CommonDiagnostics.ps1','Environment.ps1',
                    'ReleaseVersion.cs', 'GraphicsProbe.cs', 'MpvDiagnostics.ps1', 'MpvRepair.ps1',
                    'Manager.xaml', 'Manage.ps1', 'Check.cmd', 'Manage.cmd', '兼容性检测.cmd', '组件管理.cmd',
                    'MpvComponents.ps1', 'MpvMaintenance.ps1', 'Uninstall.cmd', '快速卸载.cmd'):
            assert key in files, key
        for program in (['PotTrace', 'PotTrace.BeautyPreview'] if studio else ['PotTrace']):
            runtime = json.loads(archive.read(prefix + 'payload/app/' + program + '.runtimeconfig.json'))['runtimeOptions']
            assert ('includedFrameworks' in runtime) == (not lite)
            if lite:
                assert any(x['name'] == 'Microsoft.WindowsDesktop.App' and x['version'].startswith('10.')
                           for x in runtime['frameworks'])
        assert ('app/ReShade64.dll' in payload) == (studio and not lite)
        assert ('app/Assets.json' in payload) == (studio and lite)
        models = {key[11:] for key in payload if key.startswith('app/models/')}
        if lite or not studio:
            assert not models
        if studio:
            if lite:
                catalog = json.loads(archive.read(prefix + 'payload/app/Assets.json'))
                models = {item['Name'] for item in catalog}
            assert len(models) == 9
            assert {'face_landmarker.task', 'pose_landmarker_lite.task',
                    'face_recognition_sface_2021dec.onnx', 'libmediapipe.dll'} <= models
        print(f'{name} {path.stat().st_size / 1048576:.2f} MiB OK')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('version')
    parser.add_argument('--folder', type=Path, default=Path('artifacts'))
    parser.add_argument('--edition', choices=('Lite', 'Full', 'Both'), default='Both')
    options = parser.parse_args()
    for sku in ('Standard', 'Studio'):
        for variant in ('Lite', 'Full'):
            if options.edition in ('Both', variant):
                verify(options.folder, options.version, sku, variant)
