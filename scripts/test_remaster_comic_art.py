import runpy
import json
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

from PIL import Image, ImageChops
from PIL import ImageOps

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
art = runpy.run_path(str(HERE / "remaster-comic-art.py"))
native_probe = None
legacy_probe = None


class RegisteredLayerTests(unittest.TestCase):
    def _neck_strips(self, name, bounds, include_skin=False):
        import io
        builder = runpy.run_path(str(ROOT / "clients/portable/scripts/build_art_resources.py"))
        data, report, palette = art["read_avatar"](ROOT / f"clients/windows/comicart/{name}.avb")
        left, top, right, bottom = bounds
        # Sample a narrow strip at the torso joint, using the renderer's
        # head offset. Hair touching a collar alone can hide a missing neck.
        faces, torsos = {}, {}
        for record in report["pose_records"]:
            face = record["table"] == "faces2"
            layers = faces if face else torsos
            key = (record["image_offsets"][0], tuple(record["anchors"]))
            if key in layers:
                continue
            x, y, *offset = record["anchors"]
            if face:
                x -= offset[0]
                y -= offset[1]
            planes = builder["read_planes"](data, record, palette)
            strips = {}
            for suffix, scale in (("", 1), ("HD", 8)):
                box = tuple(n * scale for n in (x + left, y + top, x + right, y + bottom))

                def strip(plane):
                    with Image.open(io.BytesIO(planes[plane + suffix])) as image:
                        return image.crop(box)

                drawing = strip("drawing").convert("RGB") if include_skin and not face else None
                strips[scale] = (strip("mask").convert("L"), drawing)
            layers[key] = strips
        return faces, torsos

    def test_neck_overlap_in_every_pose(self):
        expected = {
            "buck": (14, 11),
            "kirby": (12, 13),
            "lance": (8, 10),
            "mike": (9, 7),
            "susan": (19, 11),
            "tiki": (14, 9),
            "veronica": (12, 14),
            "dan": (17, 7),
        }
        for name, counts in expected.items():
            faces, torsos = self._neck_strips(name, (-2, -2, 2, 2))
            self.assertEqual((len(faces), len(torsos)), counts, name)
            for face, head in faces.items():
                for torso, body in torsos.items():
                    for scale in (1, 8):
                        with self.subTest(name=name, face=face, torso=torso, scale=scale):
                            # Masks are white outside the drawing. The joint must be
                            # covered throughout, with at least one row's worth of
                            # actual overlap so touching edges alone cannot pass.
                            a, b = head[scale][0], body[scale][0]
                            self.assertIsNone(ImageChops.darker(a, b).getbbox())
                            overlap = ImageChops.lighter(a, b).histogram()[0]
                            self.assertGreaterEqual(overlap, 4 * scale * scale)

    def test_anna_neck_meets_every_jaw(self):
        faces, torsos = self._neck_strips("anna", (-3, -2, 3, 10), include_skin=True)
        self.assertEqual((len(faces), len(torsos)), (11, 10))
        for face, head in faces.items():
            for torso, body in torsos.items():
                for scale in (1, 8):
                    with self.subTest(face=face, torso=torso, scale=scale):
                        mask, drawing = body[scale]
                        exposed = head[scale][0]  # white where the head leaves the torso visible
                        self.assertIsNone(ImageChops.darker(mask, exposed).getbbox())
                        # Skin is warmer than the cream knit beneath it.
                        red, _, blue = drawing.split()
                        warm = ImageChops.subtract(red, blue)
                        skin = sum(warm.histogram(mask=exposed)[66:])
                        self.assertGreater(skin, 20 * scale * scale)

    def test_jpeg_detail_plane_is_returned_as_the_jpeg(self):
        # An 8x painting ("CCHAT-J3") after a 2x2 base BMP: the reader hands back
        # the JPEG itself, and refuses one that is cut short or is not a JPEG.
        import io
        base = struct.pack("<2sIHHI", b"BM", 70, 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, 16, 0, 0, 0, 0)
        base += bytes(16)
        buffer = io.BytesIO()
        Image.new("RGB", (16, 16), (200, 30, 60)).save(buffer, "JPEG")
        jpeg = buffer.getvalue()
        def resource(body):
            return base + b"CCHAT-J3" + struct.pack("<III", 8, 48 * 16, len(body)) + body
        decode = art["codec"]["decode_registered_detail"]
        self.assertEqual(decode(resource(jpeg), 0, 70), (16, 16, "jpeg", jpeg))
        self.assertIsNone(decode(resource(jpeg)[:-10], 0, 70))
        self.assertIsNone(decode(resource(b"\x89PNG" + jpeg[4:]), 0, 70))

    def test_jpeg_xl_detail_plane_rebuilds_the_jpeg(self):
        # The same painting losslessly recompressed as JPEG XL ("CCHAT-X3"):
        # the reader hands back the original JPEG byte for byte, or with
        # keep_jxl the JPEG XL itself; it refuses a plane that is not JPEG XL.
        import io, os, shutil
        folder = os.environ.get("JXL_TOOLS")
        cjxl = shutil.which("cjxl", path=folder) if folder else shutil.which("cjxl")
        if not cjxl:
            self.skipTest("cjxl (libjxl) is not available")
        base = struct.pack("<2sIHHI", b"BM", 70, 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, 16, 0, 0, 0, 0)
        base += bytes(16)
        buffer = io.BytesIO()
        Image.new("RGB", (16, 16), (200, 30, 60)).save(buffer, "JPEG")
        jpeg = buffer.getvalue()
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, "in.jpg").write_bytes(jpeg)
            subprocess.run([cjxl, str(Path(tmp, "in.jpg")), str(Path(tmp, "out.jxl")), "--lossless_jpeg=1"],
                           check=True, capture_output=True)
            jxl = Path(tmp, "out.jxl").read_bytes()
        def resource(body):
            return base + b"CCHAT-X3" + struct.pack("<III", 8, 48 * 16, len(body)) + body
        decode = art["codec"]["decode_registered_detail"]
        self.assertEqual(decode(resource(jxl), 0, 70), (16, 16, "jpeg", jpeg))
        self.assertEqual(decode(resource(jxl), 0, 70, keep_jxl=True), (16, 16, "jxl", jxl))
        self.assertIsNone(decode(resource(jpeg), 0, 70))

    def test_backdrop_keeps_camera_crop_and_legacy_fallback(self):
        source = ROOT / "clients/windows/assets/original/comicart/yellow.bgb"
        original, old_record, base = art["read_backdrop"](source)
        with tempfile.TemporaryDirectory() as tmp:
            edit = Path(tmp) / "painting.png"
            output = Path(tmp) / "backdrop.bgb"
            base.save(edit)
            copy = Path(tmp) / "unchanged.bgb"
            art["pack_backdrop"](source, edit, copy)
            self.assertEqual(copy.read_bytes(), original)
            Image.new("RGB", (base.width + 1, base.height)).save(edit)
            with self.assertRaisesRegex(ValueError, "canvas"):
                art["pack_backdrop"](source, edit, output)
            Image.new("RGBA", base.size).save(edit)
            with self.assertRaisesRegex(ValueError, "opaque"):
                art["pack_backdrop"](source, edit, output)
            self.assertFalse(output.exists())
            enlarged = base.resize((base.width * 2, base.height * 2))
            left, top, x, y = 31, 61, 5, 7
            enlarged.putpixel((2 * left + x, 2 * top + y), (251, 9, 114))
            enlarged.save(edit)
            art["pack_backdrop"](source, edit, output)
            packed, record, fallback = art["read_backdrop"](output)
            pos = old_record["record_offset"]
            self.assertEqual(packed[:pos], original[:pos])
            self.assertEqual(packed[pos + 6:len(original)], original[pos + 6:])
            self.assertEqual(base.size, fallback.size)
            offset = record["image_offsets"][0]
            end = offset + struct.unpack_from("<I", packed, offset + 2)[0]
            details = art["codec"]["decode_registered_detail"](packed, offset, end)
            self.assertEqual(details[:3], (*enlarged.size, 24))
            fallback_color = bytes(fallback.getpixel((left + x // 2, top + y // 2))).hex()
            self.assertNotEqual(fallback_color, "fb0972")
            def check(probe, factor, px, py, color):
                subprocess.run([probe, "--background-crop", output, str(factor), str(left),
                                str(top), str(px), str(py), color], check=True)
            if native_probe:
                check(native_probe, 2, x, y, "fb0972")
                check(native_probe, 1, x // 2, y // 2, fallback_color)
            if legacy_probe:
                check(legacy_probe, 2, x, y, fallback_color)
            if native_probe:
                output.write_bytes(packed[:-1] + bytes([packed[-1] ^ 1]))
                check(native_probe, 2, x, y, fallback_color)

    def test_enlarged_pose_cache_reuse(self):
        if native_probe is None:
            self.skipTest("native MFC probe required")
        subprocess.run([native_probe, "--cache-cycle", str(ROOT / "clients/windows/comicart/hugh.avb")],
                       check=True)

    def check_pack(self, source, compress=True):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            layers = base / "layers"
            art["export_layers"](source, layers)
            copy = base / "copy.avb"
            self.assertEqual(art["pack_layers"](source, layers, copy), 0)
            self.assertEqual(source.read_bytes(), copy.read_bytes())
            original, manifest, palette = art["read_avatar"](source)
            record = manifest["pose_records"][0]
            path = layers / art["layer_name"](record)
            with Image.open(path) as layer:
                edited = layer.resize((2 * layer.width, 2 * layer.height), Image.Resampling.NEAREST)
                alpha = layer.getchannel("A")
                x, y = next((x, y) for y in range(1, layer.height-1) for x in range(1, layer.width-1)
                            if all(alpha.getpixel((x+dx, y+dy)) for dx in (-1,0,1) for dy in (-1,0,1)))
            edited.putpixel((2*x, 2*y), (252, 11, 175, 255))
            edited.save(path)
            updated = base / source.name
            self.assertEqual(art["pack_layers"](source, layers, updated, compress_detail=compress), 1)
            packed, new_manifest, new_palette = art["read_avatar"](updated)
            for before, after in zip(manifest["pose_records"], new_manifest["pose_records"], strict=True):
                for field in ("table", "index", "emotion", "intensity", "anchors"):
                    self.assertEqual(before[field], after[field])
            new_record = new_manifest["pose_records"][0]
            changed, _, _ = art["extract_pose"](packed, new_record, new_palette)
            old, old_mask, old_aura = art["extract_pose"](original, record, palette)
            self.assertEqual(old.size, changed.size)
            self.assertEqual(old.getchannel("A").tobytes(), changed.getchannel("A").tobytes())
            if record["palette_types"][0] == 4:
                for slot, prior in ((1, old_mask), (2, old_aura)):
                    bitmap = art["image_resource"](packed, new_record, slot, new_palette)
                    self.assertEqual(prior.tobytes(), ImageOps.invert(bitmap.convert("L")).tobytes())
            else:
                self.assertEqual(record["image_offsets"][1:], new_record["image_offsets"][1:])
            offset = str(new_record["image_offsets"][0])
            color = bytes(changed.getpixel((x,y))[:3]).hex()
            if legacy_probe:
                # The stock BMP reader stops at bfSize and draws the base image.
                for factor in (1, 2):
                    subprocess.run([legacy_probe, str(updated), offset, str(factor),
                                    str(factor*x), str(factor*y), color], check=True)
            if native_probe:
                subprocess.run([native_probe, str(source)], check=True)
                subprocess.run([native_probe, str(updated), offset, "1", str(x), str(y), color], check=True)
                subprocess.run([native_probe, str(updated), offset, "2", str(2*x), str(2*y), "fc0baf"], check=True)
            if record["palette_types"][1] == 5:
                # Bolo's original shared mask stays in place, leaving this
                # optional drawing as the final resource in the file.
                start = int(offset)
                size, = struct.unpack_from("<I", packed, start+2)
                end = start+size
                decode = art["codec"]["decode_registered_detail"]
                detail = decode(packed, start, end)
                self.assertIsNotNone(detail)
                self.assertEqual(packed[end:end+8], b"CCHAT-Z3" if compress else b"CCHAT-HD")
                broken = {"truncated": packed[:-1]}
                if compress:
                    broken["invalid checksum"] = packed[:-1] + bytes([packed[-1] ^ 1])
                    broken["oversized stored"] = packed[:end+16] + struct.pack("<I", 16*1024*1024+1) + packed[end+20:]
                    broken["oversized decoded"] = packed[:end+12] + struct.pack("<I", 16*1024*1024+1) + packed[end+16:]
                    for delta in (-1, 1):
                        body = zlib.compress(bytes(len(detail[3])+delta))
                        broken[f"decoded length {delta:+d}"] = packed[:end+16] + struct.pack("<I", len(body)) + body
                for scenario, corrupted in broken.items():
                    with self.subTest(scenario=scenario):
                        self.assertIsNone(decode(corrupted, start, end))
                        if native_probe:
                            updated.write_bytes(corrupted)
                            subprocess.run([native_probe, str(updated), offset, "2", str(2*x), str(2*y), color], check=True)

    def test_native_masked_monochrome(self):
        self.check_pack(ROOT / "clients/windows/assets/original/comicart/anna.avb")

    def test_native_dual_mask(self):
        self.check_pack(ROOT / "clients/windows/assets/original/comicart/bolo.avb")

    def test_raw_detail_backward_compatibility(self):
        self.check_pack(ROOT / "clients/windows/assets/original/comicart/bolo.avb", compress=False)

    def test_color_inside_nimbus_only_pose(self):
        source = ROOT / "clients/windows/assets/original/comicart/cro.avb"
        data, original, palette = art["read_avatar"](source)
        record = original["pose_records"][-1]
        layer, mask, aura = art["extract_pose"](data, record, palette)
        self.assertIsNone(mask)
        inside, outside = (100, 220), (0, 0)
        self.assertEqual((layer.getpixel(inside)[3], aura.getpixel(inside)), (0, 255))
        self.assertEqual((layer.getpixel(outside)[3], aura.getpixel(outside)), (0, 0))
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "layers"
            art["export_layers"](source, directory)
            ink = (84, 47, 28, 255)
            layer.putpixel(inside, ink)
            layer.putpixel(outside, ink)
            layer.save(directory / art["layer_name"](record))
            output = Path(tmp) / "edit.avb"
            self.assertEqual(art["pack_layers"](source, directory, output), 1)
            packed, report, palette = art["read_avatar"](output)
            updated = report["pose_records"][-1]
            colored, mask, new_aura = art["extract_pose"](packed, updated, palette)
            self.assertEqual(colored.getpixel(inside), ink)
            self.assertEqual(colored.getpixel(outside)[3], 0)
            self.assertIsNone(mask)
            self.assertEqual(updated["image_offsets"][1:], record["image_offsets"][1:])
            self.assertEqual(new_aura.tobytes(), aura.tobytes())

    def test_sparse_edit_follows_exact_source_aliases(self):
        source = ROOT / "clients/windows/assets/original/comicart/bolo.avb"
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "layers"
            art["export_layers"](source, directory)
            first = directory / "faces2_000.png"
            for other in directory.glob("*.png"):
                if other != first:
                    other.unlink()
            with Image.open(first) as original:
                image = original.resize((2*original.width, 2*original.height), Image.Resampling.NEAREST)
            image.save(first)
            output = Path(tmp) / "out.avb"
            self.assertEqual(art["pack_layers"](source, directory, output, follow_shared_poses=True), 3)
            _, before, _ = art["read_avatar"](source)
            _, after, _ = art["read_avatar"](output)
            first_offsets = after["pose_records"][0]["image_offsets"]
            self.assertNotEqual(first_offsets, before["pose_records"][0]["image_offsets"])
            for index, (old, new) in enumerate(zip(before["pose_records"], after["pose_records"], strict=True)):
                expected = first_offsets if index < 3 else old["image_offsets"]
                self.assertEqual(new["image_offsets"], expected)
                for field in ("table", "index", "emotion", "intensity", "anchors"):
                    self.assertEqual(old[field], new[field])

    def test_legacy_separate_bitmaps(self):
        self.check_pack(ROOT / "clients/windows/assets/original/artpack1/archive/bolo.avb")

    def test_rebuild_alternate_edition_with_exclusive_pose(self):
        builder = runpy.run_path(str(HERE / "build-artpack-variants.py"))
        with tempfile.TemporaryDirectory() as tmp:
            layers = Path(tmp) / "layers"
            source = builder["project_layers"]("denise", layers)
            registration = json.loads((layers / "registration.json").read_text(encoding="utf-8"))
            self.assertEqual(len(registration["layers"]), 32)
            self.assertEqual(len(list(layers.glob("*.png"))), 18)
            self.assertFalse((layers / "faces2_003.png").exists())
            exclusive = builder["PAINTINGS"] / "artpack1/denise/faces2_019.png"
            with Image.open(exclusive) as expected, Image.open(layers / exclusive.name) as projected:
                self.assertEqual(expected.tobytes(), projected.tobytes())
            output = Path(tmp) / "edition.avb"
            self.assertEqual(art["pack_layers"](source, layers, output, follow_shared_poses=True), 32)
            _, stock, _ = art["read_avatar"](source)
            _, edition, _ = art["read_avatar"](output)
            before, after = stock["pose_records"], edition["pose_records"]
            self.assertEqual(after[2]["image_offsets"], after[3]["image_offsets"])
            self.assertNotEqual(after[19]["image_offsets"], after[18]["image_offsets"])
            for old, new in zip(before, after, strict=True):
                for key in ("table", "index", "emotion", "intensity", "anchors"):
                    self.assertEqual(old[key], new[key])

    def test_named_silhouette_extension_preserves_masks_and_aliases(self):
        source = ROOT / "clients/windows/assets/original/artpack1/kevin.avb"
        data, report, palette = art["read_avatar"](source)
        old, mask, aura = art["extract_pose"](data, report["pose_records"][0], palette)
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "layers"
            art["export_layers"](source, directory)
            name = "faces2_000.png"
            for path in directory.glob("*.png"):
                if path.name != name:
                    path.unlink()
            edited = old.resize((2*old.width, 2*old.height), Image.Resampling.NEAREST)
            edited.paste((123, 48, 17, 255), (328, 224, 340, 230))
            edited.save(directory / name)
            output = Path(tmp) / "extension.avb"
            with self.assertRaisesRegex(ValueError, "unknown or missing"):
                art["pack_layers"](source, directory, output, extend_silhouettes=["missing.png"])
            self.assertEqual(art["pack_layers"](source, directory, output, follow_shared_poses=True,
                                                extend_silhouettes=[name]), 2)
            packed, new, pal = art["read_avatar"](output)
            records = new["pose_records"]
            self.assertEqual(records[0]["image_offsets"], records[1]["image_offsets"])
            self.assertEqual(records[2:], report["pose_records"][2:])
            drawing, coverage, nimbus = art["extract_pose"](packed, records[0], pal)
            base_pixel = drawing.getpixel((167, 113))
            self.assertEqual(base_pixel[3], 255)
            self.assertLess(max(abs(a-b) for a, b in zip(base_pixel[:3], (123, 48, 17))), 10)
            self.assertEqual(coverage.getpixel((167, 113)), 255)
            self.assertEqual(mask.getpixel((167, 113)), 0)
            self.assertEqual(ImageChops.subtract(mask, coverage).getbbox(), None)
            self.assertEqual(ImageChops.subtract(aura, nimbus).getbbox(), None)
            self.assertEqual(ImageChops.difference(mask, coverage).getbbox(), (164, 112, 170, 115))
            self.assertEqual(nimbus.crop((0, 0, 150, old.height)).tobytes(),
                             aura.crop((0, 0, 150, old.height)).tobytes())
            offset = str(records[0]["image_offsets"][0])
            if native_probe:
                subprocess.run([native_probe, str(output), offset, "2", "334", "226", "7b3011"], check=True)
            if legacy_probe:
                subprocess.run([legacy_probe, str(output), offset, "1", "167", "113",
                                bytes(base_pixel[:3]).hex()], check=True)

    def test_edited_alpha_moves_native_mask_and_white_nimbus(self):
        source = ROOT / "clients/windows/assets/original/comicart/pedagog.avb"
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "layers"
            art["export_layers"](source, directory)
            original, report, palette = art["read_avatar"](source)
            record = report["pose_records"][0]
            old, mask, aura = art["extract_pose"](original, record, palette)
            self.assertEqual(mask.tobytes(), aura.tobytes())
            self.assertEqual(art["nimbus_radius"](old, aura), 4)
            path = directory / art["layer_name"](record)
            with Image.open(path) as layer:
                edit = layer.resize((2 * layer.width, 2 * layer.height), Image.Resampling.NEAREST)
            edit.paste((20, 40, 120, 255), (18, 18, 42, 42))
            edit.putpixel((10, 10), (20, 40, 120, 255))
            edit.save(path)
            output = Path(tmp) / "out.avb"
            self.assertEqual(art["pack_layers"](source, directory, output, True), 1)
            packed, report, palette = art["read_avatar"](output)
            changed = report["pose_records"][0]
            self.assertEqual(changed["anchors"], record["anchors"])
            updated, mask, aura = art["extract_pose"](packed, changed, palette)
            self.assertEqual(updated.getpixel((14, 14)), (20, 40, 120, 255))
            self.assertEqual(mask.getpixel((6, 10)), 0)
            self.assertEqual(aura.getpixel((6, 10)), 255)
            self.assertEqual(aura.getpixel((4, 10)), 0)
            raw_output = Path(tmp) / "raw.avb"
            art["pack_layers"](source, directory, raw_output, True, compress_detail=False)
            raw_data, raw_report, _ = art["read_avatar"](raw_output)
            for slot in (1, 2):
                offset = changed["image_offsets"][slot]
                size = int.from_bytes(packed[offset+2:offset+6], "little")
                self.assertEqual(packed[offset+size:offset+size+8], b"CCHAT-Z1")
                width, height, depth, pixels = art["codec"]["decode_registered_detail"](packed, offset, offset+size)
                self.assertEqual((width, height, depth), (*edit.size, 1))
                self.assertEqual(len(pixels), ((width+31)//32)*4*height)
                raw_offset = raw_report["pose_records"][0]["image_offsets"][slot]
                raw_size, = struct.unpack_from("<I", raw_data, raw_offset+2)
                self.assertEqual(raw_data[raw_offset+raw_size:raw_offset+raw_size+8], b"CCHAT-M1")
                self.assertEqual(art["codec"]["decode_registered_detail"](raw_data, raw_offset, raw_offset+raw_size),
                                 (width, height, depth, pixels))
                if native_probe:
                    for file, resource in ((output, offset), (raw_output, raw_offset)):
                        subprocess.run([native_probe, str(file), str(resource), "2", "10", "10", "000000",
                                        str(slot)], check=True)
            if native_probe:
                subprocess.run([native_probe, str(output), str(changed["image_offsets"][0]),
                                "2", "20", "20", "142878"], check=True)
            if legacy_probe:
                subprocess.run([legacy_probe, str(output)], check=True)


if __name__ == "__main__":
    for option in ("--native-probe", "--legacy-probe"):
        if option in sys.argv:
            index = sys.argv.index(option)
            binary = str(Path(sys.argv[index + 1]).resolve())
            if option == "--native-probe":
                native_probe = binary
            else:
                legacy_probe = binary
            del sys.argv[index:index + 2]
    unittest.main()
