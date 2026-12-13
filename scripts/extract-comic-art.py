#!/usr/bin/env python3
"""Extract supported AVB/BGB pose images to a chosen output directory.

Decoded DIB payloads are retained byte-for-byte as .dib files. Where the
palette and bitmap encoding are understood, a viewable .bmp is written too.
No source file is modified. Existing output files are never overwritten.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import re
import struct
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("inventory_comic_art", HERE / "inventory-comic-art.py")
inventory = importlib.util.module_from_spec(spec)
assert spec.loader
spec.loader.exec_module(inventory)

BMP_FILE_HEADER = struct.Struct("<2sIHHI")
BIH = struct.Struct("<IiiHHIIiiII")
PALETTE_TYPES = {0: "none", 1: "global", 2: "local", 3: "monochrome", 4: "masked-mono", 5: "dual-mask"}
MASK_PALETTE = [(255, 255, 255), (0, 0, 0), (128, 0, 0), (0, 0, 128)]


class ExtractionError(ValueError):
    pass


def write_output(root: Path, target: Path, content: bytes, source_paths: set[Path]) -> None:
    """Write exclusively under root, refusing traversal and source collisions."""
    root = root.resolve()
    resolved = target.resolve()
    if resolved == root or root not in resolved.parents:
        raise ExtractionError("output path escapes the selected output directory")
    if resolved in source_paths:
        raise ExtractionError("output path would overwrite an input source")
    resolved.parent.mkdir(parents=True, exist_ok=True)
    try:
        with resolved.open("xb") as stream:
            stream.write(content)
    except FileExistsError as exc:
        raise ExtractionError(f"refusing to overwrite existing output: {resolved}") from exc


def checked(data: bytes, offset: int, size: int, what: str) -> bytes:
    if offset < 0 or size < 0 or offset + size > len(data):
        raise ExtractionError(f"truncated {what}")
    return data[offset:offset + size]


def jpeg_from_jxl(jxl: bytes) -> bytes:
    """The JPEG a "CCHAT-X3" plane was losslessly recompressed from, rebuilt by
    libjxl's djxl (on PATH, or in the folder JXL_TOOLS names)."""
    import os, shutil, subprocess, tempfile
    folder = os.environ.get("JXL_TOOLS")
    djxl = shutil.which("djxl", path=folder) if folder else shutil.which("djxl")
    if not djxl:
        raise ExtractionError("djxl (libjxl) is needed to read JPEG XL paintings; put it on PATH or set JXL_TOOLS")
    with tempfile.TemporaryDirectory() as work:
        src, out = os.path.join(work, "in.jxl"), os.path.join(work, "out.jpg")
        with open(src, "wb") as f:
            f.write(jxl)
        subprocess.run([djxl, src, out, "--num_threads=1"], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(out, "rb") as f:
            return f.read()


def is_jxl(data: bytes) -> bool:
    return data[:2] == b"\xff\x0a" or data[:12] == b"\0\0\0\x0cJXL \r\n\x87\n"


def decode_registered_detail(data: bytes, offset: int, end: int, keep_jxl: bool = False):
    """Return (width, height, depth, pixels) or use the base BMP if optional detail is invalid.

    A JPEG XL painting comes back as the JPEG it was recompressed from, or with
    keep_jxl as the JPEG XL itself (depth "jxl")."""
    marker = data[end:end+8]
    if marker not in (b"CCHAT-HD", b"CCHAT-M1", b"CCHAT-Z3", b"CCHAT-Z1", b"CCHAT-J3", b"CCHAT-X3"):
        return None
    limit = 64 * 1024 * 1024  # 8x (4K) remastered planes reach ~46 MB
    try:
        scale, size = struct.unpack_from("<II", data, end+8)
        width, height = struct.unpack_from("<ii", data, offset+18)
        if scale not in (2, 4, 8) or not (0 < width <= 8192 and 0 < height <= 8192):
            return None
        width *= scale
        height *= scale
        depth = 1 if marker in (b"CCHAT-M1", b"CCHAT-Z1") else 24
        if size != ((width * depth + 31) // 32) * 4 * height or size > limit:
            return None
        if marker == b"CCHAT-J3":
            # An 8x painting stored as JPEG: returned as the JPEG itself (depth
            # "jpeg"), since the bundle and the app take JPEG as it is.
            stored, = struct.unpack_from("<I", data, end+16)
            if not 0 < stored <= limit:
                return None
            jpeg = checked(data, end+20, stored, "JPEG detail")
            return (width, height, "jpeg", jpeg) if jpeg[:3] == b"\xff\xd8\xff" else None
        if marker == b"CCHAT-X3":
            # The same JPEG painting, losslessly recompressed as JPEG XL.
            stored, = struct.unpack_from("<I", data, end+16)
            if not 0 < stored <= limit:
                return None
            jxl = checked(data, end+20, stored, "JPEG XL detail")
            if not is_jxl(jxl):
                return None
            if keep_jxl:
                return width, height, "jxl", jxl
            jpeg = jpeg_from_jxl(jxl)
            return (width, height, "jpeg", jpeg) if jpeg[:3] == b"\xff\xd8\xff" else None
        if marker in (b"CCHAT-HD", b"CCHAT-M1"):
            pixels = checked(data, end+16, size, "registered detail")
        else:
            stored, = struct.unpack_from("<I", data, end+16)
            if not 0 < stored <= limit:
                return None
            packed = checked(data, end+20, stored, "compressed detail")
            decoder = zlib.decompressobj()
            pixels = decoder.decompress(packed, size+1)
            if len(pixels) != size or not decoder.eof:
                return None
        return width, height, depth, pixels
    except (ExtractionError, struct.error, zlib.error):
        return None


def _rgbquad(rgb: tuple[int, int, int]) -> bytes:
    r, g, b = rgb
    return bytes((b, g, r, 0))


def _to_4bpp(bits: bytes, width: int, height: int) -> bytes:
    """Convert a bottom-up 2bpp BI_RGB plane to equivalent bottom-up 4bpp."""
    src_stride = ((width * 2 + 31) // 32) * 4
    dst_stride = ((width * 4 + 31) // 32) * 4
    if len(bits) != src_stride * abs(height):
        raise ExtractionError("2bpp pixel plane size does not match dimensions")
    out = bytearray(dst_stride * abs(height))
    for y in range(abs(height)):
        for x in range(width):
            byte = bits[y * src_stride + (x * 2) // 8]
            pixel = (byte >> (6 - (x % 4) * 2)) & 3
            pos = y * dst_stride + x // 2
            if x % 2:
                out[pos] |= pixel
            else:
                out[pos] |= pixel << 4
    return bytes(out)


def decode_zlib_resource(data: bytes, offset: int, palette_type: int,
                         global_palette: list[tuple[int, int, int]] | None = None) -> tuple[bytes, bytes, str]:
    """Return exact DIB bytes, palette RGBQUADs, and decoded palette description."""
    pos = offset
    colors: list[tuple[int, int, int]] = []
    if palette_type == 2:
        tag, length = struct.unpack("<hh", checked(data, pos, 4, "local palette tag"))
        pos += 4
        if tag != 257 or length < 2:
            raise ExtractionError("local palette record (tag 257) missing")
        end = pos + length
        count = struct.unpack("<h", checked(data, pos, 2, "palette count"))[0]
        pos += 2
        if count < 0 or count > 256 or pos + count * 3 > end:
            raise ExtractionError("invalid local palette")
        for _ in range(count):
            r, g, b = checked(data, pos, 3, "palette entry")
            colors.append((r, g, b)); pos += 3
        pos = end
    elif palette_type == 1:
        if global_palette is None:
            raise ExtractionError("global palette parsing is not available for this file")
        colors = global_palette
    elif palette_type == 3:
        colors = [(255, 255, 255), (0, 0, 0)]
    elif palette_type in (4, 5):
        colors = MASK_PALETTE
    elif palette_type != 0:
        raise ExtractionError(f"unknown palette type {palette_type}")

    header_size = struct.unpack("<i", checked(data, pos, 4, "DIB header size"))[0]
    if header_size < 40 or header_size > 240:
        raise ExtractionError(f"unsupported DIB header size {header_size}")
    header = checked(data, pos, header_size, "DIB header")
    pos += header_size
    fields = BIH.unpack_from(header)
    _, width, height, planes, bpp, compression, image_size, _, _, clr_used, _ = fields
    if width <= 0 or height == 0 or planes != 1 or compression != 0:
        raise ExtractionError("only positive-width, BI_RGB, single-plane DIBs are supported")
    if bpp not in (1, 2, 4, 8, 16, 24, 32):
        raise ExtractionError(f"unsupported DIB depth {bpp}")
    usize, csize = struct.unpack("<II", checked(data, pos, 8, "compressed data sizes"))
    pos += 8
    if csize == 0 or usize > 64 * 1024 * 1024:
        raise ExtractionError("invalid or excessive compressed image size")
    compressed = checked(data, pos, csize, "compressed pixel data")
    try:
        inflater = zlib.decompressobj()
        pixels = inflater.decompress(compressed, usize + 1)
    except zlib.error as exc:
        raise ExtractionError(f"zlib decompression failed: {exc}") from exc
    if len(pixels) > usize or inflater.unconsumed_tail or not inflater.eof:
        raise ExtractionError("compressed data exceeds its declared size or is incomplete")
    if len(pixels) != usize:
        raise ExtractionError("decompressed pixel byte count differs from declared size")
    stride = ((width * bpp + 31) // 32) * 4
    if len(pixels) != stride * abs(height):
        raise ExtractionError("decompressed pixel size does not match DIB dimensions")
    if image_size not in (0, len(pixels)):
        raise ExtractionError("DIB image size does not match decompressed bytes")
    # A palette type with no inline/global entries means retain the original data,
    # but a viewable indexed BMP needs a palette. Monochrome palettes are known.
    if bpp <= 8 and not colors:
        count = clr_used or (1 << bpp)
        if palette_type == 0:
            raise ExtractionError("indexed DIB lacks a documented palette")
        colors = MASK_PALETTE[:count]
    dib = header + b"".join(_rgbquad(c) for c in colors) + pixels
    return dib, b"".join(_rgbquad(c) for c in colors), f"palette-type-{palette_type}"


def make_bmp(dib: bytes, palette_type: int, palette_bytes: bytes | None = None) -> bytes:
    if len(dib) < 40:
        raise ExtractionError("short DIB")
    header_size = struct.unpack_from("<I", dib)[0]
    if header_size < 40 or header_size > len(dib):
        raise ExtractionError("unsupported DIB header")
    hdr = bytearray(dib[:header_size])
    _, width, height, planes, bpp, comp, image_size, xppm, yppm, clr_used, important = BIH.unpack_from(hdr)
    if comp != 0 or planes != 1:
        raise ExtractionError("BMP preview supports BI_RGB only")
    colors_count = clr_used or ((1 << bpp) if bpp <= 8 else 0)
    pal_size = len(palette_bytes) if palette_bytes is not None else colors_count * 4
    palette = palette_bytes if palette_bytes is not None else dib[header_size:header_size + pal_size]
    pixels = dib[header_size + pal_size:]
    if bpp == 2:
        pixels = _to_4bpp(pixels, width, height)
        bpp = 4
        hdr[14:16] = struct.pack("<H", bpp)
        hdr[20:24] = struct.pack("<I", len(pixels))
        # BMP supports 4bpp; retain the source's four mask palette entries.
        colors_count = 4
        struct.pack_into("<I", hdr, 32, colors_count)
    expected = ((width * bpp + 31) // 32) * 4 * abs(height)
    if len(pixels) != expected:
        raise ExtractionError("pixel data length does not match BMP preview layout")
    if bpp <= 8 and len(palette) != colors_count * 4:
        raise ExtractionError("palette is incomplete for BMP preview")
    payload = bytes(hdr) + palette + pixels
    offbits = 14 + len(hdr) + len(palette)
    return BMP_FILE_HEADER.pack(b"BM", 14 + len(payload), 0, 0, offbits) + payload


def extract_one(path: Path, record: dict, slot: int, output: Path,
                global_palette: list[tuple[int, int, int]] | None = None,
                source_paths: set[Path] | None = None) -> dict:
    offset = record["image_offsets"][slot]
    fmt = record["image_formats"][slot]
    palette_type = record["palette_types"][slot]
    if not offset:
        return {"status": "absent", "slot": slot}
    data = path.read_bytes()
    try:
        if fmt == 1:
            dib, palette, palette_info = decode_zlib_resource(data, offset, palette_type, global_palette)
            bmp = make_bmp(dib, palette_type, palette)
        elif fmt == 0 and palette_type == 0:
            # Legacy resource format is a standard BMP file at its resource offset.
            if checked(data, offset, 2, "BMP signature") != b"BM":
                raise ExtractionError("legacy DIB resource is not a BMP")
            size = struct.unpack("<I", checked(data, offset + 2, 4, "BMP size"))[0]
            bmp = checked(data, offset, size, "BMP resource")
            dib = bmp[14:]
            palette_info = "embedded BMP palette"
        else:
            raise ExtractionError(f"unsupported image format {fmt} with palette type {palette_type}")
        source_key = hashlib.sha256(str(path.resolve()).encode("utf-8")).hexdigest()[:10]
        safe_stem = re.sub(r"[^A-Za-z0-9_.-]+", "_", path.stem).strip("._") or "art"
        stem = f"{safe_stem}_{source_key}__{record['table']}_{record['index']:03d}_image{slot}"
        if source_paths is None:
            source_paths = {path.resolve()}
        write_output(output, output / f"{stem}.dib", dib, source_paths)
        write_output(output, output / f"{stem}.bmp", bmp, source_paths)
        return {"status": "extracted", "slot": slot, "offset": offset,
                "format": fmt, "palette_type": PALETTE_TYPES.get(palette_type, "unknown"),
                "palette": palette_info, "dib": f"{stem}.dib", "bmp": f"{stem}.bmp"}
    except (ExtractionError, struct.error, OverflowError) as exc:
        return {"status": "unsupported", "slot": slot, "offset": offset,
                "format": fmt, "palette_type": PALETTE_TYPES.get(palette_type, "unknown"),
                "reason": str(exc)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path, help="AVB/BGB files or directories")
    parser.add_argument("--output", type=Path, required=True, help="output directory (must be empty or not exist)")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        parser.error("output directory must not exist or must be empty; refusing to clobber existing files")
    files = []
    for p in args.paths:
        files.extend(sorted(x for x in p.rglob("*") if x.is_file() and x.suffix.lower() in (".avb", ".bgb"))) if p.is_dir() else files.append(p)
    source_paths = {p.resolve() for p in files}
    if output in source_paths:
        parser.error("output directory cannot be an input file")
    output.mkdir(parents=True, exist_ok=True)
    rows = []
    sources = []
    for path in files:
        try:
            report = inventory.parse_file(path)
            sources.append(report)
            global_palette = [tuple(c) for c in report.get("metadata", {}).get("global_palette_rgb", [])]
            for record in report["pose_records"]:
                for slot in range(3):
                    result = extract_one(path, record, slot, output, global_palette, source_paths)
                    if result["status"] != "absent":
                        rows.append({"file": str(path), "table": record["table"], "index": record["index"], **result})
        except (OSError, inventory.FormatError) as exc:
            rows.append({"file": str(path), "status": "invalid", "reason": str(exc)})
    manifest = {"source_files": len(files), "sources": sources, "images": rows,
                "summary": {state: sum(r.get("status") == state for r in rows)
                            for state in ("extracted", "unsupported", "invalid")}}
    manifest_path = output / "manifest.json"
    try:
        write_output(output, manifest_path, (json.dumps(manifest, indent=2) + "\n").encode("utf-8"), source_paths)
    except ExtractionError as exc:
        parser.error(str(exc))
    print(json.dumps(manifest["summary"], indent=2))
    return int(manifest["summary"]["invalid"] > 0)


if __name__ == "__main__":
    raise SystemExit(main())
