"""Verify Windows release ZIPs, including their SHA-256 sidecars."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify(path, version, edition, product):
    with zipfile.ZipFile(path) as archive:
        prefix = path.stem + "/"
        names = [n for n in archive.namelist() if not n.endswith("/")]
        require(len(set(names)) == len(names) and all(n.startswith(prefix) for n in names), "Wrong ZIP layout")
        files = {n[len(prefix):] for n in names}
        manifest = json.loads(archive.read(prefix + "manifest.json").decode("utf-8-sig"))
        require(manifest["Version"] == version and manifest.get("Edition") == edition, "Wrong edition or version")
        require(manifest["CaptureBackend"] == "DirectShow", "Wrong collector")
        require(manifest.get("Product") == product and manifest.get("Channel") == "dev", "Wrong product")
        require({"Install.cmd", "Manage.cmd", "Check.cmd", "Uninstall.cmd", "Language.ps1", "Setup.en-US.json",
                 "README.md", "README_EN.md", "兼容性检测.cmd", "Compatibility.ps1", "ReleaseVersion.cs", "StudioProfile.cs", "GraphicsProbe.cs", "RendererRepair.ps1",
                 "Manager.ps1", "Manager.xaml", "Components.ps1", "CommonDiagnostics.ps1", "Environment.ps1", "PackageResources.ps1", "Rollback.ps1", "组件管理.cmd"} <= files, "Missing setup")
        extras = {n for n in files if n.startswith("studio/")}
        if product == "Studio":
            require({"studio/PotTraceFace.addon64", "studio/PotTrace.StudioStart.dll", "studio/PotTrace.FaceHost.exe",
                     "studio/PotTrace.BeautyPreview.exe", "studio/Assets.json", "studio/ReShade-LICENSE.md",
                     "studio/PlaybackStatistics - PotTrace.as"} <= extras, "Missing Studio components")
            assets = json.loads(archive.read(prefix + "studio/Assets.json"))
            offline = {n[15:] for n in extras if n.startswith("studio/offline/")}
            expected = {a["Name"] for a in assets} | {"ReShade64.dll"}
            require(offline == (expected if edition == "Full" else set()), "Unexpected offline payload")
            if edition == "Full":
                for item in assets:
                    data = archive.read(prefix + "studio/offline/" + item["Name"])
                    require(hashlib.sha256(data).hexdigest() == item["Hash"], "Wrong AI asset")
        else:
            require(not extras, "Studio content in Standard")
        payload = {f["Path"]: f["Sha256"].lower() for f in manifest["Files"]}
        require(set(payload) == {n for n in files if n.startswith(("app/", "plugin/", "studio/"))}, "Incomplete manifest")
        require({"app/PotTrace.exe", "app/PotTrace.dll", "app/e_sqlcipher.dll", "app/libsodium.dll", "plugin/PotTrace.Collector.ax",
                 "plugin/PotTrace.Bridge.dll", "plugin/PlaybackStatistics - PotTrace.as",
                 "快速安装.cmd", "快速卸载.cmd", "Install.ps1", "Uninstall.ps1", "QuickSetup.ps1",
                 "CollectorConfig.ps1"} <= files, "Missing package files")
        for base in (("plugin", "studio") if product == "Studio" else ("plugin",)):
            extension = archive.read(prefix + base + "/PlaybackStatistics - PotTrace.as").decode("utf-8-sig")
            require(f'return "{version}";' in extension, "Player extension version differs from manifest")
            require(("PotTrace.StudioStart.dll" in extension) == (base == "studio"), "Wrong extension bootstrap")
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
    print(f"{product} {edition}: {len(files)} files, {path.stat().st_size / 2**20:.2f} MiB, {checksum}")
    return {name: digest for name, digest in payload.items() if name.startswith("plugin/")}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("--dir", type=Path, default=Path("artifacts"))
    parser.add_argument("--packages", nargs="+", type=Path)
    args = parser.parse_args()
    stem = f"v{args.version}-win11-x64-potplayer-dev"
    packages = args.packages or [args.dir / f"{stem}-{suffix}" for suffix in (
        "standard-lite", "standard-full", "studio-lite")]
    plugins = []
    for folder in packages:
        product, edition = folder.name.rsplit("-", 2)[-2:]
        require(product in ("standard", "studio") and edition in ("lite", "full")
                and folder.name == f"{stem}-{product}-{edition}", "Wrong package name")
        plugins.append(verify(Path(str(folder) + ".zip"), args.version, edition.title(), product.title()))
    require(all(p == plugins[0] for p in plugins), "Collector differs between packages")
