# SPDX-License-Identifier: GPL-3.0-or-later
"""block_size.py's sizes when a large file closes the block being filled, as the packer's present
rule does, against leaving it open for the files that follow. Same arguments; one JSON line per
tree, codec and limit."""
import json
import pathlib
import sys
from concurrent.futures import ProcessPoolExecutor

from block_size import blocks, packed
from v2_base_cost import read_index


def closing(files, limit):
    out, run = [], []
    for f in files:
        if f[1] > limit:
            out += blocks(run, limit) + blocks([f], limit)
            run = []
        else:
            run.append(f)
    return out + blocks(run, limit)


def main():
    with ProcessPoolExecutor(int(sys.argv[1])) as pool:
        for name, archive, root in (a.split("=", 2) for a in sys.argv[2:]):
            index, root = read_index(archive), pathlib.Path(root)
            seen, files, empty = set(), [], 0
            for path, size, frame, at, *_ in sorted(index["entries"], key=lambda e: (e[2], e[3])):
                empty += size == 0
                if size == 0 or (frame, at) in seen:
                    continue
                seen.add((frame, at))
                if index["frames"][frame][4] != 0xFF:
                    files.append((str(root / path.decode()), size))
            for codec, limit in (("lzma2-9e", 1 << 20), ("lzma2-9e", 4 << 20),
                                 ("zstd-3", 1 << 20), ("zstd-3", 4 << 20)):
                row = {"name": name, "codec": codec, "limit": limit, "empty_files": empty}
                for rule, made in (("open", blocks(files, limit)), ("close", closing(files, limit))):
                    row[rule] = {"frames": len(made), "packed": sum(
                        pool.map(packed, [(codec, parts) for _, parts in made]))}
                print(json.dumps(row), flush=True)


if __name__ == "__main__":
    main()
