"""Deterministic synthetic file: 1 MiB blocks, about 40% random bytes, 60% text-like words.
usage: gen_mixed.py OUT SIZE_MIB SEED"""
import random
import sys

out, size_mib, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
rng = random.Random(seed)
words = [bytes(rng.choice(b'abcdefghijklmnopqrstuvwxyz') for _ in range(rng.randint(2, 10))) for _ in range(5000)]
MiB = 1 << 20
with open(out, 'wb') as fh:
    for _ in range(size_mib):
        if rng.random() < 0.4:
            fh.write(rng.randbytes(MiB))
        else:
            buf = bytearray()
            while len(buf) < MiB:
                buf += rng.choice(words) + (b'\n' if rng.random() < 0.1 else b' ')
            fh.write(bytes(buf[:MiB]))
