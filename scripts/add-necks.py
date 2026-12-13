#!/usr/bin/env python3
"""Give remastered heads a neck again.

    python3 scripts/add-necks.py anna 6    # raise anna's head 6 px and paint the neck (run once)

In 1996 the face layer carried the neck down into the collar. The remastered
faces stop at the chin, so the chin sat on the collar and the head looked
stuck to the shoulders. For each torso this script:

  * raises the neck joint (where the head hangs) by the given 1x pixels, and
  * paints the neck into the torso drawing, behind the torso's own pixels,
    from under the chin down into the collar, centred on the collar and a
    little narrower than it, with the white outline and the mask grown to match.

The neck's colour comes from the neutral remastered face (the skin just above
the chin). Only characters whose head is drawn over the torso (AVB flag 4)
qualify, so the hidden top of the neck never shows. Running it twice raises
the head twice: restore the AVB from git first.
Needs only the standard library.
"""
import runpy
import statistics
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHAR = runpy.run_path(str(ROOT / "scripts/build-character.py"), run_name="necks")
ICONS, BUILD, CODEC = CHAR["ICONS"], CHAR["BUILD"], CHAR["CODEC"]
plane, dilate, shrink = CHAR["plane"], CHAR["dilate"], CHAR["shrink"]
K = 4  # detail planes are 4x


def covered(blob):
    """0/1 rows from a monochrome mask BMP: 1 where the pose covers (black)."""
    return [bytearray(1 if sum(p) < 384 else 0 for p in row) for row in ICONS["pixels"](blob)]


def avb_path(name):
    for pack in ("comicart", "artpack1"):
        path = ROOT / "clients/windows" / pack / f"{name}.avb"
        if path.is_file():
            return path
    raise SystemExit(f"no character {name}")


def skin_and_chin(data, face, palette):
    """Skin colour, chin row and chin centre (face 1x coordinates) of a remastered face."""
    planes = BUILD["read_planes"](data, face, palette)
    drawing = ICONS["pixels"](planes["drawingHD"])
    cover = covered(planes["maskHD"])
    h, w = len(drawing), len(drawing[0])
    fcx = face["anchors"][0] * K
    # Skin: saturated, fairly light pixels. The chin is the lowest skin row near the joint.
    def skin(p):
        return sum(p) > 240 and max(p) - min(p) > 30
    band = range(max(0, fcx - 40 * K), min(w, fcx + 40 * K))
    rows = [y for y in range(h) if sum(1 for x in band if cover[y][x] and skin(drawing[y][x])) > 2 * K]
    if not rows:
        return None
    chin = rows[-1]
    near = [drawing[y][x] for y in range(max(0, chin - 10 * K), chin - 2 * K) for x in band
            if cover[y][x] and skin(drawing[y][x])]
    colour = tuple(int(statistics.median(p[c] for p in near)) for c in range(3))
    xs = [x for y in range(chin - 6 * K, chin - 3 * K) for x in band if cover[y][x] and skin(drawing[y][x])]
    jaw = (statistics.quantiles(xs, n=20)[-1] - statistics.quantiles(xs, n=20)[0]) / K
    centre = statistics.median(xs) / K
    return colour, chin / K, centre, jaw


