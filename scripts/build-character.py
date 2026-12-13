#!/usr/bin/env python3
"""Build a new Comic Chat character (AVB) from painted poses.

    python3 scripts/build-character.py FOLDER

FOLDER holds character.json and one RGBA PNG per pose. character.json:

    {"name": "Santa", "file": "santa", "template": "bolo",
     "copyright": "Comic Chat: Reinked 3.0", "outline": 5}

The template is an existing character whose moods, pose table and joints the
new one reuses: every face and torso record of the template becomes a record
of the new character, and each distinct template drawing needs a painting
named like the template's own layer (faces2_003.png, torsos2_000.png, as in
assets/remastered/characters/<template>/). Paintings are drawn at 4x on the
template's canvas, their alpha is the silhouette, and the white outline (the
nimbus) is grown from it by "outline" pixels at 1x. A painting whose canvas had
to grow left or up names the growth in 1x pixels beside it (faces2_003.json:
{"dx": 2, "dy": 5}), and its joints move with it. For a repainted neckline,
character.json may set "joints": {"faces2_003.png": [84, 116]} to place
the neck joint on the final 1x canvas without moving the balloon point.
The result is written to
clients/windows/comicart/<file>.avb. Run scripts/colour-icons.py on it after.
Needs only the standard library.
"""
import json
import runpy
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RETOUCH = runpy.run_path(str(ROOT / "scripts/retouch-art.py"), run_name="character")
ICONS = RETOUCH["ICONS"]
BUILD, CODEC = ICONS["BUILD"], ICONS["CODEC"]
# Detail planes are stored at 4x: with the anti-aliased matte and smoothed
# outline, 4x already holds all the detail of the source paintings, and renders
# at 4K sizes match 8x pixel for pixel by eye at a quarter of the size. Set
# "scale": 8 in character.json to store 8x anyway (every decoder accepts it).
SCALE = 4
PAINT = 4  # paintings arrive at 4x and are enlarged smoothly to SCALE
MONO = bytes.fromhex("00000000ffffff00")  # index 0 black (covered), 1 white


def template_avb(name, pack=None):
    # The pose table, joints and canvases come from the untouched 1996 file in
    # assets/original. Reading the built AVB instead would add each build's
    # canvas shifts (FILE.json) on top of the last build's, so joints would
    # drift every time a character is rebuilt over itself.
    for pack in ((pack,) if pack else ("comicart", "artpack1")):
        for root in (ROOT / "clients/windows/assets/original", ROOT / "clients/windows"):
            path = root / pack / f"{name}.avb"
            if path.is_file():
                return path
    raise SystemExit(f"no template character {name}")


def dilate(cover, radius):
    """Square dilation of a 0/1 grid (list of bytearrays) by radius, with prefix sums."""
    if radius <= 0:
        return [bytearray(row) for row in cover]
    height, width = len(cover), len(cover[0])
    across = []
    for row in cover:
        total = [0]
        for v in row:
            total.append(total[-1] + v)
        across.append(bytearray(1 if total[min(width, x + radius + 1)] - total[max(0, x - radius)] else 0
                                for x in range(width)))
    out = [bytearray(width) for _ in range(height)]
    for x in range(width):
        total = [0]
        for y in range(height):
            total.append(total[-1] + across[y][x])
        for y in range(height):
            if total[min(height, y + radius + 1)] - total[max(0, y - radius)]:
                out[y][x] = 1
    return out


def shrink(cover, k):
    """1x coverage from 4x: a 1x pixel is covered when at least half its block is."""
    height, width = len(cover) // k, len(cover[0]) // k
    half = k * k / 2
    return [bytearray(1 if sum(cover[y * k + j][x * k + i] for j in range(k) for i in range(k)) >= half else 0
                      for x in range(width)) for y in range(height)]


def mono_rows(cover):
    """Bottom-up 1bpp rows: bit 0 (black) where covered."""
    width = len(cover[0])
    stride = (width + 31) // 32 * 4
    out = bytearray()
    for row in reversed(cover):
        line = bytearray(stride)
        for x in range(width):
            if not row[x]:
                line[x >> 3] |= 0x80 >> (x & 7)
        out += line
    return bytes(out)


