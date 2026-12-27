#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["resvg-py", "pillow"]
# ///
"""Draws the icon files of the desktop packages from host/views/icon/thuthi-browser.svg."""
import io
import pathlib

import resvg_py
from PIL import Image, ImageDraw

HERE = pathlib.Path(__file__).resolve().parent.parent / "host/views/icon"
SVG = (HERE / "thuthi-browser.svg").read_text()


def draw(size: int) -> Image.Image:
    data = bytes(resvg_py.svg_to_bytes(svg_string=SVG, width=size, height=size))
    return Image.open(io.BytesIO(data)).convert("RGBA")


draw(256).save(HERE / "thuthi-browser.png", optimize=True)
sizes = [16, 24, 32, 48, 64, 128, 256]
draw(256).save(HERE / "thuthi-browser.ico", sizes=[(s, s) for s in sizes], append_images=[draw(s) for s in sizes[:-1]])

# macOS: on a plate with the margins all icons there have.
plate = Image.new("RGBA", (4096, 4096))
ImageDraw.Draw(plate).rounded_rectangle((400, 400, 3696, 3696), 740, fill="white")
plate = plate.resize((1024, 1024), Image.LANCZOS)
plate.alpha_composite(draw(640), (192, 192))
plate.save(HERE / "thuthi-browser.icns")
