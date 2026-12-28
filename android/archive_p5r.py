"""Local symbol archive for a signed P5RP APK. No network access."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

root = Path(__file__).resolve().parents[1]


def git(*args):
    return subprocess.check_output(["git", *args], cwd=root)


def archive(apk, readelf, libraries):
    sha = hashlib.sha256(apk.read_bytes()).hexdigest()
    base = root / "private" / "symbols"
    base.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(apk) as package, tempfile.TemporaryDirectory(dir=base) as temp:
        build = package.read("assets/p5r-build.txt").decode("ascii").strip()
        if len(build) != 32 or not all(c in "0123456789abcdef" for c in build):
            raise ValueError("Invalid build ID")
        dest = base / build
        if dest.exists():
            raise FileExistsError(dest)
        work = Path(temp)
        symbols = work / "arm64-v8a"
        symbols.mkdir()
        metadata = {}
        for lib in libraries:
            packed = work / lib.name
            packed.write_bytes(package.read("lib/arm64-v8a/" + lib.name))
            original = symbols / lib.name
            shutil.copyfile(lib, original)

            def inspect(file):
                data = subprocess.check_output([readelf, "-W", "-S", "-n", file], text=True)
                bid = next(line.split("Build ID: ")[1].strip() for line in data.splitlines() if "Build ID: " in line)
                return bid, ".debug_line " in data, ".symtab " in data

            bid, lines, names = inspect(original)
            if not bid or inspect(packed)[0] != bid:
                raise ValueError("Native Build ID mismatch: " + lib.name)
            if lib.name in ("libp5r.so", "libp5rimport.so") and not (lines and names):
                raise ValueError("Missing symbols: " + lib.name)
            metadata[lib.name] = dict(build_id=bid, line_info=lines, symbol_table=names,
                                      apk_library_sha256=hashlib.sha256(packed.read_bytes()).hexdigest())
            packed.unlink()
        if set(metadata) != {Path(n).name for n in package.namelist() if n.endswith(".so") and n.startswith("lib/")}:
            raise ValueError("Incomplete symbol set")
        source = ["games/p5r", "runtime", "android", "CMakeLists.txt"]
        commit = git("rev-parse", "HEAD").decode().strip()
        (work / "changes.patch").write_bytes(git("diff", "--binary", "HEAD", "--", *source))
        for path in git("ls-files", "--others", "--exclude-standard", "-z", "--", *source).split(b"\0"):
            if not path:
                continue
            rel = Path(path.decode("utf-8"))
            if rel.suffix not in {".java", ".h", ".cpp", ".xml", ".py", ".ps1", ".c", ".hpp"}:
                continue
            target = work / "new" / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / rel, target)
        info = dict(build=build, apk_sha256=sha, git_commit=commit, libraries=metadata)
        (work / "manifest.json").write_text(json.dumps(info, indent=2), encoding="utf-8")
        shutil.copyfile(apk, work / "p5r.apk")
        # Publish only a complete archive. Keep compiler outputs separate from the stripped APK.
        work.rename(dest)
        print("Local symbols:", dest)


if __name__ == "__main__":
    archive(Path(sys.argv[1]), sys.argv[2], [Path(p) for p in sys.argv[3:]])
