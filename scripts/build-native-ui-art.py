"""Build the Windows icon groups, toolbar bitmap strips and expression-wheel artwork.

Run with Pillow from any working directory. The original resources determine the
geometry, background keys and system-color palettes of the classic bitmap strips.
"""
from pathlib import Path
from shutil import copyfile
import struct

from PIL import Image, ImageChops, ImageDraw, ImageOps

ROOT = Path(__file__).resolve().parents[1]
ARCHIVE = ROOT / 'v2.5-beta-1-modern' / 'assets' / 'original' / 'res'
CLIENT = ROOT / 'v2.5-beta-1-modern'
MODERN = CLIENT / 'assets' / 'remastered'
ART = MODERN / 'ui'
RESOURCE = CLIENT / 'res'
SIZES = [(n, n) for n in (16, 17, 20, 24, 32, 40, 48, 64, 96, 128, 256)]
MAIN = 'plug unplug enter exit newroom comic textmode rooms users favorites'.split()
MEMBER = 'coffee profile ignored private email web meeting'.split()
TEXT = 'font palette bold italic underline fixed symbol'.split()
STATUS = 'member-say member-alert text-alert check glasses'.split()
BALLOONS = 'say think whisper action private-action sound whisper-sound'.split()
STRIPS = {
    'toolbar': MAIN, 'usertool': MEMBER, 'texttool': TEXT, 'balloons': BALLOONS,
    'connect': ['plug', 'unplug'], 'member': 'member-say check glasses ignored coffee'.split(),
    'tabbar': 'member-say member-alert textmode text-alert'.split(),
    'oldnew': ['new'], 'stopped': ['stopped'], 'active': ['active'], 'inactive': ['inactive'],
    'activ': ['inactive', 'active'], 'whsprbar': ['whisper'], 'talkers': ['say', 'think', 'shout-bubble'],
    'bmp00001': ['say', 'think', 'whisper', 'action'],
    'nm_main': 'file-open save printer comic textmode'.split(),
    'nmutool': 'coffee ignored private email web'.split(),
    'itoolbar': ['file-open','save','printer', *MAIN[:-1], 'profile','announce','private',
                 'email','web','meeting','font','favorites'],
}
EMOTIONS = dict(ang='angry', bor='bored', coy='coy', hap='happy', hp2='happy-alt',
                laf='laugh', neu='neutral', sad='sad', sca='scared', sho='shout')


def icon_image(name):
    if name in ('plug', 'whisper'):
        filename = 'notif' if name == 'plug' else 'whisper'
        return Image.open(ART / 'icons' / (filename + '.png')).convert('RGBA')
    return Image.open(ART / 'glyphs' / (name + '.png')).convert('RGBA')


