#!/usr/bin/env python3
"""Crop the empty rows above a character's heads, so it stands as tall as the rest.

    python3 scripts/trim-heads.py kirby    # edit clients/windows/<pack>/kirby.avb in place

Comic Chat scales each pose to fill its slot by the size of its canvas. The
1996 children (Kirby, Buck) were drawn on adult-height head canvases with
about 90 blank rows above the head, so they came out half as tall as everyone
else. This removes the blank rows every face shares (keeping a 2 px margin)
from all of a face's planes, 1x and 4x, and moves the face's joint and balloon
point up by as much, so the drawing does not move against the torso.
Running it again finds no blank rows left and changes nothing.
Needs only the standard library.
"""
import runpy
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NECKS = runpy.run_path(str(ROOT / "scripts/add-necks.py"), run_name="trim")
ICONS, BUILD, CODEC = NECKS["ICONS"], NECKS["BUILD"], NECKS["CODEC"]
plane, covered, avb_path = NECKS["plane"], NECKS["covered"], NECKS["avb_path"]
CHAR = runpy.run_path(str(ROOT / "scripts/build-character.py"), run_name="trim")
K = 4
MARGIN = 2


def blank_top(rows):
    return next((y for y, row in enumerate(rows) if any(row)), len(rows))


def trim(name):
    path = avb_path(name)
    data = bytearray(path.read_bytes())
    report = CODEC["inventory"].parse_file(path)
    palette = report["metadata"].get("global_palette_rgb")
    faces = [r for r in report["pose_records"] if r["table"] == "faces2"]
    if not faces:
        raise SystemExit(f"{name} has no heads")
    planes = {}
    for record in faces:
        offset = record["image_offsets"][0]
        if offset and offset not in planes:
            planes[offset] = BUILD["read_planes"](bytes(data), record, palette)
    # The aura (white outline) reaches furthest: no face may lose any of it.
    cut = min(min(blank_top(covered(p["aura"])), blank_top(covered(p["auraHD"])) // K) for p in planes.values()) - MARGIN
    if cut <= 0:
        print(f"{name}: no blank rows above the heads")
        return
    written = {}
    for offset, p in planes.items():
        if "drawingHD" not in p or "maskHD" not in p or "auraHD" not in p:
            raise SystemExit(f"{name}: a face has no 4x planes")
        drawing, detail = ICONS["pixels"](p["drawing"])[cut:], ICONS["pixels"](p["drawingHD"])[cut * K:]
        blobs = [plane(drawing, detail, "colour")]
        for key in ("mask", "aura"):
            blobs.append(plane(covered(p[key])[cut:], covered(p[key + "HD"])[cut * K:], "mono"))
        at = []
        for blob in blobs:
            at.append(len(data))
            data += blob
        written[offset] = at
    previous = None
    for record in faces:
        offset = record["image_offsets"][0] or previous
        previous = offset
        start = record["record_offset"]
        struct.pack_into("<iii", data, start, *(o - record["offset_adjustment"] for o in written[offset]))
        for pair in (0, 2):  # the neck joint and the balloon point, in face pixels
            x, y = struct.unpack_from("<hh", data, start + 15 + 4 * pair)
            struct.pack_into("<hh", data, start + 15 + 4 * pair, x, y - cut)
        data[start + 33 - 6:start + 33] = bytes(6)  # plain DIBs now
    path.write_bytes(data)
    check = CODEC["inventory"].parse_file(path)
    if not check["valid"]:
        raise SystemExit(f"{path.name}: {check['issues']}")
    print(f"{name}: {cut} blank rows cut from {len(written)} heads ({len(faces)} poses)")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    for n in sys.argv[1:]:
        trim(n)
