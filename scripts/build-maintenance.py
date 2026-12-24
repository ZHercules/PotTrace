"""Create one Update and, when applicable, one Upgrade per release identity.

Run after producing the final installation ZIPs. Never modify those ZIPs or
trust a directory of loose binaries. The small public index is written last.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED
from history_contract import require_history_reader

SETUP = Path(__file__).resolve().parents[1] / 'packaging'
MINIMUM_SOURCE = '0.3.3'
VERSION = r'(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}(?:-[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*)?'
NAME = re.compile(rf'v({VERSION})-(win1[01])-x64-(mpv|potplayer)-(dev|stable)-(studio|standard)-(lite|full)\.zip')


def version_key(version):
    if len(version) > 96 or not re.fullmatch(VERSION, version):
        raise ValueError('Invalid PotTrace version')
    core, _, pre = version.partition('-')
    parts = pre.split('.') if pre else []
    if any(p.isdigit() and len(p) > 1 and p.startswith('0') for p in parts):
        raise ValueError('Invalid prerelease identifier')
    return tuple(map(int, core.split('.'))), not pre, tuple(
        (0, int(p)) if p.isdigit() else (1, p) for p in parts)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def encode(obj):
    return json.dumps(obj, separators=(',', ':'), sort_keys=True).encode('ascii')


def archive(files):
    buf = io.BytesIO()
    with ZipFile(buf, 'w', compression=ZIP_DEFLATED) as out:
        for key, data in sorted(files.items()):
            out.writestr(ZipInfo(key), data, compress_type=ZIP_DEFLATED, compresslevel=6)
    return buf.getvalue()


def write_asset(directory, name, data):
    path = directory / name
    with path.open('xb') as out:
        out.write(data)
    sha = digest(data)
    with (directory / (name + '.sha256')).open('x', encoding='ascii') as out:
        out.write(f'{sha}  {name}\n')
    return dict(Name=name, Sha256=sha, Size=len(data))


def load_source(path, identity, blobs):
    match = NAME.fullmatch(path.name)
    if not match or match.groups()[:4] != identity:
        raise ValueError(f'Different release identity: {path.name}')
    version, variant, player, channel, product, edition = match.groups()
    check = path.with_suffix('.zip.sha256').read_text(encoding='utf-8-sig').strip().split()
    if check != [digest(path.read_bytes()), path.name]:
        raise ValueError('Source checksum mismatch: ' + path.name)
    with ZipFile(path) as source:
        files = {f.filename.replace('\\', '/'): f for f in source.infolist()}
        if len(files) != len(source.infolist()):
            raise ValueError('Duplicate archive entry')
        root = path.stem + '/'
        meta = json.loads(source.read(files[root + 'manifest.json']).decode('utf-8-sig'))
        if (meta['Product'], meta['Edition'], meta['Version'], meta.get('Variant', variant),
                meta.get('Channel', 'dev'), meta.get('Player', 'potplayer')) != (
                product.title(), edition.title(), version, variant, channel, player):
            raise ValueError('Manifest identity mismatch')
        prefix = root + ('payload/' if player == 'mpv' else '')
        seen = set()
        for item in meta['Files']:
            key = item['Path']
            if key.lower() in seen or not re.fullmatch(r'[\w ./-]+', key) or any(
                    not part or part in ('.', '..') or part.endswith(('.', ' ')) for part in key.split('/')):
                raise ValueError('Unsafe or duplicate path')
            seen.add(key.lower())
            data = source.read(files[prefix + key])
            sha = digest(data)
            if sha != item['Sha256'].lower():
                raise ValueError(f'Invalid payload: {key}')
            blobs.setdefault(sha, data)
            item.update(Sha256=sha, Size=len(data))
        require_history_reader(meta, lambda name: source.read(files[prefix + name]))
        return meta


def dependency(key):
    if key.startswith(('studio/offline/', 'app/models/')) or key == 'app/ReShade64.dll':
        name = key.rsplit('/', 1)[-1]
        if name == 'ReShade64.dll':
            return 'beauty'
        if name.startswith('pose_'):
            return 'body'
        if name.endswith('.onnx') or name in ('ORT-LICENSE', 'SFace-LICENSE'):
            return 'person'
        return 'face'
    if key.startswith(('app/SQLitePCLRaw.', 'app/e_sqlite3.', 'app/Microsoft.Data.Sqlite.',
                       'app/e_sqlcipher.', 'app/libsodium.', 'app/Sodium.Core.')):
        return 'sqlite'
    # Keep the private mpv filter in both Studio programs. It does not
    # require the large shared .NET runtime archive on Lite.
    if key.startswith('app/') and not key.startswith(('app/PotTrace', 'app/ReShade', 'app/prerender/',
            'app/Assets.json', 'app/installation.json', 'app/DirectShow-')):
        return 'runtime'
    return None


def bootstrap(player):
    shared = ['CommonDiagnostics.ps1', 'GraphicsProbe.cs', 'Environment.ps1', 'Language.ps1',
              'Maintenance.ps1', 'PackageResources.ps1', 'Setup.en-US.json', 'ReleaseVersion.cs',
              'MaintenanceEntry.ps1', 'SetupUI.ps1', 'Manager.xaml']
    files = {name: (SETUP / name).read_bytes() for name in shared}
    folder = SETUP / 'mpv' if player == 'mpv' else SETUP
    for path in folder.iterdir():
        if path.is_file() and path.suffix in ('.ps1', '.cs'):
            files[path.name] = path.read_bytes()
    return files


def build(sources, directory, minimum):
    match = NAME.fullmatch(sources[0].name)
    if not match or not re.fullmatch(VERSION, minimum):
        raise ValueError('Invalid release or minimum version')
    identity = match.groups()[:4]
    version, variant, player, channel = identity
    if not version_key(MINIMUM_SOURCE) <= version_key(minimum) <= version_key(version) or (channel == 'stable' and '-' in version):
        raise ValueError('Unsupported minimum or release channel')
    stem = f'v{version}-{variant}-x64-{player}-{channel}'
    blobs, products, groups = {}, {}, {}
    for source in sources:
        meta = load_source(source, identity, blobs)
        sku = meta['Product'], meta['Edition']
        if sku in products:
            raise ValueError('Duplicate package')
        products[sku] = meta
        for item in meta['Files']:
            group = dependency(item['Path'])
            if group:
                groups.setdefault(group, {})[item['Sha256']] = blobs[item['Sha256']]
    if ('Studio', 'Lite') in products and 'beauty' not in groups:
        raise ValueError('Studio Lite needs the matching Studio Full resource source')
    directory.mkdir(exist_ok=True, parents=True)
    base = dict(Format=1, Player=player, Variant=variant, Architecture='x64', Channel=channel,
                Version=version, Minimum=minimum, History=2)
    index = dict(base, Targets=sorted('-'.join(sku) for sku in products))
    assets = {}
    for group, members in groups.items():
        data = archive(members)
        name = f'pottrace-{group}-{digest(data)[:24]}.zip'
        if (directory / name).exists():
            if (directory / name).read_bytes() != data or (directory / (name+'.sha256')).read_text().split() != [digest(data), name]:
                raise ValueError('Conflicting shared dependency')
            assets[group] = dict(Name=name, Sha256=digest(data), Size=len(data))
        else:
            assets[group] = write_asset(directory, name, data)

    # The same resources can serve Full payloads and the external dependencies of Lite.
    extras = [dict(item, Path=item['Path'].rsplit('/', 1)[-1]) for item in
              products.get(('Studio', 'Full'), {}).get('Files', [])
              if dependency(item['Path']) in ('beauty', 'face', 'body', 'person')]
    for kind, label in [('Update', '快速更新'), ('Upgrade', '同版本升级')]:
        targets, files = [], bootstrap(player)
        for (product, edition), meta in products.items():
            standard = products.get(('Standard', edition))
            if kind == 'Upgrade' and (product != 'Studio' or not standard):
                continue
            prior = {x['Path']: x['Sha256'] for x in standard['Files']} if kind == 'Upgrade' else {}
            entries = []
            for item in meta['Files']:
                key, sha = item['Path'], item['Sha256']
                group = dependency(key)
                if not group:
                    if prior.get(key) == sha and key.startswith(('app/', 'plugin/', 'portable_config/scripts/')) and key != 'app/installation.json':
                        group = 'existing'
                    else:
                        group = 'program'
                        files['files/' + sha] = blobs[sha]
                entries.append(dict(item, Group=group))
            external = []
            if product == 'Studio' and edition == 'Lite':
                external = [dict(x, Group=dependency('studio/offline/' + x['Path'])) for x in extras]
            targets.append(dict(Product=product, Edition=edition, Files=entries, External=external,
                                HistoryProbe=bool(meta.get('HistoryProbe'))))
        if not targets:
            continue
        name = stem + '-' + kind.lower()
        files['maintenance.json'] = encode(dict(base, PackageKind=kind, Targets=targets, Assets=assets))
        for cmd, lang, action in [(kind, 'en-US', ''), (label, 'zh-CN', ''),
                                  ('Uninstall', 'en-US', ' -Uninstall'), ('卸载', 'zh-CN', ' -Uninstall')]:
            files[cmd + '.cmd'] = ('@echo off\r\nsetlocal\r\nset "PSModulePath="\r\n'
                                  'powershell.exe -NoProfile -STA -ExecutionPolicy Bypass '
                                  '-File "%~dp0MaintenanceEntry.ps1" -Interactive -Language ' + lang + action +
                                  '\r\nset "result=%errorlevel%"\r\nif not "%result%"=="0" pause\r\n'
                                  'exit /b %result%\r\n').encode('ascii')
        # The v0.3.4 importer validates the compressed and expanded sizes independently.
        if len(files) > 2048 or sum(map(len, files.values())) > 128 * 1024 * 1024:
            raise ValueError('Too much maintenance content. Move dependencies to a resource group.')
        bundle = archive({name + '/' + k: v for k, v in files.items()})
        if len(bundle) > 32 * 1024 * 1024:
            raise ValueError('Maintenance archive exceeds the v0.3.4 download limit.')
        index[kind] = write_asset(directory, name + '.zip', bundle)
        index[kind]['Targets'] = sorted(t['Product'] + '-' + t['Edition'] for t in targets)
    index['Assets'] = assets
    return write_asset(directory, stem + '-index.json', encode(index))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--minimum', default=MINIMUM_SOURCE)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('sources', nargs='+', type=Path)
    args = parser.parse_args()
    print(build(args.sources, args.output, args.minimum))
