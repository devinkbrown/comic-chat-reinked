#!/usr/bin/env python3
"""Pack a painting as a new Comic Chat backdrop (.bgb).

    python3 scripts/build-backdrop.py PAINTING.png OUTPUT.bgb [COPYRIGHT]

The painting is an opaque 8-bit RGB or RGBA PNG whose sides are multiples of
4; it is stored as the 4x detail plane, and its 4x4 box average is the 1x BMP
the original 1996 loader reads (a 1400x1400 painting gives a 350x350
backdrop, the size of the original Space and Buck Room). Needs only the
standard library.
"""
import runpy
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RETOUCH = runpy.run_path(str(ROOT / "scripts/retouch-art.py"), run_name="backdrop")
ICONS = runpy.run_path(str(ROOT / "scripts/colour-icons.py"), run_name="backdrop")
BUILD, CODEC = ICONS["BUILD"], ICONS["CODEC"]
SCALE = 4


def header(copyright):
    out = bytearray(struct.pack("<HHH", 0x8181, 3, 2))
    out += struct.pack("<hhi", 263, 4, 0)  # no offset adjustment: offsets are absolute
    text = copyright.encode("utf-8") + b"\0"
    out += struct.pack("<hh", 259, len(text)) + text
    record_at = len(out) + 4
    out += struct.pack("<hhIBB", 258, 6, 0, 0, 0)  # plain BMP, filled in below
    out += struct.pack("<h", 6)
    return out, record_at


def build(painting, output, copyright="Comic Chat: Reinked 3.0"):
    width, height, rows = RETOUCH["read_png"](painting)
    if width % SCALE or height % SCALE:
        raise SystemExit(f"{painting.name}: sides must be multiples of {SCALE}")
    if any(p[3] != 255 for row in rows for p in row):
        raise SystemExit(f"{painting.name}: backdrops must be opaque")
    rgb = [[p[:3] for p in row] for row in rows]
    w, h = width // SCALE, height // SCALE
    n = SCALE * SCALE
    base = [[tuple(sum(rgb[y * SCALE + j][x * SCALE + i][c] for j in range(SCALE) for i in range(SCALE)) // n
                   for c in range(3)) for x in range(w)] for y in range(h)]
    out, record_at = header(copyright)
    struct.pack_into("<I", out, record_at, len(out))
    out += BUILD["bitmap"](w, h, 24, ICONS["bottom_up"](base))
    detail = ICONS["bottom_up"](rgb)
    packed = zlib.compress(detail, 9)
    out += b"CCHAT-Z3" + struct.pack("<III", SCALE, len(detail), len(packed)) + packed
    output.write_bytes(out)
    report = CODEC["inventory"].parse_file(output)
    if not report["valid"] or report["kind"] != "backdrop":
        output.unlink()
        raise SystemExit(f"{output.name}: did not verify: {report['issues']}")
    print(f"{output.name}: {w}x{h} backdrop with a {width}x{height} detail plane")


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    build(Path(sys.argv[1]), Path(sys.argv[2]), *sys.argv[3:])
