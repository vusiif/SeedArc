# SPDX-License-Identifier: GPL-3.0-or-later
"""What is lost when one of N equal volumes of an archive is missing.

    python -X utf8 volume_loss.py <volumes> <name>=<version 1 archive of one generation> ...

Counts the files, and their bytes, that cannot be given back, for every missing volume in turn:
whole  - from frames that lie completely in the volumes that are there;
prefix - also the files in front of the hole in a frame that is cut (really decoded up to there).
Both take the file list as known (front tables, or the volume with the index is there). One JSON
line per archive. The archive is only read.
"""
import json
import lzma
import sys
from compression import zstd

from v2_base_cost import read_index


def decoder(first, raw):
    if first[:4] == b"\x28\xb5\x2f\xfd":
        d = zstd.ZstdDecompressor(options={zstd.DecompressionParameter.window_log_max: 30})
        return d.decompress
    size = max(4096, raw)
    d = lzma.LZMADecompressor(lzma.FORMAT_RAW,
                              filters=[{"id": lzma.FILTER_LZMA2, "dict_size": size}])
    return d.decompress


def produced(f, frame, cuts):
    """Raw bytes a decoder gives for the frame's first `cut` stored bytes, for each cut."""
    offset, stored, raw, _generation, group = frame
    f.seek(offset)
    if group == 0xFF:  # stored as it is
        return {c: c for c in cuts}
    out, total, at, run = {}, 0, 0, None
    for cut in sorted(cuts):
        while at < cut:
            piece = f.read(min(cut - at, 1 << 20))
            run = run or decoder(piece, raw)
            total += len(run(piece))
            at += len(piece)
        out[cut] = total
    return out


def main():
    volumes = int(sys.argv[1])
    for name, path in (a.split("=", 1) for a in sys.argv[2:]):
        index = read_index(path)
        entries, frames, size = index["entries"], index["frames"], index["size"]
        edges = [size * i // volumes for i in range(volumes + 1)]
        reach = {}  # (frame, volume missing) -> raw bytes in front of the hole
        with open(path, "rb") as f:
            for n, frame in enumerate(frames):
                start, stored = frame[0], frame[1]
                inside = {edges[v] - start for v in range(volumes) if 0 < edges[v] - start < stored}
                got = produced(f, frame, inside)
                for v in range(volumes):
                    if edges[v] < start + stored and edges[v + 1] > start:
                        reach[n, v] = got.get(edges[v] - start, 0)
        rows = []
        for v in range(volumes):
            lost = {"whole": [0, 0], "prefix": [0, 0]}
            for _path, length, first, at, count, _crc, _modified in entries:
                hit = [n for n in range(first, first + count) if (n, v) in reach] if length else []
                if hit:
                    lost["whole"][0] += 1
                    lost["whole"][1] += length
                    if count > 1 or at + length > reach[first, v]:
                        lost["prefix"][0] += 1
                        lost["prefix"][1] += length
            rows.append(lost)
        files, total = len(entries), sum(e[1] for e in entries)
        out = {"name": name, "bytes": size, "files": files, "raw": total, "frames": len(frames),
               "volumes": volumes}
        for kind in ("whole", "prefix"):
            shares = [r[kind][1] / total for r in rows]
            out[kind] = {"mean_bytes": sum(shares) / volumes, "worst_bytes": max(shares),
                         "mean_files": sum(r[kind][0] for r in rows) / volumes / files}
        out["per_volume"] = rows
        print(json.dumps(out), flush=True)


if __name__ == "__main__":
    main()
