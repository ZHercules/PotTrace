"""Assemble a Lite or Full Windows payload. Never bundle a player's binaries or data."""
import argparse
import json
from pathlib import Path
from shutil import copy2, copytree
from zipfile import ZipFile, ZIP_DEFLATED
import subprocess
import sys
from hashlib import sha256
from mpv_prerender import DEFAULT_ARCHIVES, stage_prerender

parser = argparse.ArgumentParser()
parser.add_argument('destination', type=Path)
parser.add_argument('--product', choices=['Standard', 'Studio'], required=True)
parser.add_argument('--edition', choices=['Lite', 'Full'], required=True)
parser.add_argument('--version', required=True)
parser.add_argument('--assets', type=Path)
parser.add_argument('--native', type=Path)
parser.add_argument('--prerender-archives', type=Path, default=DEFAULT_ARCHIVES)
parser.add_argument('--published', type=Path, required=True)
args = parser.parse_args()
out = Path(__file__).resolve().parents[1] / 'out'
package = args.destination
root = package / 'payload'
if package.exists() or package.with_name(package.name + '.zip').exists():
    raise FileExistsError(package)
full = args.edition == 'Full'
host = args.published / f'mpv-host-{args.edition}'
for name in ('coreclr.dll', 'hostfxr.dll', 'PresentationFramework.dll'):
    if (host / name).exists() != full:
        raise ValueError(f'Wrong runtime payload for {args.edition}: {name}')
app = root / 'app'
config = root / 'portable_config'
(config / 'scripts').mkdir(parents=True)
copy2(out / 'mpv-build/Release/PotTrace.dll', config / 'scripts')
copytree(host, app, ignore=lambda _, items: [s for s in items if s.endswith('.pdb')])
components = ['Core']
if args.product == 'Studio':
    components.extend(['Beauty', 'Face', 'Body', 'Person'])
    assets = args.assets or out / 'mpv-assets'
    native = args.native or out / 'beauty/Release'
    stage_prerender(app / 'prerender', native, args.prerender_archives)
    panel = args.published / f'mpv-panel-{args.edition}'
    for item in panel.rglob('*'):
        if not item.is_file() or item.suffix == '.pdb':
            continue
        if item.name.startswith('PotTrace.BeautyPreview.'):
            copy2(item, app)
        elif (app / item.relative_to(panel)).read_bytes() != item.read_bytes():
            raise ValueError(f'Incompatible panel dependency: {item.name}')
    copy2(native / 'PotTrace.FaceHost.exe', app)
    copy2(native / 'MpvFace.addon64', root / 'PotTraceFace.addon64')
    copy2(assets / 'ReShade.ini', root)
    copy2(assets / 'ReShade-LICENSE.md', app)
    if full:
        copy2(assets / 'offline/ReShade64.dll', app)
        models = app / 'models'
        models.mkdir()
        for item in json.loads((assets / 'Assets.json').read_text('ascii')):
            path = assets / 'offline' / item['Name']
            if sha256(path.read_bytes()).hexdigest().lower() != item['Hash'].lower():
                raise ValueError(path.name)
            copy2(path, models)
    else:
        copy2(assets / 'Assets.json', app)
    (config / 'mpv.conf').write_text(
        'vo=gpu-next\ngpu-api=d3d11\ngpu-context=d3d11\nd3d11-output-mode=window\n'
        'd3d11-output-format=rgba8\nd3d11-output-csp=srgb\n', encoding='ascii')
(app / 'installation.json').write_text(json.dumps(dict(Product=args.product, Version=args.version,
    Edition=args.edition, Components=components, Package='')), encoding='ascii')

repo = out.parent
for script in ('Install.ps1', 'Install.cmd', 'Manage.ps1', 'MpvDiagnostics.ps1', 'MpvRepair.ps1',
               'MpvComponents.ps1', 'MpvMaintenance.ps1', 'Uninstall.cmd', '快速卸载.cmd',
               'Check.cmd', 'Manage.cmd', '兼容性检测.cmd', '组件管理.cmd'):
    copy2(repo / 'packaging/mpv' / script, package)
for script in ('PackageResources.ps1', 'Language.ps1', 'Setup.en-US.json', 'CommonDiagnostics.ps1','Environment.ps1','Maintenance.ps1','SetupUI.ps1',
               'GraphicsProbe.cs', 'ReleaseVersion.cs', 'Manager.xaml'):
    copy2(repo / 'packaging' / script, package)
copy2(repo / 'docs/mpv.md', package / 'README.md')
copy2(repo / 'docs/mpv.md', root / 'README.md')
files = [dict(Path=item.relative_to(root).as_posix(), Sha256=sha256(item.read_bytes()).hexdigest())
         for item in sorted(root.rglob('*')) if item.is_file()]
(package / 'manifest.json').write_text(json.dumps(dict(Player='mpv', Version=args.version, Variant='win11', Channel='dev', HistoryProbe=True,
    Product=args.product, Edition=args.edition, Files=files), indent=2), encoding='ascii')
subprocess.run([sys.executable, repo / 'scripts/check-package-paths.py', package], check=True)
archive = package.with_name(package.name + '.zip')
with ZipFile(archive, 'x', compression=ZIP_DEFLATED, compresslevel=6) as z:
    for item in sorted(package.rglob('*')):
        if item.is_file():
            z.write(item, item.relative_to(package.parent).as_posix())
digest = sha256(archive.read_bytes()).hexdigest()
archive.with_suffix('.zip.sha256').write_text(f'{digest}  {archive.name}\n', encoding='ascii')
print(archive, digest)
