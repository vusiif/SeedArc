# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-054: a deterministic, compressible test input that every machine can regenerate.

  python3 -I gen_input.py SIZE_MIB OUT [runs]

With `runs`, every 512 KiB also gets a run of one byte value (0x00, 0xFF or a space) 1-16 KiB
long, like the padding in executables: the case where the single-threaded BT4 match finder stops
at a full-length short-hash match and the multi-threaded one does not (see record.md).

splitmix64 drives everything (no `random` module, whose algorithms may change between Python
versions): a 4096-word vocabulary picked with a skewed distribution, lines of words and numbers,
and every 256 KiB a copy of an earlier stretch (up to 64 MiB back) with a few changed bytes, so the
match finder sees both short and long-distance matches. Prints the SHA-256; it must be the same
everywhere for a cross-machine comparison to mean anything.
"""
import hashlib
import sys

MASK = (1 << 64) - 1


class SplitMix64:
    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def below(self, n):
        return self.next() % n


def main(size_mib, out, runs=False):
    rng = SplitMix64(0x5EEDA7C_DE7_054)
    next_run = 512 << 10
    letters = b'abcdefghijklmnopqrstuvwxyz'
    words = [bytes(letters[rng.below(26)] for _ in range(2 + rng.below(9))) for _ in range(4096)]
    target = size_mib << 20
    data = bytearray()
    next_copy = 256 << 10
    while len(data) < target:
        if runs and len(data) >= next_run:
            data += bytes((b'\x00\xff '[rng.below(3)],)) * (1024 + rng.below(15 << 10))
            next_run += 512 << 10
            continue
        if len(data) >= next_copy:
            back = 1 + rng.below(min(len(data), 64 << 20))
            length = 4096 + rng.below(60 << 10)
            start = len(data) - back
            piece = bytearray(data[start:start + length])
            for _ in range(1 + rng.below(8)):
                if piece:
                    piece[rng.below(len(piece))] = letters[rng.below(26)]
            data += piece
            next_copy += 256 << 10
            continue
        line = []
        for _ in range(4 + rng.below(12)):
            r = rng.below(1 << 20)
            w = words[(r * r) >> 28]  # skewed towards the first words
            line.append(w if rng.below(10) else str(rng.below(100000)).encode())
        data += b' '.join(line) + b'\n'
    del data[target:]
    with open(out, 'wb') as f:
        f.write(data)
    print(hashlib.sha256(data).hexdigest())


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or (len(sys.argv) == 4 and sys.argv[3] != 'runs'):
        raise SystemExit('usage: gen_input.py SIZE_MIB OUT [runs]')
    main(int(sys.argv[1]), sys.argv[2], len(sys.argv) == 4)
