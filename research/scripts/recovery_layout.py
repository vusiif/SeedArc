# SPDX-License-Identifier: GPL-3.0-or-later
"""What the layout of ADR-0033 costs and repairs; no archive needed.

    python recovery_layout.py > layout.txt

A stream is cut into blocks; block i belongs to column i mod rows; every column of k data blocks gets
m parity blocks and survives the loss of any m of its k + m.
"""
import math
import numpy as np

HASH, KIB, MIB, GIB = 16, 1 << 10, 1 << 20, 1 << 30


def block_size(n):
    b = 4096
    while b < 65536 and n / (2 * b) >= 1024:
        b *= 2
    return b


def rows_for(blocks, most):
    return max(1, math.ceil(blocks / most))


def by_percent(n, percent):
    b = block_size(n)
    blocks = max(1, math.ceil(n / b))
    rows = rows_for(blocks, 256 * 100 // (100 + percent) - 1)
    k = math.ceil(blocks / rows)
    return b, rows, k, max(1, math.ceil(k * percent / 100))


def hits(piece, b, rows):  # most blocks of one column that `piece` bytes in a row can touch
    return math.ceil((piece // b + 2) / rows)


def by_volumes(n, piece, count):
    b = block_size(n)
    blocks = math.ceil(n / b)
    for most in range(255, 0, -1):
        rows = rows_for(blocks, most)
        k = math.ceil(blocks / rows)
        m = min(count * hits(piece, b, rows), k)
        if k + m <= 256:
            return b, rows, k, m
    raise ValueError


def size(b, rows, k, m, blocks):
    return m * rows * b + 2 * HASH * (blocks + m * rows)


print("== size and one run of damage\narchive percent block rows k m real_percent run_repaired_percent")
for n in (20 * KIB, 200 * KIB, 2 * MIB, 63 * MIB, GIB, 100 * GIB):
    for percent in (1, 3, 5, 10, 25, 100):
        b, rows, k, m = by_percent(n, percent)
        blocks = math.ceil(n / b)
        run = max(0, min((m * rows - 1) * b, n))
        print(f"{n // KIB}K {percent} {b} {rows} {k} {m} {size(b, rows, k, m, blocks) / n * 100:.2f} "
              f"{run / n * 100:.2f}")

print("== scattered bad 4 KiB sectors in 1 GiB: share of 400 trials repaired\npercent " +
      "parity_MiB bad=100 300 1000 3000 10000")
rng = np.random.default_rng(20261225)
for percent in (1, 3, 5, 10):
    b, rows, k, m = by_percent(GIB, percent)
    out = []
    for bad in (100, 300, 1000, 3000, 10000):
        good = 0
        for _ in range(400):
            hit = np.unique(rng.integers(0, (k + m) * rows * b // 4096, bad) * 4096 // b)
            good += np.bincount(hit % rows, minlength=rows).max() <= m
        out.append(f"{good / 400 * 100:.0f}%")
    print(percent, m * rows * b // MIB, *out)

print("== surviving the loss of whole volumes\nvolumes lost k m real_percent least_percent check")
for volumes in (3, 5, 10, 20, 50, 100, 300, 900):
    for lost in (1, 2, 5):
        if lost >= volumes:
            continue
        n = GIB
        piece = math.ceil(n / volumes)
        b, rows, k, m = by_volumes(n, piece, lost)
        blocks = math.ceil(n / b)
        parity = m * rows * b
        # Try it: losses of whole files, data volumes and recovery files (no longer than a volume).
        files = [(0, a, min(a + piece, n)) for a in range(0, n, piece)]
        files += [(1, a, min(a + piece, parity)) for a in range(0, parity, piece)]
        ok = True
        for _ in range(300):
            count = np.zeros(rows, int)
            for f in rng.choice(len(files), min(lost, len(files)), replace=False):
                _, a, e = files[f]
                np.add.at(count, np.arange(a // b, (e - 1) // b + 1) % rows, 1)
            ok &= bool(count.max() <= m)
        print(volumes, lost, k, m, f"{size(b, rows, k, m, blocks) / n * 100:.1f}",
              f"{lost / volumes * 100:.1f}", "ok" if ok else "FAILS")
