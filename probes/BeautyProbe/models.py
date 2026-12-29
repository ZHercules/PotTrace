"""Optional pinned Windows x64 assets. No network access except explicit fetch."""
import argparse
import hashlib
import io
from pathlib import Path
import site
import subprocess
import sys
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'probes/PotPlayerProbe'))
from probe_tools import TOOLS

DIRECTORY = TOOLS / 'beauty-runtime'
BUCKET = 'https://storage.googleapis.com/mediapipe-models/'
WHEEL = ('https://files.pythonhosted.org/packages/e2/d7/39833dd73c62f82802000b98c579a7e0beabb0b0a67b26c2536ccb0f1582/'
         'mediapipe-1.4.0-py3-none-win_amd64.whl')
WHEEL_HASH = '584822d48995141ba4ee0611b710258dfbe06ec8e413ccbe0de52a903d20daef'
MEMBERS = {
    'mediapipe/tasks/c/libmediapipe.dll': 'ac9d4a1fd9869dfce2d66ccca5bb6f658c0b66421d75a9226d8364c28021af3d',
    'mediapipe/tasks/c/dxcompiler.dll': 'b86a738ece4c05dbe2d9bbb29668a2ccb28a0740773c9b027cdc61e8d07b4d75',
    'mediapipe-1.4.0.dist-info/licenses/LICENSE': '8707eef0533987efc5b155d64761eeb6e20793f50b9bd1a68dad1cf4719d0ed8',
    'mediapipe-1.4.0.dist-info/licenses/NOTICE': 'fde7e3a98346b9eb9d1d5b3c184f7905b5a6511756519b2dcae3e50ffc8cc461',
}
FILES = {
    BUCKET + 'pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task':
        '59929e1d1ee95287735ddd833b19cf4ac46d29bc7afddbbf6753c459690d574a',
    'https://storage.googleapis.com/mediapipe-assets/pose.jpg':
        'c8a830ed683c0276d713dd5aeda28f415f10cd6291972084a40d0d8b934ed62b',
    BUCKET + 'face_landmarker/face_landmarker/float16/1/face_landmarker.task':
        '64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff',
    BUCKET + 'image_segmenter/selfie_multiclass_256x256/float32/1/selfie_multiclass_256x256.tflite':
        'c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0',
    'https://raw.githubusercontent.com/scikit-image/scikit-image/v0.22.0/skimage/data/astronaut.png':
        '88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5',
}
SFACE = 'opencv/opencv_zoo/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/face_recognition_sface/'
ORT = 'https://raw.githubusercontent.com/microsoft/onnxruntime/v1.17.3/'
PERSON = {
    'face_recognition_sface_2021dec.onnx': (
        'https://media.githubusercontent.com/media/' + SFACE + 'face_recognition_sface_2021dec.onnx',
        '0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79'),
    'SFace-LICENSE': ('https://raw.githubusercontent.com/' + SFACE + 'LICENSE',
        'cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30'),
    'onnxruntime_c_api.h': (ORT + 'include/onnxruntime/core/session/onnxruntime_c_api.h',
        '7e47eb78563da119f740dc0ddfda96800e779e0bcbd169a9a49e9c10746c4cd5'),
    'ORT-LICENSE': (ORT + 'LICENSE','2f07c72751aed99790b8a4869cf2311df85a860b22ded05fa22803587a48922c'),
    'grace_hopper.jpg': (
        'https://raw.githubusercontent.com/matplotlib/matplotlib/v3.9.2/lib/matplotlib/mpl-data/sample_data/grace_hopper.jpg',
        'a8ca6d734765703b09728ab47fe59f473d93ae3967fc24c7c0288c3c7adb7130'),
}


