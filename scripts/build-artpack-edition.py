#!/usr/bin/env python3
"""Paint an Art Pack 1 edition from its base character's remastered paintings.

    python3 scripts/build-artpack-edition.py bolo BASE_DIR OUT_DIR

BASE_DIR holds the base character's 4x paintings (faces2_000.png, ...), as
build-character.py takes them. Each edition drawing listed in
assets/remastered/characters/artpack1/<name>.json is the same 1996 linework as
a base drawing at a slightly different scale and offset; matching the ink
bounds of both originals registers the base painting onto the edition canvas.
Edition-only drawings (null in the json) are taken from BASE_DIR/edition/ when
present, else from the edition's existing painting. OUT_DIR then builds with
build-character.py ("pack": "artpack1"). Needs only the standard library.
"""
import json
import runpy
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RETOUCH = runpy.run_path(str(ROOT / "scripts/retouch-art.py"), run_name="edition")
ICONS = runpy.run_path(str(ROOT / "scripts/colour-icons.py"), run_name="edition")
BUILD, CODEC = ICONS["BUILD"], ICONS["CODEC"]
PAINTINGS = ROOT / "clients/windows/assets/remastered/characters"
ARCHIVE = ROOT / "clients/windows/assets/original"


def ink_bounds(rows):
    left = top = 10 ** 9
    right = bottom = -1
    for y, row in enumerate(rows):
        for x, pixel in enumerate(row):
            if max(pixel[:3]) < 128:
                left, top, right, bottom = min(left, x), min(top, y), max(right, x), max(bottom, y)
    return left, top, right + 1, bottom + 1


def drawings(path):
    report = CODEC["inventory"].parse_file(path)
    data = path.read_bytes()
    palette = report["metadata"].get("global_palette_rgb")
    out = {}
    for r in report["pose_records"]:
        name = f"{r['table']}_{r['index']:03d}.png"
        out[name] = r
    return data, palette, out


def first_names(path):
    report = CODEC["inventory"].parse_file(path)
    first = {}
    for r in report["pose_records"]:
        first.setdefault((r["table"], r["image_offsets"][0]), f"{r['table']}_{r['index']:03d}.png")
    return list(first.values())


def plane_rows(data, record, palette):
    return ICONS["pixels"](BUILD["read_planes"](data, record, palette)["drawing"])


def alpha_bounds(paint):
    ys = [y for y, row in enumerate(paint) if any(p[3] for p in row)]
    xs = [x for x in range(len(paint[0])) if any(paint[y][x][3] for y in ys)] if ys else []
    return (min(xs), min(ys), max(xs) + 1, max(ys) + 1) if ys else (0, 0, 1, 1)


def register(paint, pw, ph, src, dst, size):
    """Map the base painting onto the edition canvas. The canvas grows (in
    whole 1x pixels) wherever the painting reaches past the 1996 edition's
    drawing, so nothing is clipped; returns (rows, width, height, dx, dy)."""
    sx = (src[2] - src[0]) / (dst[2] - dst[0])
    sy = (src[3] - src[1]) / (dst[3] - dst[1])
    ox, oy = 4 * (src[0] - dst[0] * sx), 4 * (src[1] - dst[1] * sy)
    W, H = size
    left, top, right, bottom = alpha_bounds(paint)
    # Edition 4x pixel X shows painting pixel sx*X + ox, so the painting spans:
    x0 = min(0, int((left - ox) / sx) // 4 * 4 - 4)
    y0 = min(0, int((top - oy) / sy) // 4 * 4 - 4)
    x1 = max(W, -(-int((right - ox) / sx + 4) // 4) * 4)
    y1 = max(H, -(-int((bottom - oy) / sy + 4) // 4) * 4)
    ox, oy = ox + sx * x0, oy + sy * y0
    W, H = x1 - x0, y1 - y0
    clear = (0, 0, 0, 0)
    rows = []
    for Y in range(H):
        fy = sy * (Y + 0.5) + oy - 0.5
        iy = int(fy // 1)
        ty = fy - iy
        row = []
        for X in range(W):
            fx = sx * (X + 0.5) + ox - 0.5
            ix = int(fx // 1)
            tx = fx - ix
            acc = [0.0, 0.0, 0.0, 0.0]
            for i, j, wt in ((0, 0, (1 - tx) * (1 - ty)), (1, 0, tx * (1 - ty)), (0, 1, (1 - tx) * ty), (1, 1, tx * ty)):
                x, y = ix + i, iy + j
                p = paint[y][x] if 0 <= x < pw and 0 <= y < ph else clear
                a = p[3] * wt
                acc[0] += p[0] * a
                acc[1] += p[1] * a
                acc[2] += p[2] * a
                acc[3] += a
            a = acc[3]
            row.append((0, 0, 0, 0) if a < 0.5 else
                       (int(acc[0] / a + 0.5), int(acc[1] / a + 0.5), int(acc[2] / a + 0.5), min(255, int(a + 0.5))))
        rows.append(row)
    return rows, W, H, -x0 // 4, -y0 // 4


def main(name, base_dir, out_dir):
    spec = json.loads((PAINTINGS / "artpack1" / f"{name}.json").read_text())
    base_data, base_palette, base = drawings(ARCHIVE / "comicart" / f"{name}.avb")
    ed_path = ARCHIVE / "artpack1" / f"{name}.avb"
    ed_data, ed_palette, edition = drawings(ed_path)
    out_dir.mkdir(parents=True, exist_ok=True)
    for filename in first_names(ed_path):
        target = out_dir / filename
        ed_rows = plane_rows(ed_data, edition[filename], ed_palette)
        size = (4 * len(ed_rows[0]), 4 * len(ed_rows))
        base_name = spec["layers"][filename]
        if base_name is None:
            own = base_dir / "edition" / filename
            source = own if own.is_file() else PAINTINGS / "artpack1" / name / filename
            target.write_bytes(source.read_bytes())
            print(f"{filename}: edition painting {source.parent.name}/{source.name}")
            continue
        pw, ph, paint = RETOUCH["read_png"](base_dir / base_name)
        src = ink_bounds(plane_rows(base_data, base[base_name], base_palette))
        dst = ink_bounds(ed_rows)
        rows, W, H, dx, dy = register(paint, pw, ph, src, dst, size)
        RETOUCH["write_png"](target, W, H, rows)
        target.with_suffix(".json").write_text(json.dumps({"dx": dx, "dy": dy}))
        print(f"{filename}: from {base_name}")
    (out_dir / "character.json").write_text(json.dumps({
        "name": json.loads((base_dir / "character.json").read_text()).get("name", name.title()) if (base_dir / "character.json").is_file() else name.title(),
        "file": name, "template": name, "pack": "artpack1",
        "copyright": "Comic Chat: Reinked 3.0", "outline": 5}))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    main(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]))
