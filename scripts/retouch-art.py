#!/usr/bin/env python3
"""Retouch registered character paintings and write them back into the AVB.

    python3 scripts/retouch-art.py fix anna fixes.json   # apply retouches to the PNGs
    python3 scripts/retouch-art.py pack anna             # refresh anna's AVB from its PNGs
    python3 scripts/retouch-art.py pack anna BEFORE_DIR  # only pixels that differ from the PNGs in BEFORE_DIR

fixes.json lists operations per layer file, with boxes in image pixels:

    {"torsos2_000.png": [
        {"op": "fill", "box": [x0, y0, x1, y1]},              # repaint from the surrounding colours
        {"op": "fill", "box": [...], "darker": 0.78},          # only pixels darker than 78% of the box's bright quarter
        {"op": "erase", "box": [...]},                         # make transparent (stray fragments)
        {"op": "copy", "from": "torsos2_004.png", "box": [...], "to": [x, y], "flip": false}
    ]}

Packing keeps every record's silhouette, nimbus and anchors: inside the original
footprint the drawing becomes the PNG on white. Needs only the standard library.
"""
import hashlib
import json
import runpy
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ICONS = runpy.run_path(str(ROOT / "scripts/colour-icons.py"), run_name="retouch")
BUILD, CODEC = ICONS["BUILD"], ICONS["CODEC"]
PAINTINGS = ROOT / "clients/windows/assets/remastered/characters"
# A pixel is retouched when a channel moved by more than this, and a drawing
# is rewritten only when at least MINIMUM pixels were.
TOLERANCE, MINIMUM = 10, 16


