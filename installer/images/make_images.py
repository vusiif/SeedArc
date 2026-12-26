# SPDX-License-Identifier: GPL-3.0-or-later
# Draws the pictures of the installer's wizard into this folder: the app's icon (its shape is that
# of AppIconEngine, gui/src/theme_icons.cpp) and the panel at the left of the first and last page,
# in a light and a dark version. Needs Pillow and the font Segoe UI Semibold:
#     python installer/images/make_images.py
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).parent
OVER = 4  # drawn larger, then scaled down

BOX = [(3.6, 5.2), (12.4, 5.2), (12.4, 12.2), (3.6, 12.2), (3.6, 5.2)]
LID = [(3.6, 5.2), (4.7, 3.5), (11.3, 3.5), (12.4, 5.2)]
SEED = [(8.0, 6.8), (10.1, 8.7), (8.0, 10.6), (5.9, 8.7), (8.0, 6.8)]


def rgb(text):
    return tuple(int(text[i : i + 2], 16) for i in (1, 3, 5))


def gradient(size, top, bottom):
    column = Image.new("RGB", (1, size[1]))
    for y in range(size[1]):
        t = y / max(1, size[1] - 1)
        column.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)))
    return column.resize(size)


def stroke(draw, points, origin, scale, width, fill):
    points = [(origin[0] + x * scale, origin[1] + y * scale) for x, y in points]
    draw.line(points, fill=fill, width=round(width * scale))
    r = width * scale / 2
    for x, y in points:  # round ends and corners
        draw.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def glyph(draw, origin, scale, fill):
    for path in (BOX, LID, SEED):
        stroke(draw, path, origin, scale, 1.35, fill)


def icon(side):
    big = side * OVER
    s = big / 16
    mask = Image.new("L", (big, big))
    ImageDraw.Draw(mask).rounded_rectangle((s, s, 15 * s, 15 * s), 3.4 * s, fill=255)
    image = gradient((big, big), rgb("#2563eb"), rgb("#1644c0")).convert("RGBA")
    image.putalpha(mask)
    glyph(ImageDraw.Draw(image), (0, 0), s, "white")
    return image.resize((side, side), Image.LANCZOS)


def panel(size, top, bottom, ink):
    w, h = size[0] * OVER, size[1] * OVER
    image = gradient((w, h), rgb(top), rgb(bottom)).convert("RGBA")
    # Seeds, faint, growing out of the lower corner.
    for step, alpha in ((0.34, 30), (0.62, 22), (0.92, 15), (1.24, 10)):
        layer = Image.new("RGBA", (w, h))
        cx, cy, r = w * 0.86, h * 0.86, w * step
        points = [(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy), (cx, cy - r)]
        stroke(ImageDraw.Draw(layer), points, (0, 0), 1, w * 0.045, rgb(ink) + (alpha,))
        image = Image.alpha_composite(image, layer)
    draw = ImageDraw.Draw(image)
    scale = w * 0.42 / 8.8  # the box is 8.8 wide
    glyph(draw, (w / 2 - 8 * scale, h * 0.24 - 7.85 * scale), scale, ink)
    font = ImageFont.truetype("seguisb.ttf", round(w * 0.135))
    draw.text((w / 2, h * 0.44), "SeedArc", font=font, fill=ink, anchor="mm")
    return image.convert("RGB").resize(size, Image.LANCZOS)


# Setup takes the one nearest to what the display's scaling needs.
for name, width, height in (("100", 202, 386), ("150", 336, 643), ("250", 534, 1022)):
    panel((width, height), "#2563eb", "#1644c0", "#ffffff").save(HERE / f"panel-{name}.png")
    panel((width, height), "#28345c", "#181c25", "#e8ecf4").save(HERE / f"panel-dark-{name}.png")
for name, side in (("100", 58), ("150", 97), ("250", 159)):
    icon(side).save(HERE / f"icon-{name}.png")
