"""Opt-in EVR experiment. The normal installer never calls this script."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import sqlite3
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "out"
SETUP = "838cff900d7a3f43825ec53bdeb48cf16db0583096005b05d144f0336312bddc"
RUNTIME = "3077d9683d2a567dc86c2d936d817b6e9cb7bdd31f060eb8223f6abd6addc75b"
ORIGINAL = "7db9eff7580e95abc36c490302abdd49ff232b9a03c8c7c94eef2c7d4d1dcf90"
SCRIPT = "PlaybackStatistics - PotTrace.as"
START = "PotTrace.PreviewStart.dll"
CONFIG = b"""[GENERAL]
NoReloadOnInit=1
[INPUT]
KeyOverlay=0,0,0,0
KeyScreenshot=0,0,0,0
GamepadNavigation=0
[OVERLAY]
TutorialProgress=4
ShowFPS=0
ShowClock=0
"""


def require(check, message):
    if not check:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def bootstrap(script, hotkeys=True, *, studio=False):
    require(digest(script.replace(b"\r\n", b"\n")) == ORIGINAL, "unexpected statistics extension")
    graphics = (b"uintptr faceGraphics = 0;\n" + script.replace(
        b"    bridge = HostLoadLibrary",
        b'    faceGraphics = HostLoadLibrary(HostGetScriptFolder() + "\\\\ReShade64.dll");\n'
        b"    bridge = HostLoadLibrary", 1))
    if studio:
        # StudioStart checks the renderer before loading graphics.
        graphics = script
    if not hotkeys:
        return graphics
    return (b"uintptr previewStart = 0;\n" + graphics.replace(
        b"    bridge = HostLoadLibrary",
        b'    previewStart = HostLoadLibrary(HostGetScriptFolder() + "\\\\PotTrace.PreviewStart.dll");\n'
        b'    if (previewStart != 0) {\n'
        b'        uintptr listen = HostGetProcAddress(previewStart, "PotTrace_StartPreview");\n'
        b'        if (listen != 0) HostCallProcInt(listen, "");\n'
        b'    }\n    bridge = HostLoadLibrary', 1))


def swap(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        file.write(data)
    try:
        os.replace(file.name, path)
    finally:
        Path(file.name).unlink(missing_ok=True)


def setup(player, case, installer, add_hotkeys=False):
    import site
    site.addsitedir(str(ROOT / ".tools/python"))
    import psutil
    player, case = player.resolve(strict=True), case.resolve(strict=True)
    require(player.parent.parent == OUT and player.parent.name.startswith("installed-collector-")
            and case.parent == OUT and case.name.startswith("beauty-"), "test fixture required")
    plugin = player / "Extension/Playback/Statistics"
    for folder in (plugin, plugin.parent, plugin.parent.parent, case, player, case/"face-preview"):
        require(folder.resolve() == folder and not folder.is_junction(), "unexpected redirect")
    require(digest((player/"PotPlayer64.dll").read_bytes()) ==
            "a8db6c0503449a5e83c3f053aa1e1671a23c06c33a1f36a5ec4e92cde6d23d12"
            and digest((player/"PotPlayerMini64.exe").read_bytes()) ==
            "6f0f63bee95d6715e0656f8b0bcbcce0cc3b27f03f012c8b8c4c34557a2e1cb7"
            and "[PotTraceFixture]" in (player/"PotPlayerMini64.ini").read_text(encoding="utf-16")
            and "Channel=beauty22859-" in (plugin/"pottrace-bridge.ini").read_text(encoding="utf-16")
            and Path(json.loads((plugin/"pottrace-install.json").read_text(encoding="utf-8-sig"))["DataRoot"])
            == case/"Data", "incorrect player or channel")
    for proc in psutil.process_iter(["name", "exe"]):
        if (proc.info["name"] or "").lower() in ("potplayermini64.exe", "pottrace.beautypreview.exe",
                                                "pottrace.facehost.exe", "pottrace.exe"):
            require(proc.info["exe"] and not Path(proc.info["exe"]).is_relative_to(OUT),
                    "close test player and test helpers first")
    script, launcher = plugin/SCRIPT, case/"BeautyPanel.ps1"
    dll, addon, config = plugin/"ReShade64.dll", player/"PotTraceFace.addon64", player/"ReShade.ini"
    backup = case/"before-face"
    start_dll = plugin / START
    if add_hotkeys:
        require(backup.is_dir() and backup.resolve() == backup and not start_dll.exists()
                and not (backup/START).exists(), "expected the previous face fixture")
        old = (backup/SCRIPT).read_bytes()
        require(script.read_bytes() == bootstrap(old, hotkeys=False)
                and launcher.read_bytes() == updated((backup/launcher.name).read_bytes())
                and digest(dll.read_bytes()) == RUNTIME and addon.read_bytes() == (backup/addon.name).read_bytes(),
                "external change, keep files intact")
        binary = (OUT/"beauty/Release"/START).read_bytes()
        swap(backup/START, binary)
        swap(start_dll, binary)
        try:
            swap(script, bootstrap(old))
        except Exception:
            start_dll.rename(backup/("failed-"+START))
            raise
        return
    if installer is None:
        require(backup.is_dir() and backup.resolve() == backup, "no backup")
        old = (backup/SCRIPT).read_bytes()
        before = (backup/launcher.name).read_bytes()
        has_keys = (backup/START).is_file()
        require(script.read_bytes() == bootstrap(old, has_keys) and launcher.read_bytes() == updated(before)
                and (not has_keys or start_dll.read_bytes() == (backup/START).read_bytes())
                and digest(dll.read_bytes()) == RUNTIME and addon.read_bytes() == (backup/addon.name).read_bytes(),
                "external change, keep files intact")
        files = [dll, addon, config] + ([start_dll] if has_keys else [])
        destinations = {p: backup / ("removed-" + p.name) for p in files if p.exists()}
        require(not any(p.exists() for p in destinations.values()), "previous rollback files exist")
        swap(script, old)
        swap(launcher, before)
        for file, destination in destinations.items():
            file.rename(destination)
        return
    require(not backup.exists() and not any(p.exists() for p in
            (dll, start_dll, config, player/"d3d9.dll", player/"ReShadePreset.ini", player/"ReShade.log"))
            and not any(player.glob("*.addon*")), "fixture already modified")
    require(digest(installer.read_bytes()) == SETUP, "expected official 6.9.0 Addon setup")
    with zipfile.ZipFile(installer) as archive:
        graphics = archive.read("ReShade64.dll")
    require(digest(graphics) == RUNTIME, "graphics runtime changed")
    for binary in ("PotTrace.BeautyPreview.exe", "PotTrace.FaceHost.exe"):
        require((case/"face-preview"/binary).is_file(), "publish preview and host first")
    original, start = script.read_bytes(), launcher.read_bytes()
    files = {dll: graphics, addon: (OUT/"beauty/Release"/addon.name).read_bytes(), config: CONFIG,
             start_dll: (OUT/"beauty/Release"/START).read_bytes(),
             script: bootstrap(original), launcher: updated(start)}
    backup.mkdir()
    for path, data in ((script, original), (launcher, start), (addon, files[addon]), (start_dll, files[start_dll])):
        (backup/path.name).write_bytes(data)
    with sqlite3.connect((case/"Data/pottrace.db").as_uri()+"?mode=ro", uri=True) as db, \
            sqlite3.connect(backup/"pottrace.db") as dest:
        db.backup(dest)
        require(dest.execute("pragma integrity_check").fetchone() == ("ok",), "test DB backup failed")
    written = []
    try:
        for path, data in files.items():
            swap(path, data)
            written.append(path)
            require(path.read_bytes() == data, "file verification failed")
    except Exception:
        for path in reversed(written):
            if path in (launcher, script):
                swap(path, (backup/path.name).read_bytes())
            elif path.read_bytes() == files[path]:
                path.rename(backup/("failed-"+path.name))
        raise


def updated(data):
    old = b"live\\PotTrace.BeautyPreview.exe"
    require(data.count(old) == 1 and re.search(rb"""(?:^|[\s'"])""" + re.escape(old) + rb"""(?:$|[\s'"])""", data),
            "unexpected test launcher")
    return data.replace(old, b"face-preview\\PotTrace.BeautyPreview.exe")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("player", type=Path)
    parser.add_argument("case", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--setup", type=Path)
    mode.add_argument("--restore", action="store_true")
    mode.add_argument("--add-hotkeys", action="store_true")
    args = parser.parse_args()
    setup(args.player, args.case, args.setup, args.add_hotkeys)
    print("Test fixture restored" if args.restore else "Test fixture prepared")
