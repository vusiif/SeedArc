# SPDX-License-Identifier: GPL-3.0-or-later
"""Size of a tree packed non-solid, in small blocks and in large ones.

    python -X utf8 block_size.py <processes> <name>=<v1 archive>=<tree it was packed from> ...

The archive gives the files' order, the duplicates (kept once) and which files are stored without
compression; the tree gives the bytes. A block takes files while it stays within the limit. A file
larger than the limit has frames of its own, in pieces of 32 MiB as the medium tier cuts them, so
large files cost the same at every limit. Limit 0: every file by itself. A frame that does not get
smaller is counted as stored. No x86 filter. One JSON line per tree, codec and limit.
"""
import json
import lzma
import pathlib
import sys
from compression import zstd
from concurrent.futures import ProcessPoolExecutor

from v2_base_cost import read_index

PIECE = 32 << 20
LIMITS = (0, 256 << 10, 1 << 20, 4 << 20, 16 << 20, 32 << 20)
CODECS = ("zstd-3", "zstd-15", "lzma2-9e")
VOLUMES = 10


def packed(job):
    codec, parts = job
    data = b"".join(open(p, "rb").read()[a:b] for p, a, b in parts)
    if codec.startswith("zstd"):
        out = len(zstd.compress(data, level=int(codec.split("-")[1])))
    else:
        size = min(64 << 20, max(4096, 1 << (len(data) - 1).bit_length()))
        out = len(lzma.compress(data, lzma.FORMAT_RAW, filters=[
            {"id": lzma.FILTER_LZMA2, "preset": 9 | lzma.PRESET_EXTREME, "dict_size": size}]))
    return min(out, len(data))


def blocks(files, limit):
    """[(files in it, parts to read)]; files: (path, size)."""
    out, now, held = [], [], 0
    for path, size in files:
        if size > limit:
            for a in range(0, size, PIECE):
                b = min(size, a + PIECE)
                out.append(([(path, size, b - a)], [(path, a, b)]))
            continue
        if now and held + size > limit:
            out.append((now, [(p, 0, s) for p, s, _ in now]))
            now, held = [], 0
        held += size
        now.append((path, size, held))
    if now:
        out.append((now, [(p, 0, s) for p, s, _ in now]))
    return out


def main():
    with ProcessPoolExecutor(int(sys.argv[1])) as pool:
        for name, archive, root in (a.split("=", 2) for a in sys.argv[2:]):
            index, root = read_index(archive), pathlib.Path(root)
            seen, files, stored = set(), [], []
            for path, size, frame, at, _count, _crc, _m in sorted(
                    index["entries"], key=lambda e: (e[2], e[3])):
                if size == 0 or (frame, at) in seen:
                    continue
                seen.add((frame, at))
                p = root / path.decode()
                assert p.stat().st_size == size, p
                group = index["frames"][frame][4]
                (stored if group == 0xFF else files).append((str(p), size))
            raw = sum(s for _, s in files)
            for codec in CODECS:
                for limit in LIMITS:
                    made = blocks(files, limit)
                    sizes = list(pool.map(packed, [(codec, parts) for _, parts in made],
                                          chunksize=1 if limit else 16))
                    total, at, hits = sum(sizes), 0, [set() for _ in range(VOLUMES)]
                    for (members, _), size in zip(made, sizes):
                        for v in range(at * VOLUMES // total,
                                       min(VOLUMES - 1, (at + size - 1) * VOLUMES // total) + 1):
                            hits[v].update((p, s) for p, s, _ in members)
                        at += size
                    lost = [sum(s for _, s in h) / raw for h in hits]
                    small = [end for members, _ in made for _, s, end in members if s <= 1 << 20]
                    print(json.dumps({
                        "name": name, "codec": codec, "limit": limit, "files": len(files),
                        "raw": raw, "stored_bytes": sum(s for _, s in stored),
                        "frames": len(made), "packed": total,
                        "lost_mean": sum(lost) / VOLUMES, "lost_worst": max(lost),
                        "decode_mean_small": sum(small) / len(small) if small else None}),
                        flush=True)


if __name__ == "__main__":
    main()
