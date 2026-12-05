# SPDX-License-Identifier: MIT
# Draws the butterfly beside the Comic Chat: Reinked dedication to the former
# MSN staff, in the spirit of the MSN butterfly: four glossy, overlapping
# teardrop wings in orange, blue, yellow and green around a slim dark body.
# Usage: python scripts/draw-dedication-butterfly.py OUT.png
import math
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 2048          # drawing size; the result is reduced to 512 x 512
BODY = (S * 0.5, S * 0.47)


def teardrop(angle, length, width):
    """Mask of a wing: its point at the body, its round end outward."""
    a = math.radians(angle)
    pts = []
    for i in range(400):
        t = 2 * math.pi * i / 400
        along = length * (1 - math.cos(t)) / 2
        across = width * math.sin(t) * (1 - math.cos(t)) / 2 * 0.95
        pts.append((BODY[0] + along * math.cos(a) - across * math.sin(a),
                    BODY[1] + along * math.sin(a) + across * math.cos(a)))
    mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(mask).polygon(pts, fill=255)
    return mask.filter(ImageFilter.GaussianBlur(2))


def shade(colour, light, angle, length):
    """A wing's colour: lighter toward its round end, deeper by the body."""
    a = math.radians(angle)
    hx = BODY[0] + math.cos(a) * length * 0.72
    hy = BODY[1] + math.sin(a) * length * 0.72 - length * 0.08
    small = 128
    img = Image.new('RGB', (small, small))
    px = img.load()
    for y in range(small):
        for x in range(small):
            d = min(1.0, math.hypot(x * S / small - hx, y * S / small - hy) / (length * 0.95))
            px[x, y] = tuple(int(light[i] + (colour[i] - light[i]) * d ** 0.45) for i in range(3))
    return img.resize((S, S), Image.BICUBIC)


def highlight(angle, length, width):
    """A soft white gloss across the outer half of a wing."""
    a = math.radians(angle)
    cx = BODY[0] + math.cos(a) * length * 0.66
    cy = BODY[1] + math.sin(a) * length * 0.66
    glow = Image.new('L', (S, S), 0)
    r = width * 0.24
    ImageDraw.Draw(glow).ellipse((cx - r * 1.4, cy - r - width * 0.12, cx + r * 1.4, cy + r * 0.5 - width * 0.12), fill=120)
    return glow.filter(ImageFilter.GaussianBlur(width * 0.12))


# angle (degrees, screen coordinates), length, width, colour, lighter colour
WINGS = [
    (152, 0.36, 0.30, (255, 184, 0), (255, 222, 90)),   # lower left: yellow
    (28, 0.36, 0.30, (96, 186, 40), (170, 228, 110)),    # lower right: green
    (222, 0.50, 0.40, (240, 90, 20), (255, 160, 80)),   # upper left: orange
    (318, 0.50, 0.40, (0, 150, 230), (90, 205, 255)),    # upper right: blue
]

picture = Image.new('RGBA', (S, S), (0, 0, 0, 0))
for angle, length, width, colour, light in WINGS:
    length *= S
    width *= S
    mask = teardrop(angle, length, width)
    wing = shade(colour, light, angle, length).convert('RGBA')
    gloss = highlight(angle, length, width)
    wing = Image.composite(Image.new('RGBA', (S, S), (255, 255, 255, 255)), wing, ImageChops.multiply(gloss, mask))
    # Slightly translucent, so overlapping wings show through each other.
    wing.putalpha(mask.point(lambda v: v * 235 // 255))
    picture = Image.alpha_composite(picture, wing)

body = Image.new('RGBA', (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(body)
navy = (34, 40, 74, 255)
bx, by = BODY
d.rounded_rectangle((bx - 42, by - S * 0.13, bx + 42, by + S * 0.17), radius=42, fill=navy)
d.ellipse((bx - 66, by - S * 0.185, bx + 66, by - S * 0.12), fill=navy)
for side in (1, -1):
    pts = []
    for i in range(50):
        t = i / 49
        pts.append((bx + side * (20 + t * S * 0.11), by - S * 0.175 - t * S * 0.13 + t * t * S * 0.03))
    d.line(pts, fill=navy, width=20, joint='curve')
    ex, ey = pts[-1]
    d.ellipse((ex - 26, ey - 26, ex + 26, ey + 26), fill=navy)
picture = Image.alpha_composite(picture, body)

box = picture.getbbox()
picture = picture.crop(box)
side = max(picture.size) + 40
square = Image.new('RGBA', (side, side), (0, 0, 0, 0))
square.paste(picture, ((side - picture.size[0]) // 2, (side - picture.size[1]) // 2))
square.resize((512, 512), Image.LANCZOS).save(sys.argv[1])
