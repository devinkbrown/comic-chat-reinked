import importlib.util
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

SCRIPT = Path(__file__).with_name("extract-comic-art.py")
spec = importlib.util.spec_from_file_location("extract_comic_art", SCRIPT)
extractor = importlib.util.module_from_spec(spec)
assert spec.loader
spec.loader.exec_module(extractor)


def resource(width=2, height=1, bpp=1, palette_type=3, pixels=b"\x80\0\0\0"):
    palette = b""
    if palette_type == 2:
        entries = bytes((255, 0, 0, 0, 255, 0))
        pl = struct.pack("<h", 2) + entries
        palette = struct.pack("<hh", 257, len(pl)) + pl
    stride = ((width * bpp + 31) // 32) * 4
    pixels = pixels[:stride]
    header = struct.pack("<IiiHHIIiiII", 40, width, height, 1, bpp, 0,
                         len(pixels), 0, 0, 0, 0)
    return palette + header + struct.pack("<II", len(pixels), len(zlib.compress(pixels))) + zlib.compress(pixels)


class ExtractTests(unittest.TestCase):
    def test_zlib_monochrome_exports_valid_bmp(self):
        dib, _, _ = extractor.decode_zlib_resource(resource(), 0, 3)
        bmp = extractor.make_bmp(dib, 3)
        self.assertEqual(bmp[:2], b"BM")
        self.assertEqual(struct.unpack_from("<I", bmp, 14)[0], 40)
        self.assertEqual(struct.unpack_from("<H", bmp, 28)[0], 1)

    def test_local_palette_preserved(self):
        data = resource(palette_type=2)
        dib, palette, _ = extractor.decode_zlib_resource(data, 0, 2)
        self.assertEqual(struct.unpack_from("<I", dib, 32)[0], 0)
        self.assertGreater(len(extractor.make_bmp(dib, 2, palette)), len(dib))

    def test_masked_2bpp_is_repacked_to_bmp_4bpp(self):
        data = resource(width=4, bpp=2, palette_type=4, pixels=b"\x1b\0\0\0")
        dib, palette, _ = extractor.decode_zlib_resource(data, 0, 4)
        bmp = extractor.make_bmp(dib, 4, palette)
        self.assertEqual(struct.unpack_from("<H", bmp, 28)[0], 4)

    def test_truncated_compressed_data_rejected(self):
        with self.assertRaises(extractor.ExtractionError):
            extractor.decode_zlib_resource(b"\0" * 12, 0, 3)

    def test_output_can_be_written_to_user_selected_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "chosen" / "output"
            root.mkdir(parents=True)
            target = root / "asset.dib"
            extractor.write_output(root, target, b"art", set())
            self.assertEqual(target.read_bytes(), b"art")

    def test_output_refuses_traversal_overwrite_and_source_collision(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "out"
            root.mkdir()
            outside = Path(temp) / "outside"
            with self.assertRaises(extractor.ExtractionError):
                extractor.write_output(root, outside, b"bad", set())
            source = root / "source.avb"
            source.write_bytes(b"source")
            with self.assertRaises(extractor.ExtractionError):
                extractor.write_output(root, source, b"bad", {source.resolve()})
            existing = root / "existing"
            existing.write_bytes(b"original")
            with self.assertRaises(extractor.ExtractionError):
                extractor.write_output(root, existing, b"bad", set())
            self.assertEqual(existing.read_bytes(), b"original")


if __name__ == "__main__":
    unittest.main()
