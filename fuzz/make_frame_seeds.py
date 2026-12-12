# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the seeds of the frame fuzz target (fuzz/frame_fuzz.cpp) to fuzz/corpus/frame/:
<codec byte><output size, 2 bytes little endian><frame>. Zstandard frames come from Python's
compression.zstd (3.14+), raw LZMA2 streams from lzma (FORMAT_RAW), as SeedArc stores them.
Run once; the seeds are kept in Git and do not need to be byte-identical when rewritten."""
import hashlib
import lzma
import sys
from pathlib import Path

from compression import zstd

HERE = Path(__file__).resolve().parent / 'corpus' / 'frame'


def text(n):
    words = [b'seed', b'archive', b'frame', b'recipe', b'golden']
    out = bytearray()
    i = 0
    while len(out) < n:
        h = hashlib.sha256(str(i).encode()).digest()
        out += b' '.join(words[b % 5] for b in h[:7]) + b'\n'
        i += 1
    return bytes(out[:n])


def noise(n):
    out = bytearray()
    i = 0
    while len(out) < n:
        out += hashlib.sha256(b'noise' + str(i).encode()).digest()
        i += 1
    return bytes(out[:n])


def seed(name, codec, raw, frame):
    assert len(raw) < 1 << 16
    (HERE / name).write_bytes(bytes([codec]) + len(raw).to_bytes(2, 'little') + frame)


def main():
    samples = {'text': text(20_000), 'noise': noise(3_000), 'empty': b'', 'one': b'x'}
    for label, raw in samples.items():
        seed(f'zstd-{label}', 0, raw, zstd.compress(raw, level=3))
        seed(f'lzma2-{label}', 1, raw, lzma.compress(
            raw, format=lzma.FORMAT_RAW, filters=[{'id': lzma.FILTER_LZMA2, 'preset': 6}]))
    seed('unknown-codec', 7, samples['text'][:100], zstd.compress(samples['text'][:100]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
