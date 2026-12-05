#!/usr/bin/env python3
"""Build the four alternate AVBs using their own registered Art Pack 1 pose tables."""
import argparse
import hashlib
import json
import runpy
import tempfile
from pathlib import Path

from PIL import Image, ImageChops

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
ART = runpy.run_path(str(HERE / "remaster-comic-art.py"))
ARCHIVE = ROOT / "v2.5-beta-1-modern" / "assets" / "original"
PAINTINGS = ROOT / "v2.5-beta-1-modern/assets/remastered/characters"


def ink_bounds(image):
    # Both official editions contain the same black linework at slightly
    # different scales and offsets. Their transparent margins and masks differ.
    red, green, blue = image.convert("RGB").split()
    dark = ImageChops.darker(red, ImageChops.darker(green, blue))
    bounds = dark.point(lambda value: 255 if value < 128 else 0).getbbox()
    if bounds is None:
        raise ValueError("source pose has no registration ink")
    return bounds


def register_painting(paint, original, edition):
    if paint.size != (4 * original.width, 4 * original.height):
        raise ValueError("expected a 4x painting registered to the base edition")
    src = ink_bounds(original)
    dst = ink_bounds(edition)
    sx = (src[2] - src[0]) / (dst[2] - dst[0])
    sy = (src[3] - src[1]) / (dst[3] - dst[1])
    affine = (sx, 0, 4 * (src[0] - dst[0] * sx), 0, sy, 4 * (src[1] - dst[1] * sy))
    size = (4 * edition.width, 4 * edition.height)
    return paint.convert("RGBA").transform(size, Image.Transform.AFFINE, affine, Image.Resampling.BICUBIC)


def project_layers(name, directory):
    variant = PAINTINGS / "artpack1"
    spec = json.loads((variant / f"{name}.json").read_text(encoding="utf-8"))
    base_data, base_report, base_palette = ART["read_avatar"](ARCHIVE / "comicart" / f"{name}.avb")
    source = ARCHIVE / "artpack1" / f"{name}.avb"
    edition_data, edition_report, edition_palette = ART["read_avatar"](source)
    for payload, key in ((base_data, "base_sha256"), (edition_data, "edition_sha256")):
        if hashlib.sha256(payload).hexdigest() != spec[key]:
            raise ValueError(f"{name}: source AVB does not match its edition registration")
    base = {ART["layer_name"](record): record for record in base_report["pose_records"]}
    directory.mkdir(parents=True, exist_ok=True)
    records = []
    resources = set()
    unused = set(spec["layers"])
    for record in edition_report["pose_records"]:
        key = ART["resource_key"](record)
        filename = ART["layer_name"](record)
        image, _, _ = ART["extract_pose"](edition_data, record, edition_palette)
        records.append(ART["registered_record"](record, image.size))
        if key in resources:
            continue
        resources.add(key)
        unused.remove(filename)
        base_name = spec["layers"][filename]
        if base_name is None:
            with Image.open(variant / name / filename) as painted:
                painted.save(directory / filename)
        else:
            original, _, _ = ART["extract_pose"](base_data, base[base_name], base_palette)
            with Image.open(PAINTINGS / name / base_name) as painted:
                register_painting(painted, original, image).save(directory / filename)
    if unused:
        raise ValueError(f"{name}: unreferenced edition drawings {sorted(unused)}")
    ART["write_registration"](directory, source, edition_data, records)
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", choices=("bolo", "cro", "denise", "lynnea"))
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        layers = Path(temp)
        source = project_layers(args.name, layers)
        count = ART["pack_layers"](source, layers, args.output, follow_shared_poses=True)
    print(f"Built {args.name} with {count} Art Pack 1 pose records")


if __name__ == "__main__":
    main()