def read_png(path):
    data = path.read_bytes()
    pos, idat = 8, b""
    while pos < len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        pos += 12 + size
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
    if depth != 8 or colour not in (2, 6) or interlace:
        raise ValueError(f"{path.name}: expected 8-bit RGB or RGBA")
    channels = 4 if colour == 6 else 3
    raw = zlib.decompress(idat)
    stride = width * channels
    rows, previous, at = [], bytearray(stride), 0
    for _ in range(height):
        kind, line = raw[at], bytearray(raw[at + 1:at + 1 + stride])
        at += 1 + stride
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if kind == 1: line[x] = (line[x] + a) & 255
            elif kind == 2: line[x] = (line[x] + b) & 255
            elif kind == 3: line[x] = (line[x] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        previous = line
        rows.append([tuple(line[x * channels:x * channels + channels]) + ((255,) if channels == 3 else ())
                     for x in range(width)])
    return width, height, rows


def write_png(path, width, height, rows):
    raw = b"".join(b"\0" + bytes(c for pixel in row for c in pixel) for row in rows)
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def inside(box, width, height):
    x0, y0, x1, y1 = box
    return [(x, y) for y in range(max(0, y0), min(height, y1)) for x in range(max(0, x0), min(width, x1))]


def fill(rows, width, height, hole):
    """Fill the hole from its edge inward with the average of known neighbours."""
    hole = {p for p in hole if rows[p[1]][p[0]][3] > 0}
    while hole:
        done = []
        for x, y in hole:
            near = [rows[b][a] for a, b in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1),
                                            (x + 1, y + 1), (x - 1, y - 1), (x + 1, y - 1), (x - 1, y + 1))
                    if 0 <= a < width and 0 <= b < height and (a, b) not in hole and rows[b][a][3] > 128]
            if near:
                done.append((x, y, tuple(sum(q[c] for q in near) // len(near) for c in range(3))))
        if not done:
            break
        for x, y, colour in done:
            rows[y][x] = colour + (rows[y][x][3],)
            hole.discard((x, y))


def apply(folder, fixes):
    for name, operations in fixes.items():
        path = folder / name
        width, height, rows = read_png(path)
        for op in operations:
            box = op.get("box")
            if op["op"] == "fill":
                area = inside(box, width, height)
                if "darker" in op:
                    light = sorted(sum(rows[y][x][:3]) for x, y in area if rows[y][x][3] > 128)
                    bright = light[len(light) * 3 // 4] if light else 0
                    area = [(x, y) for x, y in area if sum(rows[y][x][:3]) < bright * op["darker"]]
                fill(rows, width, height, set(area))
            elif op["op"] == "erase":
                for x, y in inside(box, width, height):
                    rows[y][x] = (0, 0, 0, 0)
            elif op["op"] == "copy":
                _, _, source = read_png(folder / op["from"])
                x0, y0, x1, y1 = box
                tx, ty = op["to"]
                for y in range(y0, y1):
                    for x in range(x0, x1):
                        sx = x1 - 1 - (x - x0) if op.get("flip") else x
                        pixel = source[y][sx]
                        dx, dy = tx + x - x0, ty + y - y0
                        if pixel[3] > 128 and 0 <= dx < width and 0 <= dy < height:
                            rows[dy][dx] = pixel
            else:
                raise ValueError(f"unknown op {op['op']}")
        write_png(path, width, height, rows)
        print(f"retouched {folder.name}/{name}")


def avb_for(folder):
    registration = json.loads((folder / "registration.json").read_text())
    for pack in ("comicart", "artpack1"):
        original = ROOT / "clients/windows/assets/original" / pack / registration["source"]
        if original.is_file() and hashlib.sha256(original.read_bytes()).hexdigest() == registration["sha256"]:
            return ROOT / "clients/windows" / pack / registration["source"], registration
    raise ValueError(f"{folder.name}: no original AVB matches its registration")


def pack(folder, before=None):
    avb, registration = avb_for(folder)
    report = CODEC["inventory"].parse_file(avb)
    data = bytearray(avb.read_bytes())
    palette = report["metadata"].get("global_palette_rgb")
    records = {(r["table"], r["index"]): r for r in report["pose_records"]}
    written = {}
    for layer in registration["layers"]:
        path = folder / layer["file"]
        if not path.is_file():
            continue
        record = records[(layer["table"], layer["index"])]
        offset = record["image_offsets"][0]
        if offset in written:
            continue
        planes = BUILD["read_planes"](bytes(data), record, palette)
        if "drawingHD" not in planes:
            continue
        current = ICONS["pixels"](planes["drawingHD"])
        width, height, painting = read_png(path)
        if (width, height) != (len(current[0]), len(current)):
            continue
        earlier = None
        if before is not None:
            if not (before / layer["file"]).is_file() or (before / layer["file"]).read_bytes() == path.read_bytes():
                continue
            earlier = read_png(before / layer["file"])[2]
        rows = [row[:] for row in current]
        changed = 0
        for y in range(height):
            for x in range(width):
                r, g, b, a = painting[y][x]
                if a < 128 or current[y][x] == (255, 255, 255) and a < 250:
                    continue
                colour = tuple((c * a + 255 * (255 - a)) // 255 for c in (r, g, b))
                # The stored drawings were composited with slightly different
                # rounding: only a real retouch counts as a change.
                if earlier is not None:
                    retouched = earlier[y][x] != painting[y][x] and colour != rows[y][x]
                else:
                    retouched = max(abs(colour[c] - rows[y][x][c]) for c in range(3)) > TOLERANCE
                if retouched:
                    rows[y][x] = colour
                    changed += 1
        if changed < (1 if earlier is not None else MINIMUM):
            continue
        base_width, base_height = struct.unpack_from("<ii", planes["drawing"], 18)
        k = width // base_width
        base = [[tuple(sum(rows[y * k + j][x * k + i][c] for j in range(k) for i in range(k)) // (k * k)
                       for c in range(3)) for x in range(base_width)] for y in range(base_height)]
        detail = ICONS["bottom_up"](rows)
        packed = zlib.compress(detail, 9)
        written[offset] = len(data)
        data += (BUILD["bitmap"](base_width, base_height, 24, ICONS["bottom_up"](base)) + b"CCHAT-Z3" +
                 struct.pack("<III", k, len(detail), len(packed)) + packed)
    moved = 0
    for record in report["pose_records"]:
        offset = record["image_offsets"][0]
        if offset in written and record["image_formats"][0] == 0:
            struct.pack_into("<I", data, record["record_offset"], written[offset] - record["offset_adjustment"])
            moved += 1
    avb.write_bytes(data)
    print(f"{avb.parent.name}/{avb.name}: {len(written)} drawings refreshed, {moved} records")


def main():
    command, name = sys.argv[1:3]
    folder = PAINTINGS / name
    if command == "fix":
        apply(folder, json.loads(Path(sys.argv[3]).read_text()))
    elif command == "pack":
        pack(folder, Path(sys.argv[3]) if len(sys.argv) > 3 else None)
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
