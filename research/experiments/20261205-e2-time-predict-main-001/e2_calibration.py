# SPDX-License-Identifier: GPL-3.0-or-later
"""E2 calibration trees (20261205-e2-time-predict-main-001): three deterministic trees, the same
bytes on every machine, no user data.

    e2_calibration.py OUT_DIR

  C1 few-large: 8 files of 40 MiB (larger than the 32 MiB frame of most tiers, so they split)
  C2 many-small: 30 000 files of 1-16 KiB
  C3 mixed:      250 files, sizes log-uniform from 4 KiB to 8 MiB

Every file starts with its own name (so no two files are equal and dedup never applies) and then
holds three kinds of content in fixed shares: half text-like lines, a quarter pseudo-random bytes,
a quarter a repeated 4 KiB block with a counter stamped into each copy. All randomness comes from
SHAKE-256 of fixed labels. Prints one JSON line per tree: files, bytes, sha256 of the listing.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import sys

MiB = 1 << 20


def stream(label, n):
    """n pseudo-random bytes for `label` (SHAKE-256, in 1 MiB pieces)."""
    out = bytearray()
    i = 0
    while len(out) < n:
        out += hashlib.shake_256(f'{label}:{i}'.encode()).digest(min(MiB, n - len(out)))
        i += 1
    return bytes(out)


def text_pool():
    words = [w.encode() for w in (
        'seed archive frame recipe tier dedup window group trailer header record offset size '
        'checksum stream block level match literal entropy model context token value index path '
        'directory file time count limit budget worker thread memory encode decode verify').split()]
    pick = stream('e2-text-pool', 2 * MiB)
    out = bytearray()
    i = 0
    line = 0
    while len(out) < 8 * MiB:
        n = 4 + pick[i % len(pick)] % 9
        parts = [words[pick[(i + k) % len(pick)] % len(words)] for k in range(n)]
        out += b'%07d ' % line + b' '.join(parts) + b' %d\n' % (pick[(i + n) % len(pick)] * 2654435761 % 1000003)
        i += n + 1
        line += 1
    return bytes(out)


POOL = text_pool()


def content(name, size):
    head = (name + '\n').encode()
    if size <= len(head):
        return head[:size]
    body = size - len(head)
    text_n, rand_n = body // 2, body // 4
    rep_n = body - text_n - rand_n
    r = hashlib.shake_256(('e2-offset:' + name).encode()).digest(8)
    start = int.from_bytes(r, 'little') % (len(POOL) - 1)
    text = bytearray()
    at = start
    while len(text) < text_n:
        piece = POOL[at:at + text_n - len(text)]
        text += piece
        at = 0 if at + len(piece) >= len(POOL) else at + len(piece)
    rand = stream('e2-rand:' + name, rand_n)
    unit = stream('e2-unit:' + name, 4096)
    rep = bytearray()
    k = 0
    while len(rep) < rep_n:
        rep += k.to_bytes(8, 'little') + unit[8:]
        k += 1
    return head + bytes(text) + rand + bytes(rep[:rep_n])


def sizes(tree):
    if tree == 'C1':
        return [40 * MiB] * 8
    if tree == 'C2':
        r = stream('e2-c2-sizes', 30000 * 2)
        return [1024 + int.from_bytes(r[2 * i:2 * i + 2], 'little') % (15 * 1024 + 1) for i in range(30000)]
    r = stream('e2-c3-sizes', 250 * 4)
    lo, hi = math.log(4096), math.log(8 * MiB)
    return [int(math.exp(lo + (hi - lo) * int.from_bytes(r[4 * i:4 * i + 4], 'little') / 2**32)) for i in range(250)]


def build(root, tree):
    listing = hashlib.sha256()
    total = 0
    sz = sizes(tree)
    for i, n in enumerate(sz):
        rel = f'{tree}/d{i // 1000:02d}/f{i:05d}.dat' if tree == 'C2' else f'{tree}/f{i:04d}.dat'
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        data = content(rel, n)
        with open(path, 'xb') as f:
            f.write(data)
        listing.update(f'{rel}\t{n}\t{hashlib.sha256(data).hexdigest()}\n'.encode())
        total += n
    return dict(tree=tree, files=len(sz), bytes=total, listing_sha256=listing.hexdigest())


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=False)
    for tree in ('C1', 'C2', 'C3'):
        print(json.dumps(build(out, tree)), flush=True)


if __name__ == '__main__':
    main()
