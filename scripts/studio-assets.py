"""Build the component catalog from the same pinned inputs as native model tests."""
import argparse
import json
from pathlib import Path
import shutil
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'probes/BeautyProbe'))
import models
from face_fixture import CONFIG, RUNTIME, SETUP, SCRIPT, bootstrap, digest

parser = argparse.ArgumentParser()
parser.add_argument('destination', type=Path)
parser.add_argument('sdk', type=Path)
parser.add_argument('--offline-setup', type=Path)
args = parser.parse_args()
folder = args.destination
catalog = []
for member, sha in models.MEMBERS.items():
    catalog.append(dict(Name=Path(member).name, Component='Face', Hash=sha,
                        Url=models.WHEEL, Member=member, ArchiveHash=models.WHEEL_HASH))
for url, sha in models.FILES.items():
    if url.endswith('.task'):
        catalog.append(dict(Name=Path(url).name, Component='Body' if '/pose_landmarker/' in url else 'Face',
                            Hash=sha, Url=url))
for name in ('face_recognition_sface_2021dec.onnx', 'SFace-LICENSE', 'ORT-LICENSE'):
    url, sha = models.PERSON[name]
    catalog.append(dict(Name=name, Component='Person', Hash=sha, Url=url))

(folder / 'Assets.json').write_text(json.dumps(catalog, indent=2), encoding='ascii')
(folder / 'ReShade.ini').write_bytes(CONFIG + b'[PotTrace]\nOwner=PotTraceStudio\n')
shutil.copyfile(args.sdk.parent / 'LICENSE.md', folder / 'ReShade-LICENSE.md')
extension = bootstrap((ROOT / 'plugin' / SCRIPT).read_bytes(), studio=True).replace(
    b'PotTrace.PreviewStart.dll', b'PotTrace.StudioStart.dll')
(folder / SCRIPT).write_bytes(extension)
if args.offline_setup:
    # Optional local offline kit. Never include the original installer or test media.
    if digest(args.offline_setup.read_bytes()) != SETUP:
        raise ValueError('Expected pinned ReShade Addon setup')
    with ZipFile(args.offline_setup) as archive:
        runtime = archive.read('ReShade64.dll')
    if digest(runtime) != RUNTIME:
        raise ValueError('Unexpected ReShade runtime')
    cache = folder / 'offline'
    cache.mkdir()
    (cache / 'ReShade64.dll').write_bytes(runtime)
    for item in catalog:
        source = models.DIRECTORY / item['Name']
        if not models.available(source, item['Hash']):
            raise ValueError(f'Missing {source.name}')
        shutil.copyfile(source, cache / source.name)
