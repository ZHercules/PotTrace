"""Reject local data and machine-specific paths, including binary debug records."""
import argparse
import io
import re
import subprocess
from pathlib import Path


STAGING_FILE = re.compile(r"(?:^|\.)[0-9a-f]{32}\.(?:new|part|tmp(?:(?:\.[0-9]+)?\.stage)?)$")


def private_file(file):
    name = file.name.lower()
    return (file.suffix.lower() in {".pdb", ".db", ".sqlite", ".sqlite3", ".log", ".dmp",
                                   ".key", ".pem", ".pfx", ".p12", ".bak", ".lnk",
                                   ".ptbackup", ".binding", ".sealed", ".wrap", ".policy",
                                   ".receipt", ".receipts"}
            or ".db-" in name or STAGING_FILE.search(name) is not None
            or name == "manifest" and any(part.lower() == "vault" for part in file.parts[:-1])
            or name.startswith(("pottrace.db.", "pottrace.db-", ".env.", "diagnostics.log."))
            or name in {".env", "settings.json", "capture-policy.json",
                        "studio-makeup-v1.json", "studio-shortcuts.json", "studio-prerender-v1.txt",
                        "privacy.capture", "privacy.enabled", ".pottrace.writer",
                        "pottrace-install.json", "pottrace-collector.ini", "pottrace-bridge.ini"})


def path_patterns(roots):
    patterns = set()
    for root in roots:
        path = root.resolve()
        if path == Path(path.anchor):
            raise ValueError("Specify a directory below the filesystem root")
        for value in {str(path), path.as_posix(), str(path).replace("\\", "\\\\")}:
            for encoding in ("utf-8", "utf-16-le"):
                patterns.add(value.encode(encoding).lower())
    return patterns


SIGNATURE = re.compile(
    rb"gh[pousr]_[a-z0-9]{32,}|github_pat_[a-z0-9_]{40,}|akia[a-z0-9]{16}\b|"
    rb"-----begin (?:rsa |ec |openssh |dsa )?private key-----|"
    rb"[a-z]:[\\/]+users[\\/]+[^\\/\s<>]+[\\/]|"
    rb"s-1-5-21-(?:[0-9]{8,10}-){3}[0-9]{3,}"
)


def private_content(data, patterns):
    content = data.lower()
    if content.startswith(b"sqlite format 3\x00") or any(p in content for p in patterns):
        return True
    markers = (b"users", b"ghp_", b"ghs_", b"gho_", b"ghu_", b"ghr_", b"github_pat_", b"akia", b"-----begin", b"s-1-5-21")
    if any(marker in content for marker in markers) and SIGNATURE.search(content):
        return True
    wide = (m.decode().encode("utf-16-le") for m in markers)
    return any(marker in content for marker in wide) and bool(SIGNATURE.search(content.replace(b"\0", b"")))


def staged_files(repo):
    # Read the index, including partially staged files, rather than local fixtures.
    def git(*args, data=None):
        return subprocess.run(["git", *args], cwd=repo, input=data, stdout=subprocess.PIPE, check=True).stdout

    names = git("ls-files", "-z").split(b"\0")[:-1]
    stream = io.BytesIO(git("cat-file", "--batch", data=b"".join(b":" + n + b"\n" for n in names)))
    for name in names:
        _, kind, size = stream.readline().split()
        if kind != b"blob":
            raise ValueError("Unexpected git object")
        yield Path(name.decode("utf-8")), stream.read(int(size))
        if stream.read(1) != b"\n":
            raise ValueError("Invalid git output")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, nargs="?")
    parser.add_argument("--index", action="store_true", help="scan the exact files staged for commit")
    parser.add_argument("--private-path", type=Path, action="append", default=[])
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    roots = [repo, Path.home(), *args.private_path]
    if repo.parent.name == ".worktrees":
        roots.append(repo.parents[1])
    patterns = path_patterns(roots)
    if args.index and not args.package:
        files = staged_files(repo)
    elif args.package and not args.index and (args.package / "manifest.json").is_file():
        files = ((f.relative_to(args.package), f.read_bytes()) for f in args.package.rglob("*") if f.is_file())
    else:
        parser.error("Expected an unpacked release directory or --index")
    leaks = []
    count = 0
    for file, data in files:
        count += 1
        if private_file(file) or private_content(data, patterns):
            leaks.append(str(file))
    if leaks:
        raise SystemExit("Private data or local path in files: " + ", ".join(leaks))
    print(f"Privacy scan passed for {count} files")


if __name__ == "__main__":
    main()
