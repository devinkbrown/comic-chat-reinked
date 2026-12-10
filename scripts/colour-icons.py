#!/usr/bin/env python3
"""Give every character a colour head icon, drawn from its own remastered art.

The 1996 member icons are black line drawings. This replaces the icon record of
each AVB whose icon is still black and white with a 40x40 colour BMP, plus a
160x160 detail plane, cut from the character's neutral face (or, for a
whole-body character, from the head of its neutral body). Pose records are not
touched. Run it after packing a character: python3 scripts/colour-icons.py
Needs only the Python standard library.
"""
import runpy
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = runpy.run_path(str(ROOT / "clients/portable/scripts/build_art_resources.py"), run_name="art")
CODEC = BUILD["codec"]
SIDE, SCALE = 40, 4

# Head boxes of the whole-body characters, as fractions of the drawing
# (left, top, right, bottom).
HEADS = {
    "connor": (0.28, 0.00, 1.00, 0.42),
    "glenda": (0.08, 0.00, 1.00, 0.38),
    "jordan": (0.08, 0.00, 0.83, 0.43),
    # Whole-body Christmas cast, drawn on Jordan's poses.
    "santa": (0.08, 0.00, 0.83, 0.40),
    "frosty": (0.08, 0.00, 0.83, 0.40),
    "ginger": (0.08, 0.00, 0.83, 0.40),
    "jackfrost": (0.08, 0.00, 0.83, 0.40),
    "krampus": (0.08, 0.00, 0.83, 0.40),
    "stormy": (0.08, 0.00, 0.83, 0.40),
    "pedagog": (0.25, 0.00, 0.99, 0.32),
    "rainbow": (0.29, 0.00, 0.77, 0.26),
    "tux": (0.17, 0.00, 0.96, 0.26),
    "waf": (0.24, 0.00, 0.98, 0.45),
}


