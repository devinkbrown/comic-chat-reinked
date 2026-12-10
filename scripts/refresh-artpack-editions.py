#!/usr/bin/env python3
"""Carry retouches of base paintings into the Art Pack 1 edition AVBs.

    python3 scripts/refresh-artpack-editions.py bolo BEFORE_DIR

BEFORE_DIR holds the base character's PNGs as they were before retouching.
Every pixel that changed since then is projected into the edition's poses with
the same registration build-artpack-variants.py uses (matching the 1996 ink
bounds of both editions), and written into clients/windows/artpack1/<name>.avb.
Unchanged pixels are left exactly as built. Needs only the standard library.
"""
import json
import runpy
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RETOUCH = runpy.run_path(str(ROOT / "scripts/retouch-art.py"), run_name="artpack")
ICONS = runpy.run_path(str(ROOT / "scripts/colour-icons.py"), run_name="artpack")
BUILD, CODEC = ICONS["BUILD"], ICONS["CODEC"]
PAINTINGS = ROOT / "clients/windows/assets/remastered/characters"
ARCHIVE = ROOT / "clients/windows/assets/original"


def ink_bounds(rows):
    """Bounding box (left, top, right, bottom) of pixels darker than 128 in every channel."""
    left = top = 10 ** 9
    right = bottom = -1
    for y, row in enumerate(rows):
        for x, pixel in enumerate(row):
            if max(pixel) < 128:
                left, top, right, bottom = min(left, x), min(top, y), max(right, x), max(bottom, y)
    return left, top, right + 1, bottom + 1


def records_of(path):
    report = CODEC["inventory"].parse_file(path)
    return report, {(r["table"], r["index"]): r for r in report["pose_records"]}


def key(filename):
    table, index = filename[:-4].rsplit("_", 1)
    return table, int(index)


def refresh(name, before):
    spec = json.loads((PAINTINGS / "artpack1" / f"{name}.json").read_text())
    base_avb = ARCHIVE / "comicart" / f"{name}.avb"
    edition_avb = ROOT / "clients/windows/artpack1" / f"{name}.avb"
    _, base_records = records_of(base_avb)
    base_data = base_avb.read_bytes()
    report, edition_records = records_of(edition_avb)
    data = bytearray(edition_avb.read_bytes())
    base_palette = CODEC["inventory"].parse_file(base_avb)["metadata"].get("global_palette_rgb")
    palette = report["metadata"].get("global_palette_rgb")
    written = {}
    for filename, base_name in spec["layers"].items():
        if base_name is None:
            continue
        old = before / base_name
        new = PAINTINGS / name / base_name
        if not old.is_file() or old.read_bytes() == new.read_bytes():
            continue
        _, _, was = RETOUCH["read_png"](old)
        width, height, now = RETOUCH["read_png"](new)
        changed = [(x, y) for y in range(height) for x in range(width) if was[y][x] != now[y][x]]
        if not changed:
            continue
        record = edition_records[key(filename)]
        offset = record["image_offsets"][0]
        if offset in written:
            continue
        planes = BUILD["read_planes"](bytes(data), record, palette)
        if "drawingHD" not in planes:
            continue
        rows = [row[:] for row in ICONS["pixels"](planes["drawingHD"])]
        edition = ICONS["pixels"](planes["drawing"])
        base_planes = BUILD["read_planes"](base_data, base_records[key(base_name)], base_palette)
        src, dst = ink_bounds(ICONS["pixels"](base_planes["drawing"])), ink_bounds(edition)
        sx = (src[2] - src[0]) / (dst[2] - dst[0])
        sy = (src[3] - src[1]) / (dst[3] - dst[1])
        # Edition pixel X maps to base painting pixel sx*X + 4*(src0 - dst0*sx); invert it for the changed area.
        ox, oy = 4 * (src[0] - dst[0] * sx), 4 * (src[1] - dst[1] * sy)
        xs = [p[0] for p in changed]
        ys = [p[1] for p in changed]
        mark = set(changed)
        x0, x1 = int((min(xs) - ox) / sx) - 2, int((max(xs) - ox) / sx) + 3
        y0, y1 = int((min(ys) - oy) / sy) - 2, int((max(ys) - oy) / sy) + 3
        h, w = len(rows), len(rows[0])
        dirty = False
        for Y in range(max(0, y0), min(h, y1)):
            for X in range(max(0, x0), min(w, x1)):
                fx, fy = sx * X + ox, sy * Y + oy
                ix, iy = int(fx), int(fy)
                if not (0 <= ix < width - 1 and 0 <= iy < height - 1):
                    continue
                if not any((ix + i, iy + j) in mark for i in (0, 1) for j in (0, 1)):
                    continue
                tx, ty = fx - ix, fy - iy
                acc = [0.0, 0.0, 0.0, 0.0]
                for i, j, wt in ((0, 0, (1 - tx) * (1 - ty)), (1, 0, tx * (1 - ty)), (0, 1, (1 - tx) * ty), (1, 1, tx * ty)):
                    p = now[iy + j][ix + i]
                    for c in range(4):
                        acc[c] += p[c] * wt
                a = acc[3]
                if a < 128:
                    continue
                # On white, as the base packer writes it.
                colour = tuple(int(min(255, (acc[c] * a + 255 * (255 - a)) / 255)) for c in range(3))
                if colour != rows[Y][X]:
                    rows[Y][X] = colour
                    dirty = True
        if not dirty:
            continue
        base_width, base_height = struct.unpack_from("<ii", planes["drawing"], 18)
        k = w // base_width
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
    edition_avb.write_bytes(data)
    print(f"artpack1/{name}.avb: {len(written)} drawings refreshed, {moved} records")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    refresh(sys.argv[1], Path(sys.argv[2]))
