# SPDX-License-Identifier: MIT
# Draws the butterfly beside the Comic Chat: Reinked dedication to the former
# MSN staff, after the 2000-2010 MSN butterfly: glassy, overlapping wings in
# blue, orange, green and yellow around a slanted blue body, seen in flight.
# Usage: python scripts/draw-dedication-butterfly.py OUT.png
import math
import sys

import numpy as np
from PIL import Image, ImageFilter

S = 1536                     # drawing size; the result is reduced to 512 x 512
Y, X = np.mgrid[0:S, 0:S].astype(np.float32) / S


def axes(px, py, angle):
    a = math.radians(angle)
    ux, uy = math.cos(a), math.sin(a)
    along = (X - px) * ux + (Y - py) * uy
    across = -(X - px) * uy + (Y - py) * ux
    return along, across


def teardrop(px, py, angle, length, width, a=0.7, b=0.45):
    """A wing pointed at (px, py), widening to a round end `length` away.
    Returns its coverage and the position along it (0 at the point, 1 at the end)."""
    along, across = axes(px, py, angle)
    t = np.clip(along / length, 0, 1)
    # An egg-shaped outline, widest at a/(a+b) of the way along.
    peak = (a / (a + b)) ** a * (b / (a + b)) ** b
    half = width / 2 * t ** a * (1 - t) ** b / peak
    inside = (along >= 0) & (along <= length) & (np.abs(across) <= half)
    return inside, t


def lens(cx, cy, angle, length, width, point=1.0):
    """An ellipse, or with point > 1 a lens pointed at both ends."""
    along, across = axes(cx, cy, angle)
    u = np.clip(np.abs(along) / (length / 2), 0, 1)
    half = width / 2 * (1 - u ** 2) ** (0.5 * point)
    inside = (np.abs(along) <= length / 2) & (np.abs(across) <= half)
    return inside, (along / length + 0.5), across / (width / 2)


def soft(inside):
    m = Image.fromarray((inside * 255).astype(np.uint8))
    return np.asarray(m.filter(ImageFilter.GaussianBlur(1.2)), np.float32) / 255


def rim(cover, px):
    m = Image.fromarray((cover * 255).astype(np.uint8))
    shrunk = np.asarray(m.filter(ImageFilter.GaussianBlur(px)), np.float32) / 255
    return np.clip(cover - np.clip((shrunk - 0.5) * 4, 0, 1), 0, 1)


picture = np.zeros((S, S, 4), np.float32)


def over(colour, alpha):
    """Composites an RGB image with per-pixel alpha onto the picture."""
    global picture
    a = alpha[..., None]
    out_a = a + picture[..., 3:] * (1 - a)
    rgb = (colour * a + picture[..., :3] * picture[..., 3:] * (1 - a)) / np.maximum(out_a, 1e-6)
    picture = np.concatenate([rgb, out_a], axis=2)


def wing(inside, t, dark, light, edge, curve=1.0, glass=0.86):
    cover = soft(inside)
    t = np.clip(t, 0, 1)
    k = (t ** curve)[..., None]
    colour = np.array(dark, np.float32) * (1 - k) + np.array(light, np.float32) * k
    # A pale sheen toward the outer end, as on glass.
    sheen = np.clip((t - 0.55) / 0.45, 0, 1)[..., None] * 0.22
    colour = colour * (1 - sheen) + 255 * sheen
    line = rim(cover, 7)[..., None]
    colour = colour * (1 - line) + np.array(edge, np.float32) * line
    over(colour, cover * np.maximum(glass, line[..., 0]))


# Lower wings first, so the upper wings and body overlap them.
# Each wing starts broad behind the body and narrows to a rounded outer tip.
inside, t = teardrop(0.50, 0.56, 48, 0.44, 0.36, 0.35, 0.68)            # yellow, lower right
wing(inside, t, (236, 150, 20), (252, 236, 84), (206, 140, 24), 0.7)
inside, t = teardrop(0.47, 0.56, 110, 0.42, 0.27, 0.35, 0.68)           # green, lower left
wing(inside, 1 - t, (34, 128, 34), (206, 240, 130), (30, 110, 30), 1.0)
inside, t = teardrop(0.46, 0.66, -50, 0.66, 0.50, 0.35, 0.68)           # orange, upper right
wing(inside, t, (200, 48, 10), (250, 196, 150), (140, 50, 22), 1.6)
inside, t = teardrop(0.52, 0.62, 222, 0.68, 0.27, 0.4, 0.62)            # blue, upper left
wing(inside, t, (26, 66, 168), (132, 186, 238), (22, 54, 134), 1.2)

# The body: a slanted, glossy blue lens with a light stripe down one side.
inside, along, across = lens(0.495, 0.56, 70, 0.42, 0.085, point=1.6)
cover = soft(inside)
shade = np.clip(across, -1, 1)[..., None]
body = np.array((30, 44, 150), np.float32) * (1 - np.clip(shade, 0, 1) * 0.5)
stripe = np.exp(-((across - 0.45) / 0.18) ** 2)[..., None] * 0.75
body = body * (1 - stripe) + 255 * stripe
line = rim(cover, 3)[..., None]
body = body * (1 - line) + np.array((20, 30, 110), np.float32) * line
over(body, cover)

rgba = np.dstack([picture[..., :3], picture[..., 3:] * 255])
image = Image.fromarray(np.clip(np.nan_to_num(rgba), 0, 255).astype(np.uint8), 'RGBA')
box = image.getbbox()
image = image.crop(box)
side = max(image.size) + 24
square = Image.new('RGBA', (side, side), (0, 0, 0, 0))
square.paste(image, ((side - image.size[0]) // 2, (side - image.size[1]) // 2))
square.resize((512, 512), Image.LANCZOS).save(sys.argv[1])
