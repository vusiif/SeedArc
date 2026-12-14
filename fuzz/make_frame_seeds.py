# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the seeds of the frame fuzz target (fuzz/frame_fuzz.cpp) to fuzz/corpus/frame/:
<codec byte><output size, 2 bytes little endian><frame>. Zstandard frames come from Python's
compression.zstd (3.14+), raw LZMA2 streams from lzma (FORMAT_RAW), as SeedArc stores them.
Several-block frames (review 2026-12-14 R29): Zstandard frames flushed block by block
(compressed, raw and RLE blocks, content size pledged), and LZMA2 streams of several chunks, joined
from independent raw streams (each starts with a dictionary reset) and hand-made uncompressed
chunks. Run once; the seeds are kept in Git and do not need to be byte-identical when rewritten."""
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


def zstd_blocks(pieces):
    """One Zstandard frame, a block flushed after each piece."""
    raw = b''.join(pieces)
    c = zstd.ZstdCompressor(level=3)
    c.set_pledged_input_size(len(raw))
    frame = b''.join(c.compress(p, mode=zstd.ZstdCompressor.FLUSH_BLOCK) for p in pieces)
    return raw, frame + c.flush(mode=zstd.ZstdCompressor.FLUSH_FRAME)


def lzma2_chunks(raw):
    """The raw LZMA2 stream without its end marker."""
    stream = lzma.compress(raw, format=lzma.FORMAT_RAW,
                           filters=[{'id': lzma.FILTER_LZMA2, 'preset': 6}])
    assert stream[-1] == 0
    return stream[:-1]


def stored_chunk(raw, dictionary_reset):
    """An uncompressed LZMA2 chunk (control 1 resets the dictionary, 2 does not)."""
    assert 0 < len(raw) <= 1 << 16
    return bytes([1 if dictionary_reset else 2]) + (len(raw) - 1).to_bytes(2, 'big') + raw


def several_blocks(samples):
    rle = b'a' * 3000
    raw, frame = zstd_blocks([samples['text'][:4000], samples['noise'][:2000], rle,
                              samples['text'][4000:9000]])
    seed('zstd-blocks-mixed', 0, raw, frame)
    raw, frame = zstd_blocks([samples['text'][i:i + 700] for i in range(0, 7000, 700)])
    seed('zstd-blocks-ten', 0, raw, frame)
    raw, frame = zstd_blocks([b'x', b'', b'y' * 200])
    seed('zstd-blocks-tiny', 0, raw, frame)

    a, b, n = samples['text'][:6000], samples['text'][6000:12000], samples['noise'][:1500]
    seed('lzma2-chunks-joined', 1, a + b, lzma2_chunks(a) + lzma2_chunks(b) + b'\0')
    seed('lzma2-chunks-stored', 1, a + n + b,
         lzma2_chunks(a) + stored_chunk(n, False) + lzma2_chunks(b) + b'\0')
    seed('lzma2-chunks-stored-first', 1, n + a,
         stored_chunk(n, True) + lzma2_chunks(a) + b'\0')
    big = noise(58_000)  # incompressible: liblzma stores it as uncompressed chunks
    seed('lzma2-chunks-big', 1, big + a[:5000],
         lzma2_chunks(big) + lzma2_chunks(a[:5000]) + b'\0')


def main():
    samples = {'text': text(20_000), 'noise': noise(3_000), 'empty': b'', 'one': b'x'}
    for label, raw in samples.items():
        seed(f'zstd-{label}', 0, raw, zstd.compress(raw, level=3))
        seed(f'lzma2-{label}', 1, raw, lzma.compress(
            raw, format=lzma.FORMAT_RAW, filters=[{'id': lzma.FILTER_LZMA2, 'preset': 6}]))
    several_blocks(samples)
    seed('unknown-codec', 7, samples['text'][:100], zstd.compress(samples['text'][:100]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
