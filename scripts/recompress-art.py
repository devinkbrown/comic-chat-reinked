#!/usr/bin/env python3
"""Recompress the JPEG paintings in comic art files losslessly as JPEG XL.

    python3 scripts/recompress-art.py [FILE_OR_DIR ...]     (default: both packs)

Each "CCHAT-J3" plane (an 8x painting stored as JPEG) becomes a "CCHAT-X3"
plane: the same JPEG recompressed with JPEG XL's lossless JPEG transcoding,
about a fifth smaller. Clients rebuild the original JPEG file byte for byte
before decoding it, so the pictures cannot change. A plane is converted only if
djxl gives back the identical JPEG, and every file is re-read afterwards and
compared plane by plane with the original before it replaces it.

Resources are laid out again in order with their offsets repointed, as
redraw-8x.py's compaction does. Planes already in X3 are left as they are, so
the script can run again after authoring tools write new J3 planes.

Needs cjxl and djxl from libjxl 0.7 or later on PATH, or in the folder named by
the JXL_TOOLS environment variable.
"""
import os, runpy, shutil, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INVENTORY = runpy.run_path(str(ROOT / "scripts/inventory-comic-art.py"))
BUILD = runpy.run_path(str(ROOT / "clients/portable/scripts/build_art_resources.py"), run_name="art")
PACKS = [ROOT / "clients/windows/comicart", ROOT / "clients/windows/artpack1"]


def tool(name):
    folder = os.environ.get("JXL_TOOLS")
    found = shutil.which(name, path=folder) if folder else shutil.which(name)
    if not found:
        raise SystemExit(f"{name} not found: put libjxl's tools on PATH or set JXL_TOOLS")
    return found


CJXL, DJXL = tool("cjxl"), tool("djxl")


def recompress(jpeg):
    """The JXL recompression of jpeg, or None if it does not rebuild it exactly or is no smaller."""
    with tempfile.TemporaryDirectory() as work:
        src, jxl, back = (Path(work) / n for n in ("in.jpg", "out.jxl", "back.jpg"))
        src.write_bytes(jpeg)
        quiet = dict(check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([CJXL, str(src), str(jxl), "--lossless_jpeg=1", "-e", "9", "--num_threads=1"], **quiet)
        subprocess.run([DJXL, str(jxl), str(back), "--num_threads=1"], **quiet)
        packed = jxl.read_bytes()
        return packed if back.read_bytes() == jpeg and len(packed) < len(jpeg) else None


def j3_plane(data, offset, end):
    """(bmp_size, scale, raw, jpeg, plane_end) for a resource whose BMP has a J3 plane, else None."""
    if data[offset:offset + 2] != b"BM":
        return None
    size, = struct.unpack_from("<I", data, offset + 2)
    at = offset + size
    if at + 20 > end or data[at:at + 8] != b"CCHAT-J3":
        return None
    scale, raw, stored = struct.unpack_from("<III", data, at + 8)
    if at + 20 + stored > end:
        raise SystemExit(f"J3 plane at 0x{at:x} runs past its resource")
    return size, scale, raw, data[at + 20:at + 20 + stored], at + 20 + stored


def convert(path, pool):
    data = path.read_bytes()
    report = INVENTORY["parse_file"](path)
    if any(r["offset_adjustment"] and r["table"] != "backdrop" for r in report["pose_records"]):
        print(f"{path.name}: skipped (avatar offset adjustments)")
        return 0
    base = report["resource_start"]
    offsets = sorted(set(report["resource_offsets"]))
    bounds = offsets[1:] + [len(data)]
    found = {off: j3_plane(data, off, end) for off, end in zip(offsets, bounds)}
    jobs = {off: pool.submit(recompress, p[3]) for off, p in found.items() if p}
    if not jobs:
        return 0

    out = bytearray(data[:base])
    moved = {}
    for off, end in zip(offsets, bounds):
        moved[off] = len(out)
        plane = found[off]
        packed = jobs[off].result() if plane else None
        if packed is None:
            out += data[off:end]
            continue
        size, scale, raw, _, plane_end = plane
        out += data[off:off + size]
        out += b"CCHAT-X3" + struct.pack("<III", scale, raw, len(packed)) + packed
        out += data[plane_end:end]  # anything the resource carried after its plane
    for r in report["pose_records"]:
        if r["table"] == "backdrop":
            rel = moved[r["image_offsets"][0]] - r["offset_adjustment"]
            if rel <= 0:
                raise SystemExit(f"{path.name}: backdrop offset {rel} after relocation")
            struct.pack_into("<I", out, r["record_offset"], rel)
        else:
            struct.pack_into("<iii", out, r["record_offset"], *(moved[o] if o else 0 for o in r["image_offsets"]))
    icon = report["metadata"].get("icon")
    if icon:
        old = struct.pack("<i", icon["offset"])
        at = bytes(out[:base]).find(old)
        if at < 0 or bytes(out[:base]).find(old, at + 1) >= 0:
            raise SystemExit(f"{path.name}: icon offset not found once in the header")
        struct.pack_into("<i", out, at, moved[icon["offset"]])

    # Every plane of every pose must read back as before, X3 rebuilt to its JPEG.
    tmp = path.with_suffix(path.suffix + ".new")
    tmp.write_bytes(out)
    try:
        after = INVENTORY["parse_file"](tmp)
        if not after["valid"] or len(after["pose_records"]) != len(report["pose_records"]):
            raise SystemExit(f"{path.name}: rewritten file does not parse the same")
        palette = report["metadata"].get("global_palette_rgb")
        for old_r, new_r in zip(report["pose_records"], after["pose_records"]):
            a = BUILD["read_planes"](data, old_r, palette)
            b = BUILD["read_planes"](bytes(out), new_r, palette)
            if a != b:
                raise SystemExit(f"{path.name}: {old_r['table']} {old_r['index']} reads differently after recompression")
        if icon:
            ai, bi = report["metadata"]["icon"], after["metadata"]["icon"]
            if data[ai["offset"]:ai["offset"] + 64] != out[bi["offset"]:bi["offset"] + 64]:
                raise SystemExit(f"{path.name}: icon moved wrongly")
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)
    saved = len(data) - len(out)
    print(f"{path.name}: {sum(1 for j in jobs.values() if j.result())}/{len(jobs)} paintings, "
          f"{len(data) / 1e6:.1f} -> {len(out) / 1e6:.1f} MB")
    return saved


def main():
    targets = [Path(a) for a in sys.argv[1:]] or PACKS
    files = []
    for t in targets:
        files += sorted(p for p in t.iterdir() if p.suffix.lower() in (".avb", ".bgb")) if t.is_dir() else [t]
    saved = 0
    with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for f in files:
            saved += convert(f, pool)
    print(f"saved {saved / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
