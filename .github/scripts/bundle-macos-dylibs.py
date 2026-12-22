#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Ensure a macOS .app bundle contains all non-system dylibs and valid rpaths.

macdeployqt does not reliably follow transitive @rpath dependencies inside
Homebrew libraries (for example libbrotlicommon.1.dylib via libbrotlidec,
libjxl_cms.0.13.dylib via libjxl, or libsharpyuv.0.dylib via libwebp), nor
does it ensure sibling dylibs carry @loader_path in LC_RPATH.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys


SYSTEM_PREFIXES = ("/System/", "/usr/lib/")


def run(cmd: list[str], *, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, capture_output=True, text=True, check=check)


def is_macho(path: Path) -> bool:
    if path.is_symlink() or not path.is_file():
        return False
    try:
        with path.open("rb") as f:
            magic = f.read(4)
    except OSError:
        return False
    return magic in (
        b"\xcf\xfa\xed\xfe",  # MH_MAGIC_64
        b"\xfe\xed\xfa\xcf",  # MH_CIGAM_64
        b"\xce\xfa\xed\xfe",  # MH_MAGIC
        b"\xfe\xed\xfa\xce",  # MH_CIGAM
        b"\xca\xfe\xba\xbe",  # FAT_MAGIC
        b"\xbe\xba\xfe\xca",  # FAT_CIGAM
    )


def make_writable(path: Path) -> None:
    mode = path.stat().st_mode
    if not (mode & stat.S_IWUSR):
        path.chmod(mode | stat.S_IWUSR)


def brew_prefix() -> Path:
    try:
        out = run(["brew", "--prefix"], check=False)
        if out.returncode == 0 and out.stdout.strip():
            return Path(out.stdout.strip())
    except FileNotFoundError:
        pass
    return Path("/opt/homebrew")


def build_lookup_tables(prefix: Path, extra_lib_dirs: list[Path]) -> tuple[dict[str, Path], dict[str, Path]]:
    dylibs: dict[str, Path] = {}
    frameworks: dict[str, Path] = {}
    search_dirs: list[Path] = [d for d in extra_lib_dirs if d.is_dir()]
    if (prefix / "lib").is_dir():
        search_dirs.append(prefix / "lib")
    opt_dir = prefix / "opt"
    if opt_dir.is_dir():
        for pkg in sorted(opt_dir.iterdir()):
            lib_dir = pkg / "lib"
            if lib_dir.is_dir():
                search_dirs.append(lib_dir)
    for d in search_dirs:
        try:
            for entry in d.iterdir():
                if entry.name.endswith(".dylib") and entry.name not in dylibs and entry.is_file():
                    dylibs[entry.name] = entry
                elif entry.name.endswith(".framework") and entry.name not in frameworks and entry.is_dir():
                    frameworks[entry.name] = entry
        except OSError:
            continue
    return dylibs, frameworks


def otool_id(path: Path) -> str | None:
    out = run(["otool", "-D", str(path)], check=False)
    if out.returncode != 0:
        return None
    lines = [l.strip() for l in out.stdout.splitlines() if l.strip()]
    if len(lines) >= 2:
        return lines[1]
    return None


def otool_deps(path: Path) -> list[str]:
    out = run(["otool", "-L", str(path)], check=False)
    if out.returncode != 0:
        return []
    own_id = otool_id(path)
    deps: list[str] = []
    skipped_id = False
    for line in out.stdout.splitlines()[1:]:
        dep = line.strip().split(" (", 1)[0]
        if not dep:
            continue
        if own_id and not skipped_id and dep == own_id:
            skipped_id = True
            continue
        deps.append(dep)
    return deps


