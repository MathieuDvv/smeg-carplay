#!/usr/bin/env python3
"""Make the two release files in dist/: the source, and a ready-made FLYING folder for the key. Run tools/build.py first."""
from pathlib import Path
import hashlib, sys, zipfile

ROOT = Path(__file__).resolve().parents[1]
TOP = {".gitattributes", ".gitignore", "CHANGELOG.md", "CONTRIBUTING.md", "LICENSE", "READ-ME-FIRST.txt", "README.md", "RELEASE-NOTES.md", "THIRD-PARTY.md", "VERSION",
       "docs", "src", "test", "third_party", "tools"}
PRIVATE = {".bin", ".pem", ".xml", ".log"}


def pack(name, files):
    path = ROOT / "dist" / name
    path.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for inside, file in sorted(files.items()):
            if Path(inside).suffix.lower() in PRIVATE or "cpair" in inside.lower():
                sys.exit("refusing to pack " + inside)
            archive.writestr(zipfile.ZipInfo(inside, (2026, 1, 1, 0, 0, 0)), file.read_bytes(), zipfile.ZIP_DEFLATED)
    print("%s  %s (%d KB, %d files)" % (hashlib.sha256(path.read_bytes()).hexdigest(), name, path.stat().st_size // 1024, len(files)))


def main():
    version = (ROOT / "VERSION").read_text().strip()
    key = ROOT / "build/key/FLYING"
    if not (key / "flying.out").exists():
        sys.exit("run tools/build.py first")
    if b"selftest: " in (key / "flying.out").read_bytes():
        sys.exit("this is a self-test build: run tools/build.py without options")
    if b"SMEG CarPlay " + version.encode() not in (key / "flying.out").read_bytes():
        sys.exit("the build is of another version: run tools/build.py again")
    folder = "smeg-carplay-" + version
    pack(folder + "-source.zip", {folder + "/" + f.relative_to(ROOT).as_posix(): f for f in ROOT.rglob("*")
                                  if f.is_file() and f.relative_to(ROOT).parts[0] in TOP and "__pycache__" not in f.parts})
    files = {"FLYING/" + f.name: f for f in key.iterdir()}
    pack(folder + "-key.zip", {**files, **{name: ROOT / name for name in ("READ-ME-FIRST.txt", "LICENSE", "THIRD-PARTY.md", "docs/install.md", "docs/safety.md")},
                               "licences/libavc.txt": ROOT / "third_party/libavc/LICENSE", "licences/libavc-notice.txt": ROOT / "third_party/libavc/NOTICE",
                               "licences/lwip.txt": ROOT / "third_party/lwip/COPYING", "licences/monocypher.txt": ROOT / "third_party/monocypher/LICENCE.md"})


if __name__ == "__main__":
    main()
