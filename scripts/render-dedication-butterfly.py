# SPDX-License-Identifier: MIT
"""Renders the dedication butterfly (butterfly.svg) to butterfly.png.

The SVG is the source; the PNG is what the clients bundle. Rendering uses a
headless Chrome or Edge, so the glass gradients and soft shadow come out as
the browser draws them.

Usage: python scripts/render-dedication-butterfly.py [SIZE]
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[1]
ART = ROOT / "v2.5-beta-1-modern" / "assets" / "remastered" / "ui" / "illustrations"
BROWSERS = [
    shutil.which("chrome"), shutil.which("msedge"), shutil.which("chromium"),
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    shutil.which("google-chrome"), shutil.which("chromium-browser"),
]


def render(svg, out, size):
    browsers = [b for b in BROWSERS if b and os.path.exists(b)]
    if not browsers:
        sys.exit("render-dedication-butterfly: needs Chrome, Edge or Chromium")
    with tempfile.TemporaryDirectory() as tmp:
        shot = pathlib.Path(tmp) / "shot.png"
        for browser in browsers:
            subprocess.run([browser, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                            "--default-background-color=00000000",
                            "--user-data-dir=" + str(pathlib.Path(tmp) / "profile"),
                            "--window-size=1760,1680", "--screenshot=" + str(shot), svg.as_uri()],
                           capture_output=True, timeout=120)
            if shot.exists():
                break
        else:
            sys.exit("render-dedication-butterfly: the browser did not produce a picture")
        image = Image.open(shot).convert("RGBA")
        image.load()
    image = image.crop(image.getbbox())
    side = int(max(image.size) * 1.02)
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    square.paste(image, ((side - image.width) // 2, (side - image.height) // 2))
    square.resize((size, size), Image.Resampling.LANCZOS).save(out)


if __name__ == "__main__":
    render(ART / "butterfly.svg", ART / "butterfly.png", int(sys.argv[1]) if len(sys.argv) > 1 else 512)