def otool_rpaths(path: Path) -> list[str]:
    out = run(["otool", "-l", str(path)], check=False)
    if out.returncode != 0:
        return []
    rpaths: list[str] = []
    lines = out.stdout.splitlines()
    for i, line in enumerate(lines):
        if line.strip() == "cmd LC_RPATH":
            for j in range(i + 1, min(i + 4, len(lines))):
                s = lines[j].strip()
                if s.startswith("path "):
                    rpaths.append(s[len("path "):].split(" (offset ", 1)[0])
                    break
    return rpaths


def ensure_rpath(path: Path, rpath: str) -> None:
    if rpath in otool_rpaths(path):
        return
    make_writable(path)
    run(["install_name_tool", "-add_rpath", rpath, str(path)])


def iter_macho_binaries(contents: Path) -> list[Path]:
    result: list[Path] = []
    macos_dir = contents / "MacOS"
    if macos_dir.is_dir():
        for p in sorted(macos_dir.iterdir()):
            if is_macho(p):
                result.append(p)
    fw_dir = contents / "Frameworks"
    if fw_dir.is_dir():
        for entry in sorted(fw_dir.iterdir()):
            if entry.name.endswith(".dylib") and is_macho(entry):
                result.append(entry)
            elif entry.name.endswith(".framework") and entry.is_dir():
                versions = entry / "Versions"
                if versions.is_dir():
                    for ver in sorted(versions.iterdir()):
                        if ver.name == "Current" or ver.is_symlink() or not ver.is_dir():
                            continue
                        for p in sorted(ver.iterdir()):
                            if is_macho(p):
                                result.append(p)
    plugins_dir = contents / "PlugIns"
    if plugins_dir.is_dir():
        for p in sorted(plugins_dir.rglob("*.dylib")):
            if is_macho(p):
                result.append(p)
    return result


def copy_framework(src: Path, dst: Path) -> None:
    if dst.exists():
        return
    # Copy Versions/<ver>, Resources, and standard symlinks without Headers/pkgconfig.
    dst.mkdir(parents=True, exist_ok=True)
    versions_src = src / "Versions"
    if not versions_src.is_dir():
        shutil.copytree(src, dst, symlinks=True, dirs_exist_ok=True)
        return
    current = versions_src / "Current"
    target_ver = current.resolve().name if current.is_symlink() else "A"
    ver_src = versions_src / target_ver
    ver_dst = dst / "Versions" / target_ver
    ver_dst.mkdir(parents=True, exist_ok=True)
    fw_name = src.name[:-len(".framework")]
    bin_src = ver_src / fw_name
    if bin_src.is_file():
        shutil.copyfile(bin_src, ver_dst / fw_name)
        (ver_dst / fw_name).chmod(0o755)
    res_src = ver_src / "Resources"
    if res_src.is_dir():
        shutil.copytree(res_src, ver_dst / "Resources", symlinks=True, dirs_exist_ok=True)
    (dst / "Versions" / "Current").symlink_to(target_ver)
    (dst / fw_name).symlink_to(f"Versions/Current/{fw_name}")
    if (ver_dst / "Resources").is_dir():
        (dst / "Resources").symlink_to("Versions/Current/Resources")


