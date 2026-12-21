"""Build the Comic Chat ArmorTLS shared library with the pinned Zig compiler."""

import argparse
import os
import platform
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", default="zig")
    parser.add_argument("--target", help="Zig target triple (defaults to native)")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--static", action="store_true", help="embed the engine in an executable")
    parser.add_argument("--depfile", type=Path, help="write Ninja/Make dependencies")
    args = parser.parse_args()
    if subprocess.check_output([args.zig, "version"], text=True).strip() != "0.17.0":
        parser.error("ArmorTLS requires Zig 0.17.0")
    target = args.target.split("-")[1] if args.target else platform.system().lower()
    target = {"darwin": "macos"}.get(target, target)
    if target not in {"windows", "linux", "freebsd", "macos"}:
        parser.error("supported targets are Windows, Linux, FreeBSD and macOS")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    cmd = [args.zig, "build-lib", "-O", "ReleaseSafe", "--name", "comic_chat_armor"]
    cmd.extend(["-static", "-fcompiler-rt", "-fPIC"] if args.static else ["-dynamic"])
    if not args.target and target == "macos":
        native_arch = {"arm64": "aarch64", "aarch64": "aarch64", "x86_64": "x86_64", "amd64": "x86_64"}.get(platform.machine().lower())
        mac_ver = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "").strip()
        if not mac_ver:
            raw_ver = platform.mac_ver()[0]
            mac_ver = f"{raw_ver.split('.')[0]}.0" if raw_ver else ""
        if native_arch and mac_ver:
            args.target = f"{native_arch}-macos.{mac_ver}"
    if not args.target and args.static and target == "windows":
        native_arch = {"amd64": "x86_64", "x86": "x86", "arm64": "aarch64"}.get(platform.machine().lower())
        if native_arch is None:
            parser.error("provide --target for this Windows architecture")
        args.target = native_arch + "-windows-msvc"
    if args.target:
        cmd.extend(["-target", args.target])
    if target == "windows":
        cmd.extend(["-lcrypt32", "-ladvapi32"])
    elif target in {"freebsd", "macos"}:
        cmd.append("-lc")
    cmd.extend([str(Path(__file__).with_name("adapter.zig")), "-femit-bin=" + str(args.output)])
    subprocess.run(cmd, check=True)
    if args.depfile:
        def escaped(path):
            return path.as_posix().replace("$", "$$").replace(" ", "\\ ").replace("#", "\\#")
        sources = sorted(Path(__file__).resolve().parent.rglob("*.zig"))
        args.depfile.write_text(escaped(args.output) + ": " + " ".join(map(escaped, sources)) + "\n",
                                encoding="utf-8")


if __name__ == "__main__":
    main()
