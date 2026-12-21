"""Compile the isolated media C ABI and run its C11/C++17 consumers natively."""
import argparse
from pathlib import Path
import platform
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", required=True, type=Path)
    args = parser.parse_args()
    zig = str(args.zig.resolve(strict=True))
    source = Path(__file__).resolve().parents[1]
    windows = platform.system() == "Windows"
    darwin = platform.system() == "Darwin"
    if not windows and not darwin and platform.system() != "Linux":
        parser.error("this fixture is validated on Windows, Linux and macOS")
    with tempfile.TemporaryDirectory(prefix="onyx-media-abi-") as temp:
        build = Path(temp)
        library = build / ("media_abi.dll" if windows else "libmedia_abi.a")
        options = ["-dynamic"] if windows else (["-fcompiler-rt", "-lc"] if darwin else ["-fcompiler-rt"])
        subprocess.run([zig, "build-lib", source / "media_abi.zig", "-O", "ReleaseSafe",
                        *options, "-femit-bin=" + str(library)], check=True)
        link = library.with_suffix(".lib") if windows else library
        for compiler, std, fixture, name, dirs in [
            ("cc", "c11", "media_abi_c.c", "abi-c", ("alice", "bob")),
            ("c++", "c++17", "media_abi_cpp.cpp", "abi-cpp", ("move",)),
        ]:
            output = build / (name + (".exe" if windows else ""))
            subprocess.run([zig, compiler, "-std=" + std, "-Wall", "-Wextra", "-Werror",
                            *([] if windows else ["-pthread"]), source / "tests" / fixture,
                            link, "-o", output], check=True)
            histories = [build / name for name in dirs]
            for directory in histories:
                directory.mkdir(mode=0o700)
            subprocess.run([output, *histories], check=True, timeout=60)


if __name__ == "__main__":
    main()