def bundle_app(app: Path, dylib_map: dict[str, Path], fw_map: dict[str, Path]) -> None:
    contents = app / "Contents"
    frameworks_dir = contents / "Frameworks"
    frameworks_dir.mkdir(parents=True, exist_ok=True)

    changed = True
    copied_dylibs: list[str] = []
    copied_fws: list[str] = []
    rewritten = 0

    while changed:
        changed = False
        for binary in iter_macho_binaries(contents):
            rel = binary.relative_to(contents)
            if rel.parts[0] == "MacOS":
                ensure_rpath(binary, "@executable_path/../Frameworks")
            elif rel.parts[0] == "Frameworks" and len(rel.parts) == 2 and binary.name.endswith(".dylib"):
                ensure_rpath(binary, "@loader_path")
                own_id = otool_id(binary)
                desired_id = f"@rpath/{binary.name}"
                if own_id != desired_id:
                    make_writable(binary)
                    run(["install_name_tool", "-id", desired_id, str(binary)])
            elif rel.parts[0] == "PlugIns":
                # Depth from PlugIns/<cat>/libfoo.dylib -> ../../Frameworks
                depth = len(rel.parts) - 1
                ensure_rpath(binary, "@loader_path/" + "../" * depth + "Frameworks")

            for dep in otool_deps(binary):
                if dep.startswith(SYSTEM_PREFIXES):
                    continue
                is_abs = dep.startswith("/")
                is_rpath = dep.startswith("@rpath/")
                if not (is_abs or is_rpath):
                    continue

                if ".framework/" in dep:
                    fw_rel = dep.split("@rpath/", 1)[1] if is_rpath else dep[dep.rfind("/") + 1 :]
                    if is_abs:
                        # Extract <Name>.framework/... from full absolute path.
                        idx = dep.find(".framework/")
                        start = dep.rfind("/", 0, idx) + 1
                        fw_rel = dep[start:]
                    fw_name = fw_rel.split("/", 1)[0]
                    dst_fw_bin = frameworks_dir / fw_rel
                    if not dst_fw_bin.exists() and fw_name in fw_map:
                        copy_framework(fw_map[fw_name], frameworks_dir / fw_name)
                        copied_fws.append(fw_name)
                        changed = True
                    if is_abs and dst_fw_bin.exists():
                        make_writable(binary)
                        run(["install_name_tool", "-change", dep, f"@rpath/{fw_rel}", str(binary)])
                        rewritten += 1
                    continue

                name = os.path.basename(dep)
                if not name.endswith(".dylib"):
                    continue
                dst = frameworks_dir / name
                if not dst.exists():
                    src = Path(dep) if is_abs and Path(dep).is_file() else dylib_map.get(name)
                    if src is not None and src.is_file():
                        shutil.copyfile(src, dst)
                        dst.chmod(0o755)
                        run(["install_name_tool", "-id", f"@rpath/{name}", str(dst)])
                        ensure_rpath(dst, "@loader_path")
                        copied_dylibs.append(name)
                        changed = True
                if is_abs and dst.exists():
                    make_writable(binary)
                    run(["install_name_tool", "-change", dep, f"@rpath/{name}", str(binary)])
                    rewritten += 1

    # Strict verification pass.
    errors: list[str] = []
    for binary in iter_macho_binaries(contents):
        rel = binary.relative_to(app)
        for dep in otool_deps(binary):
            if dep.startswith(SYSTEM_PREFIXES):
                continue
            if dep.startswith("/"):
                errors.append(f"{rel}: absolute non-system reference remains: {dep}")
            elif dep.startswith("@rpath/"):
                target = frameworks_dir / dep[len("@rpath/"):]
                if not target.exists():
                    errors.append(f"{rel}: missing bundled dependency: {dep}")

    print(
        f"{app.name}: copied {len(copied_dylibs)} dylib(s) {copied_dylibs}, "
        f"{len(copied_fws)} framework(s) {copied_fws}, rewrote {rewritten} reference(s)"
    )
    if errors:
        print(f"{app.name}: bundle verification FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        sys.exit(1)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--lib-dir",
        action="append",
        default=[],
        help="Additional library directory to search before Homebrew prefixes (repeatable)",
    )
    parser.add_argument("apps", nargs="+", help="macOS .app bundle paths")
    args = parser.parse_args(argv[1:])

    prefix = brew_prefix()
    extra_lib_dirs = [Path(d).resolve() for d in args.lib_dir]
    dylib_map, fw_map = build_lookup_tables(prefix, extra_lib_dirs)
    for arg in args.apps:
        app = Path(arg).resolve()
        if not (app / "Contents").is_dir():
            print(f"Not an app bundle: {app}", file=sys.stderr)
            return 2
        bundle_app(app, dylib_map, fw_map)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
