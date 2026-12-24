# SPDX-License-Identifier: GPL-3.0-or-later
"""Format version 2, step 1: small measurements on format-version-1 archives (read only).

  python v2_base_cost.py table  NAME=ARCHIVE...   cost of a file table in front of every frame
  python v2_base_cost.py dict   NAME=ARCHIVE...   decode LZMA2 frames with the recipe's dictionary

One JSON line per result on standard output. Needs Python 3.14+ (compression.zstd).
Nothing here is a format proposal: the record layouts only stand in for a real one.
"""

import hashlib
import json
import lzma
import struct
import sys
import time
from compression import zstd

HEADER, FOOTER = 32, 24
MIB = 1 << 20
# Stand-in for a record's fixed part: tag 8, own offset 8, lengths 4 + 4, CRC32C 4, frame stored
# and raw size 8 + 8, generation 4, group 1, codec 1, filter 1, dictionary 4, SHA-256 32.
FIXED = 87
DECODE_PIECE = 1 << 20


class Cursor:
    def __init__(self, data):
        self.data, self.at = data, 0

    def take(self, fmt):
        values = struct.unpack_from("<" + fmt, self.data, self.at)
        self.at += struct.calcsize("<" + fmt)
        return values if len(values) > 1 else values[0]

    def raw(self, n):
        out = self.data[self.at : self.at + n]
        assert len(out) == n
        self.at += n
        return out

    def text(self):
        return self.raw(self.take("H"))


def read_index(path):
    with open(path, "rb") as f:
        head = f.read(HEADER)
        assert head[:8] == b"SEEDARC1"
        version, flags, level = struct.unpack_from("<III", head, 8)
        assert version == 1 and flags == 0
        f.seek(-FOOTER, 2)
        size = f.tell() + FOOTER
        offset, stored, _crc = struct.unpack_from("<QII", f.read(FOOTER))
        f.seek(offset)
        tail = f.read(stored)
    raw = zstd.decompress(tail[8:])
    assert len(raw) == struct.unpack_from("<Q", tail)[0]
    c = Cursor(raw)
    _head_crc, files, generations = c.take("III")
    seeds = []
    for _ in range(generations):
        _at, _end, body = c.take("QII")
        b = c.raw(body)
        seeds.append(struct.unpack_from("<I", b, 20)[0])
    entries = []
    for _ in range(files):
        path_bytes = c.text()
        entries.append((path_bytes, *c.take("QIQIIq")))
    frames = [c.take("QQQIB") for _ in range(c.take("I"))]
    for _ in range(c.take("I")):
        c.text()
    assert c.at == len(raw)
    return dict(size=size, level=level, trailer=stored, raw=raw, entries=entries, frames=frames,
                seeds=seeds)


def rows(members):
    out = bytearray()
    for p, size, _frame, at, count, crc, modified in members:
        out += struct.pack("<H", len(p)) + p + struct.pack("<QQIIq", size, at, count, crc, modified)
    return bytes(out)


def columns(members):
    """The same fields, one column after the other; paths as shared prefix length + the rest."""
    paths, previous = bytearray(), b""
    lengths = bytearray()
    for p, *_ in members:
        n = 0
        while n < min(len(p), len(previous)) and p[n] == previous[n]:
            n += 1
        lengths += struct.pack("<HH", n, len(p) - n)
        paths += p[n:]
        previous = p
    out = bytes(lengths) + bytes(paths)
    for column, fmt in ((1, "Q"), (3, "Q"), (4, "I"), (5, "I"), (6, "q")):
        out += struct.pack(f"<{len(members)}{fmt}", *(m[column] for m in members))
    return out


def table(name, path):
    index = read_index(path)
    by_frame = [[] for _ in index["frames"]]
    for e in index["entries"]:
        by_frame[e[2]].append(e)
    result = dict(kind="table", name=name, archive_bytes=index["size"], files=len(index["entries"]),
                  frames=len(index["frames"]), level=index["level"],
                  trailer_bytes=index["trailer"], fixed_bytes=FIXED * len(by_frame))
    for label, layout in (("rows", rows), ("columns", columns)):
        packed = 0
        for members in by_frame:
            data = layout(members)
            packed += len(zstd.compress(data, level=index["level"])) if data else 0
        result[label + "_bytes"] = packed + result["fixed_bytes"]
        result[label + "_percent"] = round(100 * result[label + "_bytes"] / index["size"], 4)
    # The whole file list once, in columns: how much a better trailer layout could give back.
    result["trailer_files_rows"] = len(zstd.compress(rows(index["entries"]), level=index["level"]))
    result["trailer_files_columns"] = len(
        zstd.compress(columns(index["entries"]), level=index["level"]))
    print(json.dumps(result), flush=True)


def recipe_dictionary(seed):
    """The LZMA2 dictionary a revision 4-6 Seed sets (core/solid/recipe.hpp), or None."""
    r4 = (19 + 100 + 95) * 6 * 2 * 29
    setting = (seed % r4) // (6 * 2 * 29)
    if setting < 19:
        return None
    return [0, 128 * MIB, 256 * MIB, 512 * MIB, 1024 * MIB][(setting - 19) % 5] or 64 * MIB


def decode(stored, dictionary):
    d = lzma.LZMADecompressor(
        lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA2, "dict_size": dictionary}])
    digest, produced, started = hashlib.sha256(), 0, time.perf_counter()
    data = stored
    try:
        while not d.eof:
            piece = d.decompress(data, DECODE_PIECE)
            data = b""
            if not piece and d.needs_input:
                break
            digest.update(piece)
            produced += len(piece)
    except lzma.LZMAError as error:
        return dict(ok=False, produced=produced, error=str(error))
    return dict(ok=d.eof, produced=produced, sha256=digest.hexdigest(),
                seconds=round(time.perf_counter() - started, 2))


def dictionaries(name, path):
    index = read_index(path)
    frames = [(i, f) for i, f in enumerate(index["frames"]) if f[4] != 0xFF]
    number, (offset, stored, raw, generation, _group) = max(frames, key=lambda f: f[1][2])
    recipe = recipe_dictionary(index["seeds"][generation])
    with open(path, "rb") as f:
        f.seek(offset)
        data = f.read(stored)
    whole = decode(data, max(raw, 4096))
    for label, size in (("recipe", recipe), ("half", recipe // 2)):
        got = decode(data, size)
        print(json.dumps(dict(
            kind="dict", name=name, frame=number, frame_raw=raw, dictionary=size, which=label,
            informative=size < raw, same=got.get("sha256") == whole["sha256"] and got["ok"]
            and whole["ok"] and whole["produced"] == raw, whole=whole, got=got)), flush=True)


if __name__ == "__main__":
    action = dict(table=table, dict=dictionaries)[sys.argv[1]]
    for argument in sys.argv[2:]:
        action(*argument.split("=", 1))
