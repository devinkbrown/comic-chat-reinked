"""Build the Qt resource from the registered comic art and remastered interface icons."""
from pathlib import Path
import hashlib
import json
import re
import runpy
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parents[3]
codec = runpy.run_path(str(HERE / "scripts/extract-comic-art.py"))
BIH = codec["BIH"]
WHITE_BLACK = bytes.fromhex("ffffff0000000000")


def bitmap(width, height, depth, pixels, palette=b""):
    header = BIH.pack(40, width, height, 1, depth, 0, len(pixels), 0, 0, len(palette) // 4, 0)
    return codec["make_bmp"](header + palette + pixels, 0, palette)


def split_mask(dib, palette, bit):
    # CPose::ConvertMasksCommon maps each two-bit pixel into a 1bpp
    # drawing / underlay / nimbus. Original monochrome index 1 is black.
    size, width, height, _, depth, *_ = BIH.unpack_from(dib)
    if depth != 2 or height <= 0:
        raise ValueError("expected bottom-up 2bpp masked plane")
    data = memoryview(dib)[size + len(palette):]
    stride = (width * 2 + 31) // 32 * 4
    dst_stride = (width + 31) // 32 * 4
    table = bytes(sum(bit((v >> (6 - i * 2)) & 3) << (3 - i) for i in range(4)) for v in range(256))
    pixels = bytearray(dst_stride * height)
    for row in range(height):
        line = data[row * stride:(row + 1) * stride]
        for i in range((width + 7) // 8):
            pixels[row * dst_stride + i] = table[line[2 * i]] << 4 | table[line[2 * i + 1]]
    return bitmap(width, height, 1, pixels, WHITE_BLACK)


def read_planes(data, record, palette, keep_jxl=False):
    result = {}
    for slot, offset in enumerate(record["image_offsets"]):
        if not offset:
            continue
        key = ("drawing", "mask", "aura")[slot]
        fmt = record["image_formats"][slot]
        kind = record["palette_types"][slot]
        if fmt == 1:
            dib, colors, _ = codec["decode_zlib_resource"](data, offset, kind, palette)
            if kind == 4:
                result["drawing"] = split_mask(dib, colors, lambda x: x == 3)
                result["mask"] = split_mask(dib, colors, lambda x: x >> 1)
                result["aura"] = split_mask(dib, colors, lambda x: x != 0)
            elif kind == 5:
                result["mask"] = split_mask(dib, colors, lambda x: x & 1)
                result["aura"] = split_mask(dib, colors, lambda x: x >> 1)
            else:
                result[key] = codec["make_bmp"](dib, kind, colors)
        elif fmt == 0:
            if data[offset:offset+2] != b"BM":
                raise ValueError("missing legacy BMP")
            size, = struct.unpack_from("<I", data, offset+2)
            result[key] = codec["checked"](data, offset, size, "native bitmap")
            detail = codec["decode_registered_detail"](data, offset, offset+size, keep_jxl)
            if detail:
                width, height, depth, pixels = detail
                result[key+"HD"] = pixels if depth in ("jpeg", "jxl") else bitmap(width, height, depth, pixels, bytes.fromhex("00000000ffffff00") if depth == 1 else b"")
        else:
            raise ValueError(f"unsupported art resource format {fmt}")
    return result


def main():
    rcc, encoder, output = sys.argv[1:4]
    output = Path(output).resolve()
    source = HERE / "clients/windows/comicart"
    catalog = {}
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        tree = ET.Element("RCC")
        group = ET.SubElement(tree, "qresource", prefix="/classic")
        seen = set()
        paintings = []  # (bitmap, name) of 4x colour drawings, encoded as JPEG below
        def add(name, blob):
            if name not in seen:
                (root/name).parent.mkdir(parents=True, exist_ok=True)
                (root/name).write_bytes(blob)
                ET.SubElement(group, "file", alias=name).text = name
                seen.add(name)
        expansion = source.parent / "artpack1"
        ui = source.parent / "assets/remastered/ui"
        ui_images = sorted((*ui.glob("glyphs/*.png"), *ui.glob("icons/*.png")))
        for path in ui_images:
            add("ui/" + path.relative_to(ui).as_posix(), path.read_bytes())
        app_icon = ui.parent / "comic-chat-app.png"
        add("ui/comic-chat-app.png", app_icon.read_bytes())
        # The butterfly beside the dedication in the About boxes.
        butterfly = ui / "illustrations/butterfly.png"
        add("ui/butterfly.png", butterfly.read_bytes())
        # Keep colliding pack editions under local-only resource IDs.
        # Their IRC announcement still uses the original AVB basename.
        for path in sorted(source.glob("*")) + sorted(expansion.glob("*")):
            if path.suffix.lower() not in (".avb", ".bgb"): continue
            local_id = "artpack1/" + path.stem if path.stem in catalog else path.stem
            report = codec["inventory"].parse_file(path)
            if not report["valid"]: raise ValueError(f"{path.name}: {report['issues']}")
            data = path.read_bytes()
            meta = report["metadata"]
            entry = {"kind":report["kind"], "flags":meta.get("flags", 0), "records":[]}
            entry["wireName"] = path.stem
            catalog[local_id] = entry
            if icon := meta.get("icon"):
                planes = read_planes(data, {"image_offsets": [icon["offset"]], "image_formats": [icon["format"]],
                                            "palette_types": [icon["palette"]]}, meta.get("global_palette_rgb"))
                plane = planes.get("drawingHD", planes["drawing"])
                entry["icon"] = hashlib.sha256(plane).hexdigest() + ".bmp"
                add(entry["icon"], plane)
            for record in report["pose_records"]:
                # JPEG XL paintings go into the bundle as they are: the app rebuilds
                # the JPEG they were recompressed from (classic_art.cpp).
                planes = read_planes(data, record, meta.get("global_palette_rgb"), keep_jxl=True)
                item = {k:record[k] for k in ("emotion", "intensity", "anchors") if k in record}
                item["table"] = record["table"]
                for key, blob in planes.items():
                    if key == "drawing":
                        item["size"] = struct.unpack_from("<ii", blob, 18)
                        if "drawingHD" in planes:
                            continue  # the 4x painting replaces it
                    name = hashlib.sha256(blob).hexdigest()
                    if key == "drawingHD":
                        name += ".jpg"
                        if name not in seen and (blob[:3] == b"\xff\xd8\xff" or codec["is_jxl"](blob)):
                            add(name, blob)  # already JPEG, or JPEG XL rebuilt to it (an 8x painting)
                            seen.add(name)
                        elif name not in seen:
                            paintings.append((blob, name))
                            ET.SubElement(group, "file", alias=name).text = name
                            seen.add(name)
                    else:
                        name += ".bmp"
                        add(name, blob)
                    item[key] = name
                entry["records"].append(item)
        strings = (source.parent / "chat.rc").read_text(encoding="cp1252")
        titles = sorted((int(i), s) for i, s in re.findall(r'^\s*IDS_TITLE(\d+)\s+"([^"\n]+)"', strings, re.M))
        def label(key):
            return re.search(r'^\s*' + key + r'\s+"([^"\n]+)"', strings, re.M).group(1)
        add("titles.json", json.dumps({"titles": [s for _, s in titles], "starring": label("ID_STARRING"),
            "family": label("ID_COMIC_FONT_NAME"), "points": int(label("IDS_DFLT_COMICSPNTSIZE")),
            "weight": int(label("IDS_COMICS_BOLD_DFLT"))}).encode())
        add("catalog.json", json.dumps(catalog,separators=(",",":")).encode())
        (root/"in").mkdir()
        with open(root/"paintings.txt", "w", encoding="utf-8") as listing:
            for i, (blob, name) in enumerate(paintings):
                (root/"in"/f"{i}.bmp").write_bytes(blob)
                listing.write(f"{root/'in'/f'{i}.bmp'}\t{root/name}\n")
        subprocess.run([encoder, str(root/"paintings.txt")], check=True)
        qrc = root/"classic.qrc"
        ET.ElementTree(tree).write(qrc,encoding="utf-8")
        # Readers may still use the previous bundle during an incremental build.
        # Publish on this filesystem only after rcc has closed a complete file.
        with tempfile.TemporaryDirectory(dir=output.parent) as staging:
            candidate=Path(staging)/output.name
            subprocess.run([rcc,"--binary","--threshold","0","--compress-algo","zlib","--compress","9",
                            "-o",str(candidate),str(qrc)],check=True)
            candidate.replace(output)
    if len(sys.argv) > 4:
        def escape(path): return str(path).replace("\\","/").replace(" ",r"\ ").replace("#",r"\#").replace("$","$$")
        deps = [p for folder in (source, expansion) for pattern in ("*.avb","*.bgb") for p in sorted(folder.glob(pattern))]
        deps += [Path(encoder), source.parent/"chat.rc", HERE/"scripts/extract-comic-art.py", HERE/"scripts/inventory-comic-art.py"]
        deps += [app_icon, butterfly, *ui_images]
        Path(sys.argv[4]).write_text(escape(sys.argv[3])+": "+" ".join(map(escape,deps))+"\n", encoding="utf-8")


if __name__ == "__main__":
    main()
