"""Build the D3D9 line list from the pinned MediaPipe Face Landmarker, offline."""
from collections import Counter
from itertools import islice
from pathlib import Path
import sys
from zipfile import ZipFile

from models import DIRECTORY, FILES, available


def topology():
    task = DIRECTORY / 'face_landmarker.task'
    expected = next(digest for url, digest in FILES.items() if url.endswith('/' + task.name))
    if not available(task, expected):
        raise SystemExit('Missing face landmarker. Run models.py fetch once.')
    with ZipFile(task) as archive:
        data = iter(archive.read('geometry_pipeline_metadata_landmarks.binarypb'))

    # Only the pinned GeometryPipelineMetadata.canonical_mesh (Mesh3d).
    # Skip the two enums and 468 XYZUV tuples, then read the triangle indices.
    def varint():
        result = 0
        for shift in range(0, 35, 7):
            byte = next(data)
            result |= (byte & 127) << shift
            if byte < 128:
                return result
        raise ValueError('Invalid mesh varint')

    if varint() != 10:
        raise ValueError('Missing canonical mesh')
    mesh_size = varint()
    data = islice(data, mesh_size)
    indices = []
    for tag in data:
        if tag in (8, 16):
            varint()
        elif tag == 29:
            bytes(islice(data, 4))
        elif tag == 32:
            indices.append(varint())
        else:
            raise ValueError('Unexpected Mesh3d field')
    if len(indices) != 898 * 3 or set(indices) != set(range(468)):
        raise ValueError('Unexpected triangle indices')
    edges = Counter()
    for start in range(0, len(indices), 3):
        a, b, c = indices[start:start + 3]
        for i, j in ((a, b), (b, c), (c, a)):
            edges[min(i, j), max(i, j)] += 1
    if Counter(edges.values()) != {1: 36, 2: 1329}:
        raise ValueError('Unexpected boundary or duplicate triangles')
    return sorted(edges)


if __name__ == '__main__':
    pairs = ','.join(f'{a},{b}' for a, b in topology())
    Path(sys.argv[1]).write_text(
        '// Generated from MediaPipe Face Landmarker (Apache-2.0).\n'
        'inline constexpr uint16_t faceEdges[] = {' + pairs + '};\n', encoding='ascii')