def plane(base, detail, kind):
    """A 1x BMP followed by its registered 4x detail plane."""
    if kind == "colour":
        bmp = BUILD["bitmap"](len(base[0]), len(base), 24, ICONS["bottom_up"](base))
        raw, marker = ICONS["bottom_up"](detail), b"CCHAT-Z3"
    else:
        bmp = BUILD["bitmap"](len(base[0]), len(base), 1, mono_rows(base), MONO)
        raw, marker = mono_rows(detail), b"CCHAT-Z1"
    packed = zlib.compress(raw, 9)
    return bmp + marker + struct.pack("<III", SCALE, len(raw), len(packed)) + packed


def enlarge(rgba, factor):
    """Smoothly enlarge RGBA rows by a whole factor (bilinear, alpha-weighted), so the
    silhouette cut from the alpha has a smooth contour instead of 4x stair-steps."""
    if factor == 1:
        return rgba
    h, w = len(rgba), len(rgba[0])
    out = []
    for oy in range(h * factor):
        fy = min(max((oy + 0.5) / factor - 0.5, 0.0), h - 1.0)
        y0 = int(fy); y1 = min(y0 + 1, h - 1); ty = fy - y0
        r0, r1 = rgba[y0], rgba[y1]
        row = []
        for ox in range(w * factor):
            fx = min(max((ox + 0.5) / factor - 0.5, 0.0), w - 1.0)
            x0 = int(fx); x1 = min(x0 + 1, w - 1); tx = fx - x0
            acc = [0.0] * 4
            for p, wt in ((r0[x0], (1 - tx) * (1 - ty)), (r0[x1], tx * (1 - ty)), (r1[x0], (1 - tx) * ty), (r1[x1], tx * ty)):
                a = p[3] * wt
                acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += a
            row.append((int(acc[0] / acc[3]), int(acc[1] / acc[3]), int(acc[2] / acc[3]), int(acc[3])) if acc[3] >= 1 else (0, 0, 0, 0))
        out.append(row)
    return out


