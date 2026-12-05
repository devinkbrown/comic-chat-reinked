# SPDX-License-Identifier: MIT
# Draws the butterfly beside the Comic Chat: Reinked dedication (original art).
# Usage: python scripts/draw-dedication-butterfly.py v2.5-beta-1-modern/assets/remastered/ui/illustrations/butterfly.png
import math, sys
from PIL import Image, ImageDraw, ImageFilter, ImageChops
S = 2048
def ellipse_mask(cx, cy, rx, ry, angle):
    m = Image.new('L', (S, S), 0)
    pts = []
    a = math.radians(angle)
    for i in range(720):
        t = 2*math.pi*i/720
        # slightly teardrop: fatten the outer end
        k = 1 + 0.18*math.cos(t)
        x, y = rx*math.cos(t)*1.0, ry*math.sin(t)*k
        pts.append((cx + x*math.cos(a) - y*math.sin(a), cy + x*math.sin(a) + y*math.cos(a)))
    ImageDraw.Draw(m).polygon(pts, fill=255)
    return m
def grow(m, px):
    # Fast dilation (px > 0) or erosion (px < 0) by blurring and thresholding.
    b = m.filter(ImageFilter.GaussianBlur(abs(px)/2))
    return b.point(lambda v: 255 if (v > 8 if px > 0 else v > 247) else 0)
def gradient(c0, c1, cx, cy, r):
    g = Image.new('RGB', (S, S))
    px = g.load()
    small = 256
    sm = Image.new('RGB', (small, small))
    sp = sm.load()
    for y in range(small):
        for x in range(small):
            d = min(1, math.hypot(x*S/small-cx, y*S/small-cy)/r)
            sp[x, y] = tuple(int(c0[i] + (c1[i]-c0[i])*d) for i in range(3))
    return sm.resize((S, S), Image.BICUBIC)
out = Image.new('RGBA', (S, S), (0, 0, 0, 0))
ink = (24, 20, 28)
wings = [  # cx, cy, rx, ry, angle, inner colour, outer colour
    (0.28, 0.35, 0.26, 0.17, 32, (255, 214, 92), (236, 92, 40)),
    (0.33, 0.69, 0.18, 0.13, -38, (120, 214, 255), (64, 92, 220)),
]
total = Image.new('L', (S, S), 0)
for side in (1, -1):
    for cx, cy, rx, ry, ang, c0, c1 in wings:
        x = cx*S if side == 1 else S - cx*S
        a = ang if side == 1 else 180 - ang
        m = ellipse_mask(x, cy*S, rx*S, ry*S, a)
        total = ImageChops.lighter(total, m)
        outline = grow(m, 28)
        out.paste(ink + (255,), (0, 0), outline)
        fill = gradient(c0, c1, S/2, cy*S, rx*S*1.9)
        out.paste(fill, (0, 0), m)
        # inner ink contour
        inner = grow(m, -60)
        ring = ImageChops.subtract(inner, grow(inner, -9))
        out.paste(ink + (255,), (0, 0), ring)
        # white spots near the wing tip
        d = ImageDraw.Draw(out)
        dx, dy = x - S/2, cy*S - S*0.5
        n = math.hypot(dx, dy)
        dx, dy = dx/n, dy/n
        for f, r, off in ((0.55, 0.05, 0), (0.15, 0.03, 1)):
            px, py = x + dx*rx*S*f - off*dy*side*rx*S*0.35, cy*S + dy*rx*S*f + off*dx*side*rx*S*0.35
            r *= S
            d.ellipse((px-r-12, py-r-12, px+r+12, py+r+12), fill=ink)
            d.ellipse((px-r, py-r, px+r, py+r), fill=(255, 255, 250))
d = ImageDraw.Draw(out)
# body
d.rounded_rectangle((S/2-70, S*0.24, S/2+70, S*0.80), radius=70, fill=ink)
d.ellipse((S/2-105, S*0.15, S/2+105, S*0.27), fill=ink)
d.ellipse((S/2-30, S*0.18, S/2+10, S*0.21), fill=(255, 255, 255))
# antennae with curled tips
for side in (1, -1):
    pts = []
    for i in range(60):
        t = i/59
        pts.append((S/2 + side*(40 + t*330), S*0.17 - t*S*0.13 + (t**2)*S*0.03))
    d.line(pts, fill=ink, width=30, joint='curve')
    ex, ey = pts[-1]
    d.ellipse((ex-48, ey-48, ex+48, ey+48), fill=ink)
# trim, scale and save
bbox = out.getbbox()
out = out.crop(bbox)
side = max(out.size)
sq = Image.new('RGBA', (side, side), (0, 0, 0, 0))
sq.paste(out, ((side-out.size[0])//2, (side-out.size[1])//2))
sq.resize((512, 512), Image.LANCZOS).save(sys.argv[1])
