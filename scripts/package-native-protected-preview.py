"""Archive and verify an assembled x64 MFC protected-text preview."""
import argparse
import hashlib
from pathlib import Path
import zipfile


def package(stage, archive, extract):
    stage = stage.resolve(strict=True)
    archive = archive.resolve()
    if stage in archive.parents or stage == extract or stage in extract.parents:
        raise ValueError("Keep the archive and extraction directory outside the staging tree.")
    if extract.exists() and any(extract.iterdir()):
        raise ValueError("Use an empty directory to verify the ZIP.")
    required = {
        "CChat.exe", "classic_onyx_review.dll", "Qt6Widgets.dll", "Qt6Gui.dll",
        "Qt6Core.dll", "platforms/qwindows.dll", "Licenses/Onyx-AGPL-3.0.txt",
        "Licenses/LGPL-3.0-only.txt", "Licenses/zlib.txt", "README.md",
        "Source/portable-client/protected_room.cpp", "Source/armortls/ogc.zig",
        "Source/v2.5-beta-1-modern/onyx_native/group_workspace.cpp",
        "Source/v2.5-beta-1-modern/ircsock.cpp", "Source/third-party/zlib-1.4.tar.gz",
    }
    entries = {p.relative_to(stage).as_posix(): p for p in stage.rglob("*") if p.is_file()}
    missing = required.difference(entries)
    if missing:
        raise ValueError("Missing release inputs: " + ", ".join(sorted(missing)))
    test_binaries = {"classic_review_widget_test.dll", "native-group.exe"}
    if any(p.name.lower() in test_binaries for p in entries.values()):
        raise ValueError("Remove test executables and widget-driver libraries from the stage.")
    if not all(any(n.startswith(d + "/") and n.lower().endswith(".avb") for n in entries) for d in ("ComicArt", "ArtPack1")):
        raise ValueError("Both original character libraries must be present.")
    archive.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=4) as writer:
        for name, path in sorted(entries.items()):
            method = zipfile.ZIP_STORED if path.suffix.lower() in {".avb", ".bgb", ".png", ".gz"} else zipfile.ZIP_DEFLATED
            writer.write(path, name, compress_type=method)
    with zipfile.ZipFile(archive) as reader:
        bad = reader.testzip()
        if bad:
            raise RuntimeError("ZIP member failed CRC verification: " + bad)
        reader.extractall(extract)
    with archive.open("rb") as stream:
        print(f"{len(entries)} members verified. SHA-256 {hashlib.file_digest(stream,'sha256').hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("archive", type=Path)
    parser.add_argument("extract", type=Path)
    args = parser.parse_args()
    package(args.stage, args.archive, args.extract.resolve())
