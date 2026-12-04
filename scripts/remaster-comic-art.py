#!/usr/bin/env python3
"""Export registered v2.5 avatar layers and put edited layers back in native AVB files."""
import argparse
import hashlib
import io
import json
import runpy
import struct
import zlib
from pathlib import Path

from PIL import Image, ImageChops, ImageFilter, ImageOps

codec = runpy.run_path(str(Path(__file__).with_name("extract-comic-art.py")))


def image_resource(data, record, slot, palette):
    offset = record["image_offsets"][slot]
    if not offset:
        return None
    if record["image_formats"][slot] == 1:
        kind = record["palette_types"][slot]
        dib, colors, _ = codec["decode_zlib_resource"](data, offset, kind, palette)
        bmp = codec["make_bmp"](dib, kind, colors)
    elif record["image_formats"][slot] == 0 and data[offset:offset+2] == b"BM":
        size, = struct.unpack_from("<I", data, offset + 2)
        bmp = codec["checked"](data, offset, size, "AVB bitmap")
    else:
        raise ValueError("unsupported pose image format")
    with Image.open(io.BytesIO(bmp)) as image:
        image.load()
        return image.copy()


def extract_pose(data, record, palette):
    drawing = image_resource(data, record, 0, palette)
    if drawing is None:
        raise ValueError("missing drawing")
    if record["palette_types"][0] == 4:
        # CPose::ConvertMasksCommon: foreground = low bit AND high bit,
        # coverage = high bit, aura = either bit. DIB index 1 is black.
        mask = drawing.point([0, 0, 255, 255] + [0]*252, mode="L")
        aura = drawing.point([0, 255, 255, 255] + [0]*252, mode="L")
        rgb = drawing.point([255, 255, 255, 0] + [0]*252, mode="L").convert("RGB")
    else:
        rgb = drawing.convert("RGB")
        mask = image_resource(data, record, 1, palette)
        if mask and record["palette_types"][1] == 5:
            aura = mask.point([0, 0, 255, 255] + [0]*252, mode="L")
            mask = mask.point([0, 255, 0, 255] + [0]*252, mode="L")
        else:
            if mask:
                mask = ImageOps.invert(mask.convert("L"))
            aura = image_resource(data, record, 2, palette)
            if aura:
                aura = ImageOps.invert(aura.convert("L"))
    # The GDI drawing is ANDed with the destination. Non-white drawing pixels
    # can be visible even outside the explicit white-underlay mask.
    red, green, blue = rgb.split()
    ink = ImageOps.invert(ImageChops.darker(red, ImageChops.darker(green, blue))).point(
        lambda value: 255 if value else 0)
    coverage = ImageChops.lighter(ink, mask) if mask is not None else ink
    rgb.putalpha(coverage)
    return rgb, mask, aura


def bmp_bytes(image):
    output = io.BytesIO()
    image.save(output, "BMP")
    return output.getvalue()


def layer_name(record):
    return f"{record['table']}_{record['index']:03}.png"


def read_avatar(path):
    report = codec["inventory"].parse_file(path)
    if not report["valid"] or report["kind"] not in ("simple-avatar", "complex-avatar"):
        raise ValueError("expected a valid AVB character")
    return path.read_bytes(), report, report["metadata"].get("global_palette_rgb")


def registered_record(record, size):
    return {key: record[key] for key in ("table", "index", "emotion", "intensity", "anchors")} | {
        "file": layer_name(record), "size": list(size)}


def write_registration(directory, source, data, records):
    (directory / "registration.json").write_text(json.dumps({
        "source": source.name, "sha256": hashlib.sha256(data).hexdigest(), "layers": records
    }, indent=2) + "\n", encoding="utf-8")


def export_layers(source, directory):
    data, report, palette = read_avatar(source)
    directory.mkdir(parents=True, exist_ok=False)
    records = []
    for record in report["pose_records"]:
        image, _, _ = extract_pose(data, record, palette)
        image.save(directory / layer_name(record), "PNG")
        records.append(registered_record(record, image.size))
    write_registration(directory, source, data, records)
    return len(records)


