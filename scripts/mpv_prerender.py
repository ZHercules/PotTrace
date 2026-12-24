"""Stage the private x64 VapourSynth runtime used by mpv Studio."""
import argparse
from hashlib import sha256
from io import BytesIO
from pathlib import Path
from zipfile import ZipFile

REPO = Path(__file__).resolve().parents[1]
DEFAULT_ARCHIVES = REPO / 'out/prerender-pp'
PYTHON = ('python-3.12.10-embed-amd64.zip',
          '4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3')
VAPOURSYNTH = ('VapourSynth64-Portable-R70.zip',
               '5930dc57f27173bc54fb1ceb743c3841c072ab21044dff3aabb667aeee679540')


def verified_archive(folder, name, expected):
    path = folder / name
    if not path.is_file():
        raise FileNotFoundError(f'Missing {path}. See docs/mpv-prerender-runtime.md')
    data = path.read_bytes()
    if sha256(data).hexdigest() != expected:
        raise ValueError(f'SHA-256 mismatch for {path}')
    return ZipFile(BytesIO(data))


def stage_prerender(destination, native, archives=DEFAULT_ARCHIVES):
    # Verify both inputs and read only the pinned members before writing any files.
    # Keep Python's isolated ._pth and VapourSynth's portable marker intact.
    with verified_archive(archives, *PYTHON) as python, verified_archive(archives, *VAPOURSYNTH) as vs:
        files = {key: python.read(key) for key in (
            'python312.dll', 'python312._pth', 'python312.zip', '_ctypes.pyd',
            'libffi-8.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')}
        files['Python-LICENSE.txt'] = python.read('LICENSE.txt')
        for key in ('VSScript.dll', 'portable.vs', 'msvcp140.dll'):
            files[key] = vs.read(key)
        with ZipFile(BytesIO(vs.read('wheel/VapourSynth-70-cp312-cp312-win_amd64.whl'))) as wheel:
            binding = 'vapoursynth.cp312-win_amd64.pyd'
            files[binding] = wheel.read(binding)
            files['vapoursynth.dll'] = wheel.read('VapourSynth-70.data/data/Lib/site-packages/vapoursynth.dll')
            files['VapourSynth-LICENSE.txt'] = wheel.read('VapourSynth-70.dist-info/COPYING.LESSER')
    files['StudioFrames.py'] = (REPO / 'native/PotTrace.Beauty/StudioFrames.py').read_bytes()
    files['PotTrace.Render.dll'] = (native / 'PotTrace.Render.dll').read_bytes()
    # R70 checks that this directory exists. Carry the notice through ZIP,
    # installer and repair without adding any autoloaded plug-ins.
    files['vs-coreplugins/README.md'] = (REPO / 'docs/mpv-prerender-runtime.md').read_bytes()
    for key, data in files.items():
        path = destination / key
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path, help='mpv portable copy/app/prerender')
    parser.add_argument('--native', type=Path, required=True, help='StudioFrames build output')
    parser.add_argument('--archives', type=Path, default=DEFAULT_ARCHIVES)
    args = parser.parse_args()
    stage_prerender(args.destination, args.native, args.archives)
