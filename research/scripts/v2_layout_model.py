# SPDX-License-Identifier: GPL-3.0-or-later
"""A model of the format version 2 container proposed in ADR-0030, to try the layout out.

  python v2_layout_model.py sizes NAME=V1_ARCHIVE...    whole-archive bytes against version 1
  python v2_layout_model.py checks NAME=V1_ARCHIVE...   the properties ADR-0030 claims

It repacks the frames of a version 1 archive (one generation) in the new container, in memory.
Not product code: the path rules, the recipe checks and the frame decoding are left out.
Needs Python 3.14+ (compression.zstd).
"""

import hashlib
import json
import random
import struct
import sys
from compression import zstd

from v2_base_cost import Cursor, read_index

FTB, IDX, AUX, END = b"SARCFTB2", b"SARCIDX2", b"SARCAUX2", b"SARCEND2"
HEADER, FOOTER, LIMIT = 32, 44, 256 << 20
R4 = (19 + 100 + 95) * 6 * 2 * 29
TABLE = []
for value in range(256):
    for _ in range(8):
        value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
    TABLE.append(value)


def crc32c(data):
    c = 0xFFFFFFFF
    for b in data:
        c = TABLE[(c ^ b) & 0xFF] ^ (c >> 8)
    return c ^ 0xFFFFFFFF