def pixels(blob):
    """Top-down rows of (r, g, b) from a 1, 4, 8 or 24 bit BMP."""
    start, = struct.unpack_from("<I", blob, 10)
    header, width, height, _, depth = struct.unpack_from("<IiiHH", blob, 14)
    palette = blob[14 + header:start]
    stride = (width * depth + 31) // 32 * 4
    rows = []
    for y in range(abs(height)):
        at = start + (height - 1 - y if height > 0 else y) * stride
        line = blob[at:at + stride]
        row = []
        for x in range(width):
            if depth == 24:
                b, g, r = line[x * 3:x * 3 + 3]
            else:
                value = (line[x * depth // 8] >> (8 - depth - x * depth % 8)) & ((1 << depth) - 1)
                b, g, r = palette[value * 4:value * 4 + 3]
            row.append((r, g, b))
        rows.append(row)
    return rows


def is_colour(rows):
    return sum(max(p) - min(p) > 30 for row in rows for p in row) > len(rows)


def cutout(planes):
    """The painting on white, trimmed to the pixels its mask or nimbus covers."""
    detail = "drawingHD" in planes
    drawing = pixels(planes["drawingHD" if detail else "drawing"])
    height, width = len(drawing), len(drawing[0])
    covers = []
    for key in ("mask", "aura"):
        name = key + "HD" if detail and key + "HD" in planes else key
        if name in planes:
            covers.append(pixels(planes[name]))
    left, top, right, bottom = width, height, 0, 0
    out = []
    for y in range(height):
        row = []
        for x in range(width):
            if covers:
                inside = any(c[y * len(c) // height][x * len(c[0]) // width][0] < 128 for c in covers)
            else:
                inside = min(drawing[y][x]) < 250
            row.append(drawing[y][x] if inside else (255, 255, 255))
            if inside:
                left, top, right, bottom = min(left, x), min(top, y), max(right, x + 1), max(bottom, y + 1)
        out.append(row)
    return [row[left:right] for row in out[top:bottom]]


def fit(rows, side):
    """Centre on a white square with a thin margin, averaging the source area."""
    height, width = len(rows), len(rows[0])
    box = side - 2 * max(1, side // 20)
    scale = max(width, height) / box
    w, h = max(1, round(width / scale)), max(1, round(height / scale))
    out = [[(255, 255, 255)] * side for _ in range(side)]
    for y in range(h):
        y0, y1 = y * height // h, max(y * height // h + 1, (y + 1) * height // h)
        for x in range(w):
            x0, x1 = x * width // w, max(x * width // w + 1, (x + 1) * width // w)
            area = [rows[j][i] for j in range(y0, y1) for i in range(x0, x1)]
            out[(side - h) // 2 + y][(side - w) // 2 + x] = tuple(sum(p[c] for p in area) // len(area) for c in range(3))
    return out


def bottom_up(rows):
    stride = (len(rows[0]) * 3 + 3) & ~3
    out = bytearray()
    for row in reversed(rows):
        line = bytes(c for r, g, b in row for c in (b, g, r))
        out += line + b"\0" * (stride - len(line))
    return bytes(out)


def resource(head):
    """The base BMP the classic clients read, then the registered detail plane."""
    base = bottom_up(fit(head, SIDE))
    bmp = BUILD["bitmap"](SIDE, SIDE, 24, base)
    detail = bottom_up(fit(head, SIDE * SCALE))
    packed = zlib.compress(detail, 9)
    return bmp + b"CCHAT-Z3" + struct.pack("<III", SCALE, len(detail), len(packed)) + packed


def neutral(records, table):
    wanted = [r for r in records if r["table"].startswith(table)]
    return next((r for r in wanted if r.get("intensity") == 0), wanted[0] if wanted else None)


def colour_icon(path, force=False):
    report = CODEC["inventory"].parse_file(path)
    if not report["valid"]:
        raise ValueError(f"{path.name}: {report['issues']}")
    data = bytearray(path.read_bytes())
    meta = report["metadata"]
    icon = meta.get("icon")
    if not icon:
        return False
    palette = meta.get("global_palette_rgb")
    current = BUILD["read_planes"](bytes(data), {"image_offsets": [icon["offset"]], "image_formats": [icon["format"]],
                                                 "palette_types": [icon["palette"]]}, palette)["drawing"]
    # Already replaced: a plain BMP with its detail plane (a silver or black
    # character's icon has no colour to go by).
    plain = icon["format"] == 0
    detail = plain and CODEC["decode_registered_detail"](
        bytes(data), icon["offset"], icon["offset"] + struct.unpack_from("<I", data, icon["offset"] + 2)[0])
    if (detail or is_colour(pixels(current))) and not force:
        return False
    face = neutral(report["pose_records"], "faces")
    record = face or neutral(report["pose_records"], "bodies")
    head = cutout(BUILD["read_planes"](bytes(data), record, palette))
    if not face:
        if path.stem not in HEADS:
            raise ValueError(f"{path.name}: no head box for this whole-body character")
        left, top, right, bottom = HEADS[path.stem]
        height, width = len(head), len(head[0])
        head = [row[int(left * width):int(right * width)] for row in head[int(top * height):int(bottom * height)]]
    # The icon record is tag 256: size 6, offset, format, palette. An earlier
    # offset-adjustment tag may shift what the stored offset means.
    header = struct.pack("<hh", 256, 6)
    at = data.find(header, 6, report["resource_start"])
    if at < 0 or data[at + 8:at + 10] != bytes((icon["format"], icon["palette"])):
        raise ValueError(f"{path.name}: could not locate the icon record")
    adjustment = icon["offset"] - struct.unpack_from("<i", data, at + 4)[0]
    struct.pack_into("<iBB", data, at + 4, len(data) - adjustment, 0, 0)
    data += resource(head)
    path.write_bytes(data)
    return True


def main():
    force = "--force" in sys.argv[1:]
    named = [Path(a) for a in sys.argv[1:] if a != "--force"]
    files = named or sorted((ROOT / "clients/windows/comicart").glob("*.avb")) + sorted(
        (ROOT / "clients/windows/artpack1").glob("*.avb"))
    for path in files:
        if colour_icon(path, force):
            print(f"colour icon: {path.parent.name}/{path.name}")


if __name__ == "__main__":
    main()
