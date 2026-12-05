# SPDX-License-Identifier: GPL-3.0-or-later
"""research.core_identity since format version 1 (port plan P6, ADR-0014): a research-tool archive
(container v4 revision 5) and a SeedArc version-1 archive of the same recipe and tree must hold the
same GEN record body and the same frame bytes. Both share the outer shape

    header (32) | tag (8) | body length (4) | GEN body | CRC32C (4) | frames ... | trailer | footer (24)

with the trailer offset in the first 8 bytes of the footer, so the frames are the bytes between the
GEN record and the trailer. Only the header, the trailer and the footer differ.

    compare_frames.py RESEARCH_ARCHIVE CORE_ARCHIVE    prints one JSON line; exit 0 when equal
"""
import json
import struct
import sys

CHUNK = 1 << 20


def layout(path):
    with open(path, 'rb') as f:
        head = f.read(44)
        f.seek(0, 2)
        size = f.tell()
        f.seek(size - 24)
        trailer_offset = struct.unpack('<Q', f.read(8))[0]
        body = struct.unpack('<I', head[40:44])[0]
        f.seek(44)
        gen = f.read(body)
    data_start = 32 + 16 + body
    if not (len(head) == 44 and data_start <= trailer_offset <= size - 24 and len(gen) == body):
        raise SystemExit(f'{path}: not a solid archive layout')
    return data_start, trailer_offset, gen, head[:8]


def main():
    research, core = sys.argv[1], sys.argv[2]
    r_start, r_end, r_gen, r_magic = layout(research)
    c_start, c_end, c_gen, c_magic = layout(core)
    result = {'research_magic': r_magic.decode('latin-1'), 'core_magic': c_magic.decode('latin-1'),
              'frame_bytes': r_end - r_start, 'gen_equal': r_gen == c_gen,
              'frames_equal': False}
    if r_end - r_start == c_end - c_start and r_magic == b'SADXR004' and c_magic == b'SEEDARC1':
        with open(research, 'rb') as a, open(core, 'rb') as b:
            a.seek(r_start)
            b.seek(c_start)
            left = r_end - r_start
            equal = True
            while left and equal:
                n = min(CHUNK, left)
                equal = a.read(n) == b.read(n)
                left -= n
        result['frames_equal'] = equal
    print(json.dumps(result))
    return 0 if result['gen_equal'] and result['frames_equal'] else 1


if __name__ == '__main__':
    sys.exit(main())
