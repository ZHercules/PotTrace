"""Verify both Windows release ZIPs, including their SHA-256 sidecars."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify(path, version, edition):
    with zipfile.ZipFile(path) as archive:
        prefix = path.stem + "/"
        names = [n for n in archive.namelist() if not n.endswith("/")]
        require(len(set(names)) == len(names) and all(n.startswith(prefix) for n in names), "Wrong ZIP layout")
        files = {n[len(prefix):] for n in names}
        manifest = json.loads(archive.read(prefix + "manifest.json").decode("utf-8-sig"))
        require(manifest["Version"] == version and manifest.get("Edition") == edition, "Wrong edition or version")
        require(manifest["CaptureBackend"] == "DirectShow", "Wrong collector")
        payload = {f["Path"]: f["Sha256"].lower() for f in manifest["Files"]}
        require(set(payload) == {n for n in files if n.startswith(("app/", "plugin/"))}, "Incomplete manifest")
        require({"app/PotTrace.exe", "app/PotTrace.dll", "app/e_sqlite3.dll", "plugin/PotTrace.Collector.ax",
                 "plugin/PotTrace.Bridge.dll", "plugin/PlaybackStatistics - PotTrace.as",
                 "快速安装.cmd", "快速卸载.cmd", "Install.ps1", "Uninstall.ps1", "QuickSetup.ps1",
                 "CollectorConfig.ps1"} <= files, "Missing package files")
        for name, digest in payload.items():
            require(hashlib.sha256(archive.read(prefix + name)).hexdigest() == digest, name)
        options = json.loads(archive.read(prefix + "app/PotTrace.runtimeconfig.json"))["runtimeOptions"]
        runtime = {"app/coreclr.dll", "app/hostfxr.dll", "app/PresentationFramework.dll"}
        if edition == "Lite":
            require(not runtime.intersection(files), "Bundled runtime in Lite")
            frameworks = options["frameworks"]
        else:
            require(runtime <= files, "Missing Full runtime")
            frameworks = options["includedFrameworks"]
            require({n.split("/")[1] for n in files if n.startswith("app/") and n.count("/") > 1}
                    == {"zh-Hans"}, "Unexpected bundled language resources")
        require(any(f["name"] == "Microsoft.WindowsDesktop.App" and f["version"].startswith("10.")
                    for f in frameworks), "Wrong desktop runtime")
    checksum = hashlib.sha256(path.read_bytes()).hexdigest()
    require(Path(str(path) + ".sha256").read_text().strip() == f"{checksum}  {path.name}", "Invalid checksum")
    print(f"{edition}: {len(files)} files, {path.stat().st_size / 2**20:.2f} MiB, {checksum}")
    return {name: digest for name, digest in payload.items() if name.startswith("plugin/")}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("--dir", type=Path, default=Path("artifacts"))
    args = parser.parse_args()
    stem = f"v{args.version}-win11-x64-potplayer-dev"
    lite = verify(args.dir / f"{stem}-lite.zip", args.version, "Lite")
    full = verify(args.dir / f"{stem}-full.zip", args.version, "Full")
    require(lite == full, "Collector differs between editions")