def detail_plane(image, scale, compress=True):
    if scale == 1:
        return b""
    if image.mode == "1":
        stride = ((image.width + 31) // 32) * 4
        pixels = image.tobytes("raw", "1", stride, -1)
        marker = b"CCHAT-M1"
    else:
        stride = (image.width * 3 + 3) & ~3
        pixels = image.tobytes("raw", "BGR", stride, -1)
        marker = b"CCHAT-HD"
    if compress:
        stored = zlib.compress(pixels, 9)
        if len(stored) + 4 < len(pixels):
            marker = b"CCHAT-Z1" if image.mode == "1" else b"CCHAT-Z3"
            return struct.pack("<8sIII", marker, scale, len(pixels), len(stored)) + stored
    return struct.pack("<8sII", marker, scale, len(pixels)) + pixels


def nimbus_radius(drawing, aura):
    # Some AVBs include the entire white rim in BOTH binary masks. Measure
    # from the original ink to the rim's outside boundary, independently of
    # how the artist encoded the white underlay.
    if aura is None:
        return 0
    red, green, blue = drawing.convert("RGB").split()
    ink = ImageOps.invert(ImageChops.darker(red, ImageChops.darker(green, blue))).point(
        lambda amount: 255 if amount > 10 else 0)
    boundary = ImageChops.subtract(aura, aura.filter(ImageFilter.MinFilter(3)))
    count = boundary.histogram()[255]
    for radius in range(13):
        if 2 * ImageChops.darker(boundary, ink).histogram()[255] >= count:
            return radius
        ink = ink.filter(ImageFilter.MaxFilter(3))
    return 12


def mask_bitmap(coverage):
    return ImageOps.invert(coverage).convert("1", dither=Image.Dither.NONE)


def resource_key(record):
    return tuple(tuple(record[field]) for field in ("image_offsets", "image_formats", "palette_types"))


def pack_layers(source, directory, output, use_edited_silhouette=False, follow_shared_poses=False,
                compress_detail=True, extend_silhouettes=()):
    data, report, palette = read_avatar(source)
    manifest = json.loads((directory / "registration.json").read_text(encoding="utf-8"))
    if manifest["sha256"] != hashlib.sha256(data).hexdigest():
        raise ValueError("layer registration belongs to a different source AVB")
    extensions = set(extend_silhouettes)
    if extensions:
        if use_edited_silhouette:
            raise ValueError("choose either silhouette extension or replacement")
        supplied = {layer_name(record) for record in report["pose_records"]
                    if (directory / layer_name(record)).is_file()}
        if extensions - supplied:
            raise ValueError(f"unknown or missing silhouette layers: {sorted(extensions - supplied)}")
    result = bytearray(data)
    changed = 0
    shared_layers = {}
    if follow_shared_poses:
        for record in report["pose_records"]:
            layer = directory / layer_name(record)
            if layer.is_file():
                shared_layers.setdefault(resource_key(record), []).append(layer)
    payload_offsets = {}
    for record in report["pose_records"]:
        layer = directory / layer_name(record)
        if not layer.is_file():
            aliases = shared_layers.get(resource_key(record), [])
            if not aliases:
                continue
            if len(aliases) > 1 and len({p.read_bytes() for p in aliases}) != 1:
                raise ValueError(f"{layer.name}: multiple different edits share the source drawing; supply this PNG")
            layer = aliases[0]
        extend = layer.name in extensions
        original, mask, aura = extract_pose(data, record, palette)
        with Image.open(layer) as edited:
            scale = edited.width // original.width
            if scale not in (1, 2, 4) or edited.size != (scale * original.width, scale * original.height):
                raise ValueError(f"{layer.name}: expected registered 1x, 2x or 4x canvas, got {edited.size}")
            stride = (edited.width * 3 + 3) & ~3
            if stride * edited.height > 16 * 1024 * 1024:
                raise ValueError(f"{layer.name}: artwork exceeds the native detail-plane limit")
            rgba = edited.convert("RGBA")
        # Flatten onto white (the identity color for SRCAND), then trim to
        # the source silhouette. Existing mask, nimbus and joint metadata
        # continue to determine how the original engine assembles each pose.
        white = Image.new("RGB", rgba.size, "white")
        rgb = Image.composite(rgba.convert("RGB"), white, rgba.getchannel("A"))
        if scale == 1 and rgba.tobytes() == original.tobytes():
            continue
        if use_edited_silhouette or extend:
            footprint_hd = rgba.getchannel("A").point(lambda a: 255 if a >= 128 else 0)
            if footprint_hd.getextrema() != (0, 255):
                raise ValueError(f"{layer.name}: a silhouette needs both opaque and transparent pixels")
            footprint = footprint_hd.resize(original.size, Image.Resampling.BOX).point(
                lambda a: 255 if a >= 128 else 0)
            if extend:
                if mask is None or aura is None:
                    raise ValueError(f"{layer.name}: extending a silhouette requires an existing mask and nimbus")
                source_coverage = original.getchannel("A")
                source_hd = source_coverage.resize(rgb.size, Image.Resampling.NEAREST)
                added = ImageChops.subtract(footprint, source_coverage)
                added_hd = ImageChops.subtract(footprint_hd, source_hd)
                footprint = ImageChops.lighter(footprint, source_coverage)
                footprint_hd = ImageChops.lighter(footprint_hd, source_hd)
        else:
            footprint = original.getchannel("A")
            if mask is None and aura is not None:
                # Some original poses use only a nimbus under the drawing.
                # Their uncolored interior was white in the SRCAND bitmap.
                footprint = ImageChops.lighter(footprint, aura)
            footprint_hd = footprint.resize(rgb.size, Image.Resampling.NEAREST)
        rgb = Image.composite(rgb, white, footprint_hd)
        details = {0: detail_plane(rgb, scale, compress_detail)}
        if scale > 1:
            rgb = rgb.resize(original.size, Image.Resampling.LANCZOS)
        rgb = Image.composite(rgb, Image.new("RGB", original.size, "white"), footprint)
        if not (use_edited_silhouette or extend) and not details[0] and rgb.tobytes() == original.convert("RGB").tobytes():
            continue
        replacements = {0: rgb}
        if use_edited_silhouette or extend:
            radius = nimbus_radius(original, aura)
            for factor, ink in ((1, footprint), (scale, footprint_hd)):
                if extend:
                    ink = added if factor == 1 else added_hd
                rim = ink.filter(ImageFilter.MaxFilter(2*radius*factor + 1)) if radius else ink
                if extend:
                    ink = ImageChops.lighter(ink, mask.resize(ink.size, Image.Resampling.NEAREST))
                    rim = ImageChops.lighter(rim, aura.resize(rim.size, Image.Resampling.NEAREST))
                for slot, plane in ((1, ink), (2, rim)):
                    if factor == 1:
                        replacements[slot] = mask_bitmap(plane)
                    else:
                        details[slot] = detail_plane(mask_bitmap(plane), factor, compress_detail)
        elif record["palette_types"][0] == 4:
            # The old foreground carried the mask and aura in the same two
            # bits. Emit those exact two planes separately for the color pose.
            replacements[1] = ImageOps.invert(mask).convert("1", dither=Image.Dither.NONE)
            replacements[2] = ImageOps.invert(aura).convert("1", dither=Image.Dither.NONE)
        start = record["record_offset"]
        for slot, image in replacements.items():
            payload = bmp_bytes(image) + details.get(slot, b"")
            digest = hashlib.sha256(payload).digest()
            if digest not in payload_offsets:
                payload_offsets[digest] = len(result)
                result.extend(payload)
            relative = payload_offsets[digest] - record["offset_adjustment"]
            struct.pack_into("<I", result, start + slot * 4, relative)
            if record["table"].endswith("2"):
                descriptor = start + (27 if record["table"] == "faces2" else 19)
                result[descriptor + slot] = 0  # AIF_DIB
                result[descriptor + 3 + slot] = 0  # AIP_NOPALETTE
        changed += 1
    with output.open("xb") as stream:
        stream.write(result)
    return changed


def read_backdrop(source):
    report = codec["inventory"].parse_file(source)
    if not report["valid"] or report["kind"] != "backdrop" or len(report["pose_records"]) != 1:
        raise ValueError("expected a BGB file with one registered backdrop")
    record = report["pose_records"][0]
    data = source.read_bytes()
    original = image_resource(data, record, 0, report["metadata"].get("global_palette_rgb"))
    if original is None:
        raise ValueError("backdrop record has no drawing")
    return data, record, original.convert("RGB")


def pack_backdrop(source, painting, output):
    data, record, original = read_backdrop(source)
    with Image.open(painting) as edited:
        scale = edited.width // original.width
        if scale not in (1, 2, 4) or edited.size != (original.width * scale, original.height * scale):
            raise ValueError(f"{painting.name}: expected an exact 1x, 2x or 4x backdrop canvas")
        stride = (edited.width * 3 + 3) & ~3
        if stride * edited.height > 16 * 1024 * 1024:
            raise ValueError("backdrop exceeds the native detail-plane limit")
        if edited.convert("RGBA").getchannel("A").getextrema() != (255, 255):
            raise ValueError("backdrop paintings must be opaque")
        image = edited.convert("RGB")
    result = bytearray(data)
    if scale != 1 or image.tobytes() != original.tobytes():
        # The original CChatBackdrop loader reads the ordinary BMP. Newer
        # clients can use the registered companion for an enlarged camera crop.
        base = image.resize(original.size, Image.Resampling.LANCZOS) if scale != 1 else image
        struct.pack_into("<IBB", result, record["record_offset"],
                         len(result) - record["offset_adjustment"], 0, 0)
        result.extend(bmp_bytes(base))
        result.extend(detail_plane(image, scale))
    with output.open("xb") as stream:
        stream.write(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    export = commands.add_parser("export", help="write registered transparent PNGs to a new directory")
    pack = commands.add_parser("pack", help="apply edited PNGs and create a new native AVB")
    backdrop = commands.add_parser("pack-backdrop", help="pack an opaque registered painting into a new BGB")
    backdrop.add_argument("source", type=Path)
    backdrop.add_argument("painting", type=Path)
    backdrop.add_argument("output", type=Path)
    for command in (export, pack):
        command.add_argument("source", type=Path)
        command.add_argument("directory", type=Path)
    pack.add_argument("output", type=Path)
    pack.add_argument("--use-edited-silhouette", action="store_true",
                      help="derive registered base and detail masks and nimbus from the edited PNG alpha")
    pack.add_argument("--extend-silhouette", action="append", default=[], metavar="LAYER",
                      help="extend an existing mask and nimbus only where the named PNG adds coverage (repeatable)")
    pack.add_argument("--follow-shared-poses", action="store_true",
                      help="apply a supplied PNG to omitted records that share all its original image resources")
    pack.add_argument("--raw-detail", action="store_true",
                      help="write uncompressed detail planes for earlier HD-capable builds")
    args = parser.parse_args()
    try:
        if args.command == "export":
            print(f"Exported {export_layers(args.source, args.directory)} registered pose records")
        elif args.command == "pack-backdrop":
            pack_backdrop(args.source, args.painting, args.output)
            print(f"Built {args.output.name}")
        else:
            count = pack_layers(args.source, args.directory, args.output, args.use_edited_silhouette,
                                args.follow_shared_poses, not args.raw_detail, args.extend_silhouette)
            print(f"Replaced {count} pose records")
    except (OSError, ValueError, KeyError, struct.error) as exc:
        parser.exit(1, f"{exc}\n")


if __name__ == "__main__":
    main()
