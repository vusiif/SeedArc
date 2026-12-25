# SPDX-License-Identifier: GPL-3.0-or-later
"""Recovery data behind every frame against recovery data behind all frames, both inside the archive.

    python recovery_place.py > place.txt

Same code and share of parity as recovery_layout.py, whose rules it uses. Only the layout is modelled.
"""
import contextlib
import io
import math
import numpy as np

with contextlib.redirect_stdout(io.StringIO()):
    import recovery_layout
    from recovery_layout import GIB, KIB, MIB, HASH, by_percent, hits, rows_for


def block_size(n):  # smaller blocks than in the first model: one bad sector takes less with it
    b = 4096 if n < 16 * MIB else 16384
    while n / b > 1 << 20:
        b *= 2
    return b


recovery_layout.block_size = block_size

rng = np.random.default_rng(20261225)


def section(n, percent):
    b, rows, k, m = by_percent(n, percent)
    return b, rows, k, max(2, m)


def build(sizes, percent):
    """Per 4 KiB sector of the archive: which column of which section it is in; and the m of each."""
    column, most, base = [], [], 0
    for n in sizes:
        b, rows, k, m = section(n, percent)
        s = b // 4096
        blocks = math.ceil(n / b)
        ids = np.concatenate([np.arange(blocks), k * rows + np.arange(m * rows)])
        column.append(np.repeat(base + np.arange(len(ids)) % rows, s))
        most += [m] * rows
        base += rows
        spans.append((s, len(ids)))
    return np.concatenate(column), np.array(most)


def survives(column, block, most, sectors):
    hit = np.unique(block[sectors])  # damaged blocks
    return bool((np.bincount(column_of[hit], minlength=len(most)) <= most).all())


print("frames percent place total_percent worst_run_percent bad100 bad300 bad1000 lose1of10 lose1of20")
for frames in (1, 4, 16, 64):
    for percent in (5, 11, 25):
        for place in ("between", "after"):
            spans = []
            # The index, behind the last frame, shares its section.
            sizes = ([GIB // frames] * (frames - 1) + [GIB // frames + 256 * KIB]
                     if place == "between" else [GIB + 256 * KIB])
            column, most = build(sizes, percent)
            parts, base = [], 0
            for s, count in spans:
                parts.append(base + np.repeat(np.arange(count), s))
                base += count
            block = np.concatenate(parts)
            column_of = np.zeros(base, int)
            column_of[block] = column
            total = len(block)
            ends = np.cumsum([s * count for s, count in spans])
            starts = np.unique(np.concatenate([np.linspace(0, total - 1, 97).astype(int),
                                               np.arange(33), ends[:-1], ends[:-1] - 1]))

            def run_ok(length):
                return all(survives(column_of, block, most, np.arange(a, min(a + length, total)))
                           for a in starts)
            low, high = 0, total
            while high - low > max(1, total // 50000):
                middle = (low + high) // 2
                low, high = (middle, high) if run_ok(middle) else (low, middle)
            row = [f"{low / total * 100:.3f}"]
            for bad in (100, 300, 1000):
                good = sum(survives(column_of, block, most, rng.integers(0, total, bad))
                           for _ in range(200))
                row.append(f"{good / 2:.0f}%")
            for volumes in (10, 20):
                size = math.ceil(total / volumes)
                good = sum(survives(column_of, block, most, np.arange(a, min(a + size, total)))
                           for a in range(0, total, size))
                row.append(f"{good}/{volumes}")
            print(frames, percent, place, f"{total * 4096 / GIB * 100 - 100:.1f}", *row, flush=True)

print("== any n volumes of an archive with its recovery data inside\n"
      "MiB volumes lost k m copies recovery_percent sets_tried check")


def by_volumes(n, piece, count):
    b = block_size(n)
    blocks = math.ceil(n / b)
    for most in range(255, 0, -1):
        rows = rows_for(blocks, most)
        k = math.ceil(blocks / rows)
        # One volume can hold the end of the data and the start of the parity: one more.
        m = min(count * hits(piece, b, rows) + 1, k)
        if k + m <= 256:
            return b, rows, k, m


for n in (3 * MIB + 12345, 200 * MIB + 777, GIB):
    for wanted in (4, 10, 40):
        for lost in (1, 2, 3):
            piece = n // wanted
            b, rows, k, m = by_volumes(n, piece, lost)
            blocks = math.ceil(n / b)
            table = 40 + HASH * (blocks + m * rows)
            # data | table | parity | table | parity ... | table: lost + 1 copies.
            place, at = [("d", 0, n, 0)], n
            parity = m * rows * b
            for i in range(lost + 1):
                place.append(("t", at, table, i))
                at += table
                if i < lost:
                    a, e = parity * i // lost // b * b, parity * (i + 1) // lost // b * b
                    place.append(("p", at, e - a, a))
                    at += e - a
            total = at + 44
            volumes = [(a, min(a + piece, total)) for a in range(0, total, piece)]
            ok, tried = True, 0
            for _ in range(400):
                gone = rng.choice(len(volumes), min(lost, len(volumes)), replace=False)
                tried += 1
                count, tables = np.zeros((k + m) * rows, bool), set()
                for g in gone:
                    lo, hi = volumes[g]
                    for kind, a, size, extra in place:
                        x, y = max(lo, a), min(hi, a + size)
                        if x >= y:
                            continue
                        if kind == "t":
                            tables.add(extra)
                        else:
                            shift = 0 if kind == "d" else k * rows * b + extra
                            count[(x - a + shift) // b:(y - 1 - a + shift) // b + 1] = True
                worst = count.reshape(k + m, rows).sum(axis=0).max()
                ok &= bool(worst <= m) and len(tables) <= lost
            print(n // MIB, len(volumes), lost, k, m, lost + 1, f"{(total - n) / n * 100:.1f}", tried,
                  "ok" if ok else "FAILS", flush=True)
print("== size: archive percent block rows k m real_percent")
for n in (20 * KIB, 200 * KIB, 2 * MIB, 63 * MIB, GIB, 100 * GIB):
    for percent in (3, 5, 10):
        b, rows, k, m = section(n, percent)
        print(n // KIB, percent, b, rows, k, m,
              f"{(m * rows * b + 2 * HASH * (math.ceil(n / b) + m * rows)) / n * 100:.2f}")
print("== scattered bad 4 KiB sectors in 1 GiB, recovery data behind all frames, 400 trials each\n"
      "percent worst_run bad300 bad1000 bad2000 bad5000")
for percent in (1, 3, 5, 10):
    b, rows, k, m = section(GIB, percent)
    out = []
    for bad in (300, 1000, 2000, 5000):
        good = 0
        for _ in range(400):
            hit = np.unique(rng.integers(0, (k + m) * rows * b // 4096, bad) * 4096 // b)
            good += np.bincount(hit % rows, minlength=rows).max() <= m
        out.append(f"{good / 4:.0f}%")
    print(percent, f"{(m * rows - 1) * b / GIB * 100:.1f}", *out)