def fit(image, size):
    image = ImageOps.contain(image, size, Image.Resampling.LANCZOS)
    cell = Image.new('RGBA', size)
    cell.alpha_composite(image, ((size[0]-image.width)//2, (size[1]-image.height)//2))
    return cell


def write_palette_strip(image, original, destination):
    # MFC substitutes the original palette's button face, shadow and highlight.
    # Pillow's P-mode BMP writer always emits eight bits. These strips need four.
    palette = original.getpalette()[:48]
    swatch = Image.new('P', (1, 1))
    swatch.putpalette(palette + palette[:3] * 240)
    indexed = image.quantize(palette=swatch, dither=Image.Dither.NONE)
    width, height = indexed.size
    stride = (width * 4 + 31) // 32 * 4
    pixels = bytearray(stride * height)
    for row in range(height):
        offset = (height - row - 1) * stride
        for x in range(width):
            index = indexed.getpixel((x, row))
            if index > 15:
                index = 0
            pixels[offset + x//2] |= index << (4 if x % 2 == 0 else 0)
    colors = b''.join(bytes((b, g, r, 0)) for r, g, b in zip(palette[::3], palette[1::3], palette[2::3]))
    info = struct.pack('<IiiHHIIiiII', 40, width, height, 1, 4, 0, len(pixels), 0, 0, 16, 0)
    start = 14 + len(info) + len(colors)
    header = struct.pack('<2sIHHI', b'BM', start + len(pixels), 0, 0, start)
    destination.write_bytes(header + info + colors + pixels)


def build_strips():
    for stem, names in STRIPS.items():
        filename = stem + '.bmp'
        original = Image.open(ARCHIVE / filename)
        key = original.convert('RGB').getpixel((0, 0))
        result = Image.new('RGB', original.size, key)
        width = 17 if stem in ('balloons','whsprbar','talkers') else 16
        for i, name in enumerate(names):
            sprite = fit(icon_image(name), (width - 1, original.height - 1))
            # Avoid a blue or green fringe around native mask-keyed glyphs.
            mask = sprite.getchannel('A')
            if key in ((0,0,255),(0,255,0)):
                mask = mask.point(lambda a: 255 if a >= 112 else 0)
            result.paste(sprite, (width * i, 0), mask)
        if original.mode == '1':
            result.convert('1', dither=Image.Dither.NONE).save(RESOURCE / filename)
        else:
            write_palette_strip(result, original, RESOURCE / filename)


def build_faces():
    wheel = ART / 'wheel'
    wheel.mkdir(exist_ok=True)
    for original in ARCHIVE.glob('fc_*.bmp'):
        _, short, size = original.stem.split('_')
        dimensions = Image.open(original).size
        expression = icon_image(EMOTIONS[short])
        for scale in ((1, 4) if size == 'l' and short != 'neu' else (1,)):
            background = (241, 237, 224) if scale == 4 else (210, 210, 210)
            canvas = Image.new('RGB', tuple(n * scale for n in dimensions), background)
            cell = fit(expression, (canvas.width - scale, canvas.height - scale))
            canvas.paste(cell, (0, 0), cell)
            output = (RESOURCE if scale == 1 else wheel) / original.name
            (canvas if scale == 4 else canvas.convert('L')).save(output)


# The About box (IDD_ABOUTBOX, 279 x 196 dialog units) has a dedication band
# below the original 137-unit illustration: a fine rule, then the butterfly
# with the dedication (IDC_DEDICATION) beside it. Sizes are 1x pixels.
ABOUT_HEIGHT = 358          # 196 dialog units
RULE = (12, 478, 258)       # left, right, y: at 141 dialog units
BUTTERFLY_BOX = (14, 266, 80)   # left, top, size: 8, 146 and 44 dialog units


def add_dedication_band(canvas, scale):
    draw = ImageDraw.Draw(canvas)
    left, right, y = (n * scale for n in RULE)
    draw.rectangle((left, y, right, y + scale - 1), fill=(214, 218, 228))
    left, top, size = (n * scale for n in BUTTERFLY_BOX)
    art = Image.open(ART / 'illustrations' / 'butterfly.png').convert('RGBA')
    art = art.resize((size, size), Image.Resampling.LANCZOS)
    canvas.paste(art, (left, top), art)


def build_illustrations():
    for name in ('bitmap1','tiki2'):
        original = Image.open(ARCHIVE / (name + '.bmp')).convert('RGB')
        box = ImageChops.difference(original, Image.new('RGB', original.size, 'white')).getbbox()
        size = (original.width, ABOUT_HEIGHT) if name == 'tiki2' else original.size
        result = Image.new('RGB', size, 'white')
        art = Image.open(ART / 'illustrations' / (name + '.png'))
        art = art.resize((box[2]-box[0], box[3]-box[1]), Image.Resampling.LANCZOS)
        result.paste(art, (box[0], box[1]))
        if name == 'tiki2':
            add_dedication_band(result, 1)
        result.save(RESOURCE / (name + '.bmp'))
        if name == 'tiki2':
            scale = 3
            detail = Image.new('RGB', tuple(n * scale for n in size), 'white')
            master = Image.open(ART / 'illustrations' / 'tiki2.png').convert('L')
            master = master.resize(((box[2]-box[0])*scale, (box[3]-box[1])*scale), Image.Resampling.LANCZOS)
            detail.paste(master, (box[0]*scale, box[1]*scale))
            add_dedication_band(detail, scale)
            detail.save(ART / 'illustrations' / 'tiki2-hd.bmp')


def main():
    for source in (ART / 'icons').glob('*.png'):
        Image.open(source).save(RESOURCE / (source.stem + '.ico'), sizes=SIZES)
    for name, design in [('chat','comic-chat-app'),('room','room'),('tonet','connect-network')]:
        copyfile(MODERN / (design + '.ico'), RESOURCE / (name + '.ico'))
    for name in sorted(set(MAIN + MEMBER + TEXT + BALLOONS + STATUS) - {'plug','whisper'}):
        cell = Image.new('RGBA', (256, 256))
        cell.alpha_composite(fit(icon_image(name), (224, 224)), (16, 16))
        cell.save(ART / 'glyphs' / (name + '.ico'), sizes=SIZES)
    build_strips()
    build_faces()
    build_illustrations()


if __name__ == '__main__':
    main()
