# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-054: where do two raw LZMA2 streams of the same input first differ?

  python3 -I lzma2_chunks.py A.lzma2 B.lzma2

Walks the LZMA2 chunk headers of both streams (control byte, unpacked size, packed size, props)
and reports the first chunk whose header or payload differs, with its offset in the unpacked
data, and how many chunks differ in total. Read-only, bounded by the file sizes.
"""
import sys


def chunks(data):
    pos, unpacked = 0, 0
    while pos < len(data):
        control = data[pos]
        if control == 0x00:
            yield ('end', pos, unpacked, 1, 0)
            return
        if control in (0x01, 0x02):
            size = (data[pos + 1] << 8 | data[pos + 2]) + 1
            yield ('stored', pos, unpacked, 3 + size, size)
            pos += 3 + size
            unpacked += size
            continue
        if control < 0x80:
            raise ValueError(f'invalid control byte {control:#x} at {pos}')
        size = ((control & 0x1F) << 16 | data[pos + 1] << 8 | data[pos + 2]) + 1
        packed = (data[pos + 3] << 8 | data[pos + 4]) + 1
        header = 6 if (control >> 5) & 3 >= 2 else 5
        yield ('lzma', pos, unpacked, header + packed, size)
        pos += header + packed
        unpacked += size
    raise ValueError('stream ends without the end marker')


def main(a_path, b_path):
    a, b = open(a_path, 'rb').read(), open(b_path, 'rb').read()
    ca, cb = list(chunks(a)), list(chunks(b))
    first, differ = None, 0
    for i, (x, y) in enumerate(zip(ca, cb)):
        same = x[2] == y[2] and x[4] == y[4] and a[x[1]:x[1] + x[3]] == b[y[1]:y[1] + y[3]]
        if not same:
            differ += 1
            if first is None:
                first = (i, x, y)
    print(f'chunks: {len(ca)} / {len(cb)}; differing (by index): {differ}')
    if first:
        i, x, y = first
        print(f'first difference: chunk {i}, unpacked offset {x[2]} / {y[2]} '
              f'({x[2] / 2**20:.2f} MiB), kinds {x[0]} / {y[0]}, unpacked sizes {x[4]} / {y[4]}')
    else:
        print('identical chunk sequence')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
