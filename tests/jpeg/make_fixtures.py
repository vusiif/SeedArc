#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the synthetic JPEG files of tests/jpeg/fixtures (ADR-0038). Needs Pillow.

Usage: python make_fixtures.py [output directory]

The pictures are computed here, nothing is taken from a real photo. The bytes depend on the libjpeg
Pillow was built with, so the files are committed and the script is only their record.
"""
import io
import math
import random
import sys
from pathlib import Path

import PIL
from PIL import Image

HERE = Path(__file__).resolve().parent


def picture(width: int, height: int, bands: int = 3) -> Image.Image:
    rng = random.Random(width * 65537 + height * 257 + bands)
    data = bytearray()
    for y in range(height):
        for x in range(width):
            for b in range(bands):
                v = 128 + 60 * math.sin(x / (7 + b)) + 50 * math.cos(y / (11 - b)) + rng.gauss(0, 9)
                if (x // 24 + y // 16) % 5 == b:
                    v += 45
                data.append(max(0, min(255, int(v))))
    return Image.frombytes({1: "L", 3: "RGB", 4: "CMYK"}[bands], (width, height), bytes(data))


def jpeg(image: Image.Image, **options) -> bytes:
    out = io.BytesIO()
    image.save(out, "JPEG", **{"quality": 88, **options})
    return out.getvalue()


def segment(marker: int, body: bytes) -> bytes:
    return bytes([0xFF, marker]) + (len(body) + 2).to_bytes(2, "big") + body


def main() -> int:
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "fixtures"
    out.mkdir(parents=True, exist_ok=True)
    rgb = picture(200, 152)
    base = jpeg(rgb, subsampling="4:2:0")
    text = " ".join(f"entry {i} of the block of text" for i in range(1800)).encode()
    files = {
        "baseline-420.jpg": base,
        "baseline-444.jpg": jpeg(rgb, subsampling="4:4:4"),
        "baseline-422.jpg": jpeg(rgb, subsampling="4:2:2", optimize=True),
        "progressive.jpg": jpeg(rgb, progressive=True),
        "gray.jpg": jpeg(picture(200, 152, 1)),
        "cmyk.jpg": jpeg(picture(120, 88, 4)),
        "restart.jpg": jpeg(rgb, restart_marker_blocks=3),
        "tail.jpg": base + bytes(range(256)) * 4,
        "metadata.jpg": base[:2] + segment(0xE1, text[:60000]) + segment(0xFE, text[1000:9000])
        + base[2:],
        "tiny.jpg": jpeg(picture(1, 1)),
        "large-block-count.jpg": jpeg(Image.new("RGB", (1200, 900), (90, 120, 40))),
        # What the library does not read: cut short, and arithmetic coding by its marker.
        "cut.jpg": base[: len(base) * 2 // 3],
        "arithmetic.jpg": base.replace(b"\xff\xc0", b"\xff\xc9", 1),
    }
    for name, data in files.items():
        (out / name).write_bytes(data)
        print(f"{len(data):7d} {name}")
    print("Pillow", PIL.__version__)
    return 0


if __name__ == "__main__":
    sys.exit(main())
