# mpv Studio private runtime

Studio Lite and Full include the same x64 files with the Beauty component.
The installer manages them under `app/prerender` in the portable copy.
It makes no Python or VapourSynth system installation and leaves `PATH`
unchanged. Standard and Core-only installations omit these files.

VapourSynth R70 expects the `vs-coreplugins` directory to exist. This notice
is the only file supplied in that directory. Studio needs no additional
autoloaded plug-ins. The Python distribution retains its isolated
`python312._pth` file and VapourSynth retains its `portable.vs` marker.

## Build inputs

Place both original archives in `out/prerender-pp` or pass their directory
to `scripts/publish-mpv.ps1 -Product Studio` with `-PrerenderArchives`.
The packager checks both SHA-256 digests before extracting individual files.
Installation and repair use the copies in the package.

| Archive | SHA-256 |
| --- | --- |
| [VapourSynth64-Portable-R70.zip](https://github.com/vapoursynth/vapoursynth/releases/download/R70/VapourSynth64-Portable-R70.zip) | `5930dc57f27173bc54fb1ceb743c3841c072ab21044dff3aabb667aeee679540` |
| [python-3.12.10-embed-amd64.zip](https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip) | `4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3` |

The native renderer comes from the `StudioFrames` CMake target. To stage
a test copy after a Release build, run this command from the repository root.

```powershell
python scripts/mpv_prerender.py out/mpv-test/app/prerender --native out/beauty/Release
```

## Third-party software

- [VapourSynth R70 source](https://github.com/vapoursynth/vapoursynth/tree/R70),
  copyright Fredrik Mellbin and contributors, LGPL 2.1 or later.
  The unchanged CPython 3.12 wheel supplies the binding and core library.
  See `VapourSynth-LICENSE.txt` for the license.
- [CPython 3.12.10 source](https://github.com/python/cpython/tree/v3.12.10),
  copyright Python Software Foundation and contributors. See
  `Python-LICENSE.txt` for the Python and libffi notices.
- The original Windows archives supply Microsoft's `msvcp140.dll`
  (VapourSynth) and `vcruntime140.dll` and `vcruntime140_1.dll` (Python).