class Bad(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Bad(what)


def column(fmt, values):
    return struct.pack(f"<{len(values)}{fmt}", *values)


def paths(items):
    shared, rest, last = [], [], b""
    for p in items:
        n, top = 0, min(len(p), len(last))
        while n < top and p[n] == last[n]:
            n += 1
        shared.append(n)
        rest.append(p[n:])
        last = p
    return column("H", shared) + column("H", [len(r) for r in rest]) + b"".join(rest)


def read_columns(c, fmt, n):
    return struct.unpack(f"<{n}{fmt}", c.raw(n * struct.calcsize("<" + fmt)))


def read_paths(c, n, budget):
    shared, rest = read_columns(c, "H", n), read_columns(c, "H", n)
    budget[0] -= sum(shared) + sum(rest)
    need(budget[0] >= 0, "paths too large")
    out, last = [], b""
    for s, r in zip(shared, rest):
        need(s <= len(last) and 1 <= s + r <= 4096, "bad path")
        tail = c.raw(r)
        need(s == len(last) or not tail or tail[0] != last[s], "path prefix not the longest")
        last = last[:s] + tail
        out.append(last)
    return out


def record(tag, offset, raw, level):
    packed = zstd.compress(raw, level=level)
    body = tag + struct.pack("<QII", offset, len(raw), len(packed)) + packed
    return body + struct.pack("<I", crc32c(body))


def read_record(data, tag, offset, size=None):
    need(offset + 28 <= len(data) and data[offset : offset + 8] == tag, "no record")
    own, raw, packed = struct.unpack_from("<QII", data, offset + 8)
    end = offset + 24 + packed
    need(own == offset and end + 4 <= len(data) and 0 < raw <= LIMIT, "bad record")
    need(size is None or size == packed + 28, "record size differs")
    need(crc32c(data[offset:end]) == struct.unpack_from("<I", data, end)[0], "record checksum")
    try:
        out = zstd.decompress(data[offset + 24 : end])
    except zstd.ZstdError as error:
        raise Bad(str(error)) from error
    need(len(out) == raw, "record length")
    return out, end + 4


def load(path, prefix=b""):
    """One generation of a version 1 archive as the model's input."""
    v1 = read_index(path)
    need(len(v1["seeds"]) == 1, "one generation only")
    seed = v1["seeds"][0]
    codec = 1 if (seed % R4) // (6 * 2 * 29) < 19 else 2
    with open(path, "rb") as f:
        data = f.read()
    frames = []
    for offset, stored, raw, _generation, group in v1["frames"]:
        blob = data[offset : offset + stored]
        kind = 0 if group == 0xFF else codec
        dictionary = 0
        if kind == 2:
            setting = (seed % R4) // (6 * 2 * 29) - 19
            wanted = [64, 128, 256, 512, 1024][setting % 5] << 20
            dictionary = min(wanted, max(raw, 4096))
        elif kind == 1:
            dictionary = min(1 << 27, 1 << max(10, (raw - 1).bit_length()))
        frames.append((raw, stored, group, kind, int(seed >= R4 and kind != 0 and
                                                     (seed // R4) % 2 == 1),
                       dictionary, hashlib.sha256(blob).digest(), blob))
    entries = [(prefix + e[0], *e[1:]) for e in v1["entries"]]
    return dict(seed=seed, revision=4 + min(seed // R4, 2), level=v1["level"], entries=entries,
                frames=frames, dirs=[], v1=v1["size"])


def content(g):
    e, f = g["entries"], g["frames"]
    out = struct.pack("<HHI", g["revision"], 0, g["seed"]) + struct.pack("<II", 0, 1)
    out += struct.pack("<III", len(e), len(f), len(g["dirs"])) + paths([x[0] for x in e])
    # v1 entry: path, size, frame, offset, frames, crc, modified
    for at, fmt in ((1, "Q"), (6, "q"), (2, "I"), (3, "Q"), (4, "I"), (5, "I")):
        out += column(fmt, [x[at] for x in e])
    for at, fmt in ((0, "Q"), (1, "Q"), (2, "B"), (3, "B"), (4, "B"), (5, "I")):
        out += column(fmt, [x[at] for x in f])
    return out + b"".join(x[6] for x in f) + paths(g["dirs"])


def front_table(g, number, i):
    raw, stored, group, codec, filt, dictionary, digest, _ = g["frames"][i]
    members = [e for e in g["entries"] if e[2] <= i < e[2] + e[4]]
    out = struct.pack("<IIHHI", number, i, g["revision"], 0, g["seed"])
    out += struct.pack("<QQBBBBI", raw, stored, group, codec, filt, 0, dictionary) + digest
    out += struct.pack("<I", len(members)) + paths([e[0] for e in members])
    for values, fmt in (([e[1] for e in members], "Q"), ([e[6] for e in members], "q"),
                        ([e[3] for e in members], "Q"), ([i - e[2] for e in members], "I"),
                        ([e[5] for e in members], "I")):  # a split file's piece CRC: stand-in
        out += column(fmt, values)
    return out


def header():
    h = b"SEEDARC1" + struct.pack("<IIIII", 2, 1, 0, 0, 0)
    return h + struct.pack("<I", crc32c(h))


def add(archive, g, tables, items=()):
    """The archive with one more addition behind it; `archive` is only read and copied."""
    old = parse(archive) if archive else []
    out = bytearray(archive or header())
    start, number, sizes = len(out), len(old), []
    for i, frame in enumerate(g["frames"]):
        if tables:
            r = record(FTB, len(out), front_table(g, number, i), g["level"])
            sizes.append(len(r))
            out += r
        out += frame[7]
    c = content(g)
    before = old[-1]["print"] if old else bytes(32)
    fingerprint = hashlib.sha256(b"SARCFP02" + before + c).digest()
    r = record(IDX, len(out), c, g["level"])
    out += r
    at = len(out)
    aux = struct.pack("<IIQI", number, int(tables), start, len(r)) + fingerprint
    aux += struct.pack("<I", len(g["frames"])) + column("I", sizes)
    for o in old:
        aux += struct.pack("<QIQI", *o["places"])
    aux += struct.pack("<H", len(items))
    for kind, value in items:
        aux += struct.pack("<HI", kind, len(value)) + value
    r = record(AUX, at, aux, g["level"])
    out += r
    foot = struct.pack("<QQIIQ", len(out), at, len(r), 1, 0)
    return bytes(out + foot + struct.pack("<I", crc32c(foot)) + END)


def footer(data, end):
    at = end - FOOTER
    need(at >= HEADER and data[end - 8 : end] == END, "no footer")
    foot = data[at : at + 32]
    own, aux, size, flags, features = struct.unpack("<QQIIQ", foot)
    need(struct.unpack_from("<I", data, at + 32)[0] == crc32c(foot), "footer checksum")
    need(own == at and aux + size == at and flags == 1 and features == 0, "bad footer")
    return aux, size


def parse(data, deep=False):
    try:
        return parse_checked(data, deep)
    except (struct.error, AssertionError) as error:
        raise Bad("truncated field") from error


def parse_checked(data, deep):
    need(len(data) >= HEADER + FOOTER and data[:HEADER] == header(), "bad header")
    last = read_aux(data, *footer(data, len(data)))
    places = last["before"] + [None]
    budget, out, start, before = [LIMIT], [], HEADER, bytes(32)
    for number, place in enumerate(places):
        a = last if place is None else read_aux(data, place[2], place[3])
        need(a["number"] == number and a["start"] == start, "additions do not follow")
        need(a["before"] == last["before"][:number], "earlier additions differ")
        at = a["at"] - a["index"]
        need(at >= start, "bad index size")
        need(place is None or place[:2] == (at, a["index"]), "index is not before its aux record")
        raw, end = read_record(data, IDX, at, a["index"])
        need(end == a["at"], "index does not end at its aux record")
        g = read_content(raw, budget)
        need(len(g["frames"]) == a["frames"], "frame counts differ")
        need(a["table_bytes"] + sum(f[1] for f in g["frames"]) == at - start, "frames do not fit")
        before = hashlib.sha256(b"SARCFP02" + before + raw).digest()
        need(before == a["print"], "content fingerprint")
        if deep:
            here = start
            for i, f in enumerate(g["frames"]):
                if a["tables"]:
                    table, next_at = read_record(data, FTB, here, a["tables"][i])
                    g["frames"][i] = (*f, None)
                    need(table == front_table(g, number, i), "file table differs from the index")
                    here = next_at
                need(hashlib.sha256(data[here : here + f[1]]).digest() == f[6], "frame hash")
                here += f[1]
        g.update(print=before, places=(at, end - at, a["at"], a["size"]), items=a["items"])
        out.append(g)
        start = a["at"] + a["size"] + FOOTER
        need(footer(data, start) == (a["at"], a["size"]), "footer differs")
    need(start == len(data), "bytes after the last addition")
    names = [e[0] for g in out for e in g["entries"]]
    need(len(names) == len(set(names)), "a path twice")
    return out


def read_aux(data, offset, size):
    raw, _end = read_record(data, AUX, offset, size)
    c = Cursor(raw)
    number, flags, start, index = c.take("IIQI")
    need(number < 1024 and flags <= 1, "bad aux record")
    fingerprint, frames = c.raw(32), c.take("I")
    tables = list(read_columns(c, "I", frames)) if flags else []
    before = [c.take("QIQI") for _ in range(number)]
    items, last = [], 0
    for _ in range(c.take("H")):
        kind, length = c.take("HI")
        need(last < kind <= 2, "unknown item")
        last = kind
        items.append((kind, c.raw(length)))
    need(c.at == len(raw), "bytes left over")
    return dict(number=number, start=start, index=index, print=fingerprint, frames=frames, tables=tables,
                table_bytes=sum(tables), before=before, items=items, at=offset, size=size)


def read_content(raw, budget):
    c = Cursor(raw)
    revision, zero, seed, keys, groups, n, m, d = c.take("HHIIIIII")
    need(zero == 0 and keys == 0 and groups == 1, "bad strategy")
    names = read_paths(c, n, budget)
    size, modified, frame, at, count, crc = (read_columns(c, f, n) for f in "QqIQII")
    entries = list(zip(names, size, frame, at, count, crc, modified))
    plain = [read_columns(c, f, m) for f in "QQBBBI"]
    digests = [c.raw(32) for _ in range(m)]
    dirs = read_paths(c, d, budget)
    need(c.at == len(raw), "bytes left over")
    return dict(revision=revision, seed=seed, entries=entries, dirs=dirs,
                frames=list(zip(*plain, digests)))


def salvage(data):
    """Files whose frame is whole, from the front tables alone."""
    found, at = {}, HEADER
    while (at := data.find(FTB, at)) >= 0:
        try:
            raw, end = read_record(data, FTB, at)
        except Bad:
            at += 1
            continue
        c = Cursor(raw)
        c.take("IIHHI")
        _raw, stored, *_ = c.take("QQBBBBI")
        digest = c.raw(32)
        blob = data[end : end + stored]
        if len(blob) == stored and hashlib.sha256(blob).digest() == digest:
            for name in read_paths(c, c.take("I"), [LIMIT]):
                found[name] = True
            at = end + stored
        else:
            at = end
    return found


def average_rule(g):
    total = sum(e[1] for e in g["entries"])
    return bool(g["entries"]) and total >= len(g["entries"]) * 32768


def sizes(name, path):
    g = load(path)
    off, on = add(None, g, False), add(None, g, True)
    parse(off), parse(on)
    print(json.dumps(dict(
        kind="sizes", name=name, v1=g["v1"], v2_off=len(off), v2_on=len(on),
        off_percent=round(100 * (len(off) / g["v1"] - 1), 4),
        on_percent=round(100 * (len(on) / g["v1"] - 1), 4), default_on=average_rule(g))),
        flush=True)


def checks(name, path):
    g, h = load(path), load(path, b"again/")
    empty = dict(seed=g["seed"], revision=g["revision"], level=3, entries=[], frames=[], dirs=[])
    note = [(1, struct.pack("<q", 1766534400 * 10**9)), (2, "说明".encode())]
    one = [add(None, g, t, i) for t in (False, True) for i in ((), note)]
    two = add(one[3], h, True)
    parsed = [parse(a, deep=True) for a in one]
    both = parse(two, deep=True)
    done = dict(
        options_keep_print=len({p[-1]["print"] for p in parsed}) == 1,
        append_keeps_old_bytes=two.startswith(one[3]),
        append_keeps_first_print=both[0]["print"] == parsed[0][0]["print"],
        cut_back_opens=parse(two[: len(one[3])])[-1]["print"] == parsed[3][-1]["print"],
        order_changes_print=parse(add(add(None, h, False), g, False))[-1]["print"]
        != both[-1]["print"],
        empty_archive_bytes=len(add(None, empty, False)),
        empty_opens=len(parse(add(None, empty, False))[0]["entries"]) == 0,
        strip_is_unique=len({add(None, {**g, "frames": [(*f[:7], b[7]) for f, b in zip(
            p[0]["frames"], g["frames"])], "entries": p[0]["entries"]}, False)
            for p in parsed}) == 1)
    # Every byte outside the frames matters: flip a sample of them, one at a time.
    data, spans, here = one[3], [], HEADER
    p = parsed[3][0]
    spans.append((0, HEADER))
    a = read_aux(data, *footer(data, len(data)))
    for size, f in zip(a["tables"], p["frames"]):
        spans.append((here, here + size))
        here += size + f[1]
    spans.append((here, len(data)))
    rng, missed, tried = random.Random(30), 0, 0
    small = [x for lo, hi in spans for x in (
        range(lo, hi) if hi - lo <= 200 else rng.sample(range(lo, hi), 40))]
    for x in small + [rng.randrange(here) for _ in range(20)]:
        broken = bytearray(data)
        broken[x] ^= 1 << rng.randrange(8)
        tried += 1
        try:
            parse(bytes(broken), deep=True)
            missed += 1
        except Bad:
            pass
    cuts_opened = 0
    for x in rng.sample(range(len(one[3]) + 1, len(two)), 60):
        try:
            parse(two[:x])
            cuts_opened += 1
        except Bad:
            pass
    saved = salvage(data[: a["at"] - 40])
    done.update(flips=tried, flips_missed=missed, torn_appends_opened=cuts_opened,
                salvage_without_tail=len(saved), files=len(g["entries"]))
    print(json.dumps(dict(kind="checks", name=name, **done)), flush=True)


if __name__ == "__main__":
    action = dict(sizes=sizes, checks=checks)[sys.argv[1]]
    for argument in sys.argv[2:]:
        action(*argument.split("=", 1))