def person_test():
    site.addsitedir(str(TOOLS / 'python'))
    from PIL import Image
    frames = []
    for name in ('astronaut.png', 'grace_hopper.jpg'):
        with Image.open(DIRECTORY / name) as image:
            frames.append(image.convert('RGB').tobytes())
    subprocess.run([ROOT / 'out/beauty/Release/PersonSyncTests.exe', DIRECTORY],
                   input=b''.join(frames), check=True, timeout=40)


def available(path, expected):
    if path.is_symlink():
        raise ValueError('Unexpected asset link')
    if not path.exists():
        return False
    with path.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != expected:
            raise ValueError('Checksum mismatch, original retained: ' + path.name)
    return True


def install(path, content, expected):
    if hashlib.sha256(content).hexdigest() != expected:
        raise ValueError('Checksum mismatch: ' + path.name)
    if available(path, expected):
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
        f.write(content)
    try:
        tmp.rename(path)
    finally:
        tmp.unlink(missing_ok=True)


def fetch():
    DIRECTORY.mkdir(parents=True, exist_ok=True)
    if not all(available(DIRECTORY / Path(k).name, v) for k, v in MEMBERS.items()):
        with urlopen(WHEEL, timeout=120) as stream:
            data = stream.read(36_000_000)
        if hashlib.sha256(data).hexdigest() != WHEEL_HASH:
            raise ValueError('Unexpected MediaPipe wheel')
        with ZipFile(io.BytesIO(data)) as wheel:
            for name, digest in MEMBERS.items():
                install(DIRECTORY / Path(name).name, wheel.read(name), digest)
    for url, digest in FILES.items():
        path = DIRECTORY / Path(url).name
        if not available(path, digest):
            with urlopen(url, timeout=120) as stream:
                install(path, stream.read(17_000_000), digest)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=('fetch', 'verify', 'test'))
    parser.add_argument('--hardware', action='store_true')
    parser.add_argument('--person', action='store_true', help='include local SFace and the second public fixture')
    args = parser.parse_args()
    if args.action == 'fetch':
        fetch()
    if args.person:
        for name, (url, digest) in PERSON.items():
            path = DIRECTORY / name
            if not available(path, digest):
                if args.action != 'fetch':
                    raise SystemExit('Missing person matching assets. Run models.py fetch --person first.')
                with urlopen(url, timeout=120) as stream:
                    install(path, stream.read(40_000_000), digest)
    for name, digest in (MEMBERS | FILES).items():
        if not available(DIRECTORY / Path(name).name, digest):
            raise SystemExit('Missing optional assets. Run models.py fetch once.')
    print('Verified MediaPipe 1.4.0, face, pose and segmentation models, notices and public fixtures.', flush=True)
    if args.action == 'test':
        if args.person:
            person_test()
        site.addsitedir(str(TOOLS / 'python'))
        from PIL import Image, ImageOps
        with Image.open(DIRECTORY / 'pose.jpg') as image:
            frame = ImageOps.pad(image.convert('RGB'), (384, 216))
            subprocess.run([ROOT / 'out/beauty/Release/BodyTests.exe', DIRECTORY],
                           input=frame.tobytes(), check=True, timeout=40)
        with Image.open(DIRECTORY / 'astronaut.png') as image:
            rgb = image.convert('RGB').tobytes()
        subprocess.run([ROOT / 'out/beauty/Release/MakeupMaskTests.exe', DIRECTORY],
                       input=rgb, check=True, timeout=30)
        if (ROOT / 'out/beauty/Release/PotTrace.FaceHost.exe').is_file():
            subprocess.run([sys.executable, ROOT / 'probes/BeautyProbe/makeup_live.py'], check=True, timeout=45)
        for mode in ('semantic', 'local'):
            subprocess.run([ROOT / 'out/beauty/Release/BeautyModelTests.exe', DIRECTORY,
                            ROOT / 'native/PotTrace.Beauty/Beauty.hlsl', 'hardware' if args.hardware else 'warp', mode],
                           input=rgb, check=True, timeout=75)


if __name__ == '__main__':
    main()