def planes_for(path, outline):
    width, height, rgba = RETOUCH["read_png"](path)
    if width % PAINT or height % PAINT:
        raise SystemExit(f"{path.name}: canvas must be a multiple of {PAINT} pixels")
    rgba = enlarge(rgba, SCALE // PAINT)
    width, height = width * SCALE // PAINT, height * SCALE // PAINT
    drawing = [[tuple((p[c] * p[3] + 255 * (255 - p[3])) // 255 for c in range(3)) if p[3] >= 128 else (255, 255, 255)
                for p in row] for row in rgba]
    cover = [bytearray(1 if p[3] >= 128 else 0 for p in row) for row in rgba]
    small = shrink(cover, SCALE)
    base = [[tuple(sum(drawing[y * SCALE + j][x * SCALE + i][c] for j in range(SCALE) for i in range(SCALE)) // (SCALE * SCALE)
                   for c in range(3)) if small[y][x] else (255, 255, 255)
             for x in range(width // SCALE)] for y in range(height // SCALE)]
    aura_small, aura = dilate(small, outline), dilate(cover, outline * SCALE)
    return (plane(base, drawing, "colour"), plane(small, cover, "mono"), plane(aura_small, aura, "mono"))


TAGS = {"faces2": (10, 33), "torsos2": (11, 25), "bodies2": (12, 25)}


def header(name, copyright, flags, style, raw):
    out = bytearray(struct.pack("<HHH", 0x8181, 2, 2))
    out += struct.pack("<h", 1) + name.encode("utf-8") + b"\0"
    out += struct.pack("<hh", 8, style) + struct.pack("<hh", 2, flags)
    text = copyright.encode("utf-8") + b"\0"
    out += struct.pack("<hh", 259, len(text)) + text
    icon_at = len(out) + 4
    out += struct.pack("<hhiBB", 256, 6, 0, 0, 0)
    tables = {}
    for table, records in raw.items():
        if not records:
            continue
        tag, size = TAGS[table]
        out += struct.pack("<hh", tag, len(records))
        tables[tag] = len(out)
        out += b"".join(records)
    out += struct.pack("<h", 6)
    return out, icon_at, tables


def build(folder):
    spec = json.loads((folder / "character.json").read_text())
    template = template_avb(spec["template"], spec.get("pack"))
    report = CODEC["inventory"].parse_file(template)
    data = template.read_bytes()
    meta = report["metadata"]
    records = [r for r in report["pose_records"] if r["table"] in TAGS]
    global SCALE
    SCALE = int(spec.get("scale", 4))
    if SCALE not in (4, 8):
        raise SystemExit("scale must be 4 or 8")
    # One painting per distinct template drawing, named after its first record.
    first = {}
    for r in records:
        first.setdefault((r["table"], r["image_offsets"][0]), f"{r['table']}_{r['index']:03d}.png")
    payloads, keys, shifts = [], {}, {}
    joints = spec.get("joints", {})
    unknown = joints.keys() - set(first.values())
    if unknown:
        raise SystemExit(f"unknown joint paintings: {sorted(unknown)}")
    for key, filename in first.items():
        path = folder / filename
        if not path.is_file():
            raise SystemExit(f"missing painting {filename}")
        keys[key] = len(payloads)
        # FILE.json may say how far (in 1x pixels) the canvas grew left and up.
        extra = path.with_suffix(".json")
        shift = json.loads(extra.read_text()) if extra.is_file() else {}
        shifts[key] = (shift.get("dx", 0), shift.get("dy", 0))
        payloads.append(planes_for(path, spec.get("outline", 5)))
        print(f"  {filename}", flush=True)
    raw = {"faces2": [], "torsos2": [], "bodies2": []}
    for r in records:
        size = TAGS[r["table"]][1]
        raw[r["table"]].append(bytearray(data[r["record_offset"]:r["record_offset"] + size]))
    out, icon_at, tables = header(spec["name"], spec.get("copyright", "Comic Chat: Reinked"),
                                  meta.get("flags", 5), meta.get("style", 1), raw)
    # Image data follows the header; record offsets are absolute.
    placed = []
    for trio in payloads:
        at = []
        for blob in trio:
            at.append(len(out))
            out += blob
        placed.append(at)
    counts = {"faces2": 0, "torsos2": 0, "bodies2": 0}
    for r in records:
        table = r["table"]
        index = counts[table]
        counts[table] += 1
        tag, size = TAGS[table]
        start = tables[tag] + index * size
        key = (table, r["image_offsets"][0])
        offsets = placed[keys[key]]
        struct.pack_into("<iii", out, start, *offsets)
        # A painting whose canvas grew left or up moves its joints with it:
        # the neck joint, and on a face also the balloon point.
        dx, dy = shifts[key]
        for pair in ((0, 2) if table == "faces2" else (0,)):
            x, y = struct.unpack_from("<hh", out, start + 15 + 4 * pair)
            struct.pack_into("<hh", out, start + 15 + 4 * pair, x + dx, y + dy)
        if first[key] in joints:
            struct.pack_into("<hh", out, start + 15, *joints[first[key]])
        descriptor = start + size - 6
        out[descriptor:descriptor + 6] = bytes(6)  # plain DIBs, no palette
    # A placeholder icon (the neutral face); colour-icons.py --force replaces it.
    # (A whole-body character has no face: its first body stands in.)
    neutral = next((r for r in records if r["table"] == "faces2"), records[0])
    struct.pack_into("<i", out, icon_at, placed[keys[(neutral["table"], neutral["image_offsets"][0])]][0])
    # A character rebuilt on its own poses (an HD redraw) stays in its pack.
    folder_out = (ROOT / "clients/windows" / template.parent.name) if spec["file"] == spec["template"] else ROOT / "clients/windows/comicart"
    target = folder_out / f"{spec['file']}.avb"
    target.write_bytes(out)
    check = CODEC["inventory"].parse_file(target)
    if not check["valid"]:
        raise SystemExit(f"{target.name}: {check['issues']}")
    print(f"{target.parent.name}/{target.name}: {len(payloads)} paintings, {len(records)} poses")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    build(Path(sys.argv[1]))
