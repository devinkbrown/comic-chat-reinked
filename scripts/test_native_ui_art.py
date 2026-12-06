"""Verify native resource contracts used by the original MFC toolbar and wheel."""
import importlib.util
import struct
import unittest
from pathlib import Path

from PIL import Image

source = Path(__file__).with_name('build-native-ui-art.py')
spec = importlib.util.spec_from_file_location('native_ui_art', source)
art = importlib.util.module_from_spec(spec)
spec.loader.exec_module(art)


# The NetMeeting host mode's toolbars went with NetMeeting.
RETIRED = {'nm_main.bmp', 'nmutool.bmp'}


class NativeUiArtTests(unittest.TestCase):
    def test_all_original_ui_resources_have_registered_replacements(self):
        for original in sorted(art.ARCHIVE.iterdir()):
            if original.suffix.lower() not in ('.bmp', '.ico') or original.name in RETIRED:
                continue
            with self.subTest(original=original.name):
                target = art.RESOURCE / original.name
                self.assertNotEqual(original.read_bytes(), target.read_bytes())
                with Image.open(original) as before, Image.open(target) as after:
                    if target.name == 'tiki2.bmp':
                        # The About illustration gains the dedication band.
                        self.assertEqual(after.size, (before.width, art.ABOUT_HEIGHT))
                    elif target.suffix == '.bmp':
                        self.assertEqual(after.size, before.size)
                    else:
                        self.assertTrue({(16,16),(32,32),(48,48),(256,256)} <= after.ico.sizes())

    def test_mfc_toolbars_keep_four_bit_system_palette(self):
        for name in ('toolbar', 'usertool', 'texttool', 'balloons'):
            target = art.RESOURCE / (name+'.bmp')
            data = target.read_bytes()
            original = (art.ARCHIVE / target.name).read_bytes()
            self.assertEqual(struct.unpack_from('<H', data, 28)[0], 4)
            self.assertEqual(data[54:118], original[54:118])
            self.assertEqual(Image.open(target).convert('RGB').getpixel((0,0)), (192,)*3)

    def test_all_native_command_images_have_small_and_large_frames(self):
        for name in set(art.MAIN + art.MEMBER + art.TEXT + art.BALLOONS):
            if name in ('plug', 'whisper'):
                path = art.RESOURCE / (('notif' if name == 'plug' else name) + '.ico')
            else:
                path = art.ART / 'glyphs' / (name+'.ico')
            with self.subTest(name=name), Image.open(path) as icon:
                self.assertEqual(icon.ico.sizes(), set(art.SIZES))
                for size in [(16,16),(32,32)]:
                    alpha = icon.ico.getimage(size).convert('RGBA').getchannel('A')
                    low, high = alpha.getextrema()
                    self.assertEqual(low, 0)
                    self.assertGreaterEqual(high, 192)
                    self.assertIsNotNone(alpha.point(lambda a: 255 if a >= 128 else 0).getbbox())

    def test_wheel_dibs_keep_native_face_geometry_and_background(self):
        faces = sorted((art.ART / 'wheel').glob('*.bmp'))
        self.assertEqual(len(faces), 8)
        for face in faces:
            with self.subTest(face=face.name), Image.open(face) as large, Image.open(art.RESOURCE / face.name) as small:
                self.assertEqual(large.mode, 'RGB')
                self.assertEqual(large.size, tuple(4*n for n in small.size))
                self.assertEqual(large.getpixel((0,0)), (241,237,224))


if __name__ == '__main__':
    unittest.main()