def neck(name, lift):
    path = avb_path(name)
    data = bytearray(path.read_bytes())
    report = CODEC["inventory"].parse_file(path)
    meta = report["metadata"]
    if not meta.get("flags", 0) & 4:
        raise SystemExit(f"{name}: the torso is drawn over the head, so a neck would cover the chin")
    palette = meta.get("global_palette_rgb")
    faces = [r for r in report["pose_records"] if r["table"] == "faces2"]
    torsos = [r for r in report["pose_records"] if r["table"] == "torsos2"]
    measured = skin_and_chin(bytes(data), faces[0], palette)
    if not measured:
        raise SystemExit(f"{name}: no skin found above the chin")
    colour, _, chin_x, jaw = measured
    fcx, _, fdx, _ = faces[0]["anchors"][:4]
    under_chin = fdx - fcx + chin_x  # the chin's centre, right of the torso joint
    width = max(8.0, min(13.0, jaw * 0.5))
    ink = tuple(int(c * 0.28) for c in colour)
    shade = tuple(int(c * 0.72) for c in colour)
    print(f"{name}: skin {colour}, head raised {lift} px")
    written = {}
    previous = None
    for record in torsos:
        offset = record["image_offsets"][0]
        if not offset:  # a ditto record reuses the previous torso's drawing
            offset = previous
        previous = offset
        if offset not in written:
            planes = BUILD["read_planes"](bytes(data), record, palette)
            drawing = ICONS["pixels"](planes["drawingHD"])
            mask = covered(planes["maskHD"])
            aura = covered(planes["auraHD"])
            h, w = len(drawing), len(drawing[0])
            tcx = record["anchors"][0] * K
            # The neck hangs under the chin and runs down to the collar: the
            # torso's topmost pixels in that column.
            mid = (record["anchors"][0] + under_chin) * K
            band = range(max(0, int(mid) - 2 * K), min(w, int(mid) + 2 * K))
            collar = next((y for y in range(h) if any(mask[y][x] for x in band)), h)
            x0, x1 = mid - width * K / 2, mid + width * K / 2
            # Where the collar under the chin is far below the torso's top (the
            # neck column misses the collar), the head already meets the torso.
            near = range(max(0, int(mid) - 24 * K), min(w, int(mid) + 24 * K))
            highest = next((y for y in range(h) if any(mask[y][x] for x in near)), collar)
            if collar - highest > 8 * K:
                x1 = x0  # paint nothing
                print(f"  torso {record['index']}: the collar is not under the chin; no neck painted")
            reach = 2  # a thin white outline, as the 1996 neck had
            top = collar - (lift + 3) * K  # three pixels hidden under the chin
            neck_cover = [bytearray(w) for _ in range(h)]
            for y in range(max(0, top), collar + 4 * K):
                for x in range(max(0, int(x0)), min(w, int(x1) + 1)):
                    d = min(x + 0.5 - x0, x1 - x - 0.5)
                    if d < 0 or mask[y][x]:
                        continue
                    if d < 3.5:
                        pixel = ink
                    else:
                        s = max(0.0, 1 - (y - top) / (6 * K))  # shadow under the chin
                        pixel = tuple(int(colour[c] * (1 - s) + shade[c] * s) for c in range(3))
                    drawing[y][x] = pixel
                    neck_cover[y][x] = 1
            grown = dilate(neck_cover, int(round(reach * K)))
            mask = [bytearray(a | b for a, b in zip(m, n)) for m, n in zip(mask, neck_cover)]
            aura = [bytearray(a | b for a, b in zip(r, g)) for r, g in zip(aura, grown)]
            small = shrink(mask, K)
            base = [[tuple(sum(drawing[y * K + j][x * K + i][c] for j in range(K) for i in range(K)) // (K * K)
                           for c in range(3)) if small[y][x] else (255, 255, 255)
                     for x in range(w // K)] for y in range(h // K)]
            blobs = (plane(base, drawing, "colour"), plane(small, mask, "mono"), plane(shrink(aura, K), aura, "mono"))
            at = []
            for blob in blobs:
                at.append(len(data))
                data += blob
            written[offset] = at
        start = record["record_offset"]
        adjust = record["offset_adjustment"]
        struct.pack_into("<iii", data, start, *(o - adjust for o in written[offset]))
        x, y = struct.unpack_from("<hh", data, start + 15)
        struct.pack_into("<hh", data, start + 15, x, y - lift)
        data[start + 25 - 6:start + 25] = bytes(6)  # plain DIBs now
    path.write_bytes(data)
    check = CODEC["inventory"].parse_file(path)
    if not check["valid"]:
        raise SystemExit(f"{path.name}: {check['issues']}")
    print(f"  {len(written)} torso drawings, {len(torsos)} poses")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    neck(sys.argv[1], int(sys.argv[2]))
