# SPDX-License-Identifier: GPL-3.0-or-later
"""V2-F6 stage A (research/ideas/repack-jpeg-zip-r0.md): what repacking DEFLATE could save at most,
and whether a short trial compression finds "packed but loose" files.

Reads private files only. Paths stay in --work (git-ignored); rows in --out carry anonymous ids.

  sample  -> work/sample.json         choose files from the DEV-073 scan
  ceiling -> out/ceiling.jsonl        A1, unpack DEFLATE streams and recompress the plaintext
  trial   -> out/trial.jsonl, kept.jsonl   A2, trial compression against full compression
  solid   -> out/solid.jsonl          A1 supplement, the same files as one solid archive
"""
import argparse, ctypes, hashlib, io, json, lzma, os, random, struct, subprocess, sys, time, zipfile, zlib
from collections import Counter, defaultdict
from compression import zstd
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

MIB = 1 << 20
FLIP = bytes(255 - i for i in range(256))
SEED = "repack-ceiling-r0"
FILE_CAP = 64 * MIB
PLAIN_CAP = 512 * MIB          # plaintext kept per file; streams beyond it stay packed
CEIL_CAP, CEIL_FILES = 512 * MIB, 1000
TRIAL_CAP, TRIAL_FILES = 128 * MIB, 1000
KEPT_SLICES, KEPT_SLICE = 40, 8 * MIB
EXACT_STREAMS, EXACT_PLAIN = 200, 32 * MIB
FRAME = 32 * MIB
KNOWN_EXT = {".zip", ".zipx", ".pptx", ".docx", ".xlsx", ".jar", ".apk", ".whl", ".aar", ".xpi", ".gz", ".tgz", ".png"}


def order(*a): return hashlib.sha256(":".join((SEED, *map(str, a))).encode()).hexdigest()


def full(p):
    s = os.path.abspath(p)
    return "\\\\?\\" + s if os.name == "nt" and not s.startswith("\\\\") else s


def low_priority():
    if os.name == "nt":
        k = ctypes.windll.kernel32
        k.GetCurrentProcess.restype = ctypes.c_void_p
        k.SetPriorityClass(ctypes.c_void_p(k.GetCurrentProcess()), 0x4000)


# --- codecs, as close to the tiers as the standard library gets -------------------------------
def lz(data, dict_size):
    d = 1 << 16
    while d < min(len(data), dict_size): d <<= 1
    f = [{"id": lzma.FILTER_LZMA2, "preset": 9 | lzma.PRESET_EXTREME, "dict_size": d}]
    return len(lzma.compress(data, format=lzma.FORMAT_RAW, filters=f))


def frames(data, one): return sum(one(data[i:i + FRAME]) for i in range(0, len(data), FRAME))


CODECS = {
    "smallest": lambda d: lz(d, 256 * MIB),
    "medium": lambda d: frames(d, lambda x: lz(x, 64 * MIB)),
    "faster": lambda d: frames(d, lambda x: len(zstd.compress(x, level=15))),
    "fastest": lambda d: frames(d, lambda x: len(zstd.compress(x, level=3))),
}


# --- taking DEFLATE apart ---------------------------------------------------------------------
class Unusable(Exception): pass


def inflate(buf, pos, room, wbits=-15):
    """Return (plaintext, packed length), or None when it does not fit in room."""
    d = zlib.decompressobj(wbits)
    out = d.decompress(memoryview(buf)[pos:], room + 1)
    if len(out) > room: return None
    if not d.eof: raise Unusable("truncated")
    return out, len(buf) - pos - len(d.unused_data)


def open_zip(buf):
    try: infos = zipfile.ZipFile(io.BytesIO(buf)).infolist()
    except Exception as e: raise Unusable("zip:" + type(e).__name__)
    parts, streams, at, room, skipped = [], [], 0, PLAIN_CAP, Counter()
    for i in sorted(infos, key=lambda i: i.header_offset):
        if i.compress_type != 8 or i.flag_bits & 1:
            skipped["encrypted" if i.flag_bits & 1 else f"method{i.compress_type}"] += i.compress_size
            continue
        h = i.header_offset
        if h < at or buf[h:h + 4] != b"PK\3\4": raise Unusable("zip:layout")
        n, x = struct.unpack_from("<HH", buf, h + 26)
        s = h + 30 + n + x
        if s + i.compress_size > len(buf): raise Unusable("zip:range")
        try: r = inflate(buf[s:s + i.compress_size], 0, room)
        except (zlib.error, Unusable): skipped["bad"] += i.compress_size; continue
        if r is None: skipped["cap"] += i.compress_size; continue
        plain, used = r
        if zlib.crc32(plain) != i.CRC: skipped["bad"] += i.compress_size; continue
        parts += [buf[at:s], plain]; streams.append((s, used, plain)); at = s + used; room -= len(plain)
    parts.append(buf[at:])
    return parts, streams, skipped


def open_gzip(buf):
    parts, streams, at, pos, room, skipped = [], [], 0, 0, PLAIN_CAP, Counter()
    while buf[pos:pos + 3] == b"\x1f\x8b\x08":
        flags, p = buf[pos + 3], pos + 10
        if flags & 4: p += 2 + struct.unpack_from("<H", buf, p)[0]
        for bit in (8, 16):
            if flags & bit: p = buf.index(b"\0", p) + 1
        if flags & 2: p += 2
        r = inflate(buf, p, room)
        if r is None: skipped["cap"] += len(buf) - p; break
        plain, used = r
        if struct.unpack_from("<I", buf, p + used)[0] != zlib.crc32(plain): raise Unusable("gzip:crc")
        parts += [buf[at:p], plain]; streams.append((p, used, plain)); at = pos = p + used
        pos += 8; room -= len(plain)
    if not streams and not skipped: raise Unusable("gzip:header")
    parts.append(buf[at:])
    return parts, streams, skipped


def open_png(buf):
    if buf[:8] != b"\x89PNG\r\n\x1a\n": raise Unusable("png:magic")
    p, rest, idat = 8, [buf[:8]], []
    while p + 12 <= len(buf):
        n = struct.unpack_from(">I", buf, p)[0]
        if p + 12 + n > len(buf): raise Unusable("png:range")
        if buf[p + 4:p + 8] == b"IDAT": idat.append(buf[p + 8:p + 8 + n]); rest.append(buf[p:p + 8] + buf[p + 8 + n:p + 12 + n])
        else: rest.append(buf[p:p + 12 + n])
        p += 12 + n
    rest.append(buf[p:])
    z = b"".join(idat)
    r = inflate(z, 0, PLAIN_CAP, 15)
    if r is None: return [buf], [], Counter(cap=len(z))
    plain, used = r
    return [*rest, z[used:], plain], [(z, used, plain)], Counter()


OPEN = {"zip": open_zip, "gzip": open_gzip, "png": open_png}


# --- can original zlib write the same bytes again? ---------------------------------------------
class ZStream(ctypes.Structure):
    _fields_ = [("next_in", ctypes.c_void_p), ("avail_in", ctypes.c_uint), ("total_in", ctypes.c_ulong),
                ("next_out", ctypes.c_void_p), ("avail_out", ctypes.c_uint), ("total_out", ctypes.c_ulong),
                ("msg", ctypes.c_char_p), ("state", ctypes.c_void_p), ("zalloc", ctypes.c_void_p),
                ("zfree", ctypes.c_void_p), ("opaque", ctypes.c_void_p), ("data_type", ctypes.c_int),
                ("adler", ctypes.c_ulong), ("reserved", ctypes.c_ulong)]


Z = None


def deflate(plain, level, mem, strategy, finish):
    z = ZStream()
    assert Z.deflateInit2_(ctypes.byref(z), level, 8, -15, mem, strategy, Z.zlibVersion(), ctypes.sizeof(z)) == 0
    cap = len(plain) + len(plain) // 100 + 4096
    out = ctypes.create_string_buffer(cap)
    z.next_in = ctypes.cast(ctypes.c_char_p(plain), ctypes.c_void_p); z.avail_in = len(plain)
    z.next_out = ctypes.addressof(out); z.avail_out = cap
    Z.deflate(ctypes.byref(z), 4 if finish else 0)
    n = cap - z.avail_out
    Z.deflateEnd(ctypes.byref(z))
    return out.raw[:n]


def exact(packed, plain):
    head = plain[:256 * 1024]
    for strategy in (0, 1):
        for mem in (8, 9):
            for level in (6, 9, 1, 2, 3, 4, 5, 7, 8):
                if len(head) < len(plain):
                    t = deflate(head, level, mem, strategy, False)
                    if t != packed[:len(t)]: continue
                if deflate(plain, level, mem, strategy, True) == packed: return True
    return False


# --- A1 ---------------------------------------------------------------------------------------
def unpack(row):
    buf = Path(full(row["path"])).read_bytes()
    if len(buf) != row["size"]: raise Unusable("changed")
    return buf, *OPEN[row["format"]](buf)


def ceiling_one(row):
    r = {k: row[k] for k in ("id", "format", "ext", "half", "size")}
    try: buf, parts, streams, skipped = unpack(row)
    except Unusable as e: return {**r, "error": str(e)}
    except (OSError, zlib.error, ValueError, struct.error, IndexError) as e: return {**r, "error": type(e).__name__}
    data = b"".join(parts)
    r |= {"unpacked": len(data), "streams": len(streams), "deflate_bytes": sum(s[1] for s in streams),
          "skipped": dict(skipped)}
    rng = random.Random(order("exact", row["id"]))
    pick = streams if len(streams) <= EXACT_STREAMS else rng.sample(streams, EXACT_STREAMS)
    tested = same = 0
    for s, used, plain in pick:
        if len(plain) > EXACT_PLAIN: continue
        packed = s[2:used - 4] if isinstance(s, bytes) else buf[s:s + used]
        tested += len(packed)
        if exact(packed, plain): same += len(packed)
    r |= {"exact_tested": tested, "exact_same": same}
    del parts, streams, pick
    r["repack"], r["seconds"] = {}, {}
    for name, f in CODECS.items():
        t = time.perf_counter(); r["repack"][name] = f(data) if r["streams"] else r["size"]
        r["seconds"][name] = round(time.perf_counter() - t, 4)
    r["direct_smallest"] = CODECS["smallest"](buf)
    return r


# --- A2 ---------------------------------------------------------------------------------------
def segments(buf, n):
    if len(buf) <= 3 * n: return [buf]
    m = (len(buf) - n) // 2
    return [buf[:n], buf[m:m + n], buf[-n:]]


def trial_one(row):
    r = {k: row[k] for k in ("id", "format", "half", "size")}
    try: buf = Path(full(row["path"])).read_bytes()
    except OSError as e: return {**r, "error": type(e).__name__}
    if len(buf) != row["size"]: return {**r, "error": "changed"}
    r["trial"] = {}
    for k in (64, 256):
        t = time.perf_counter(); segs = segments(buf, k * 1024)
        out = sum(len(zstd.compress(s, level=1)) for s in segs)
        r["trial"][str(k)] = [sum(map(len, segs)), out, round(time.perf_counter() - t, 6)]
    r["full"] = {}
    for name in ("medium", "faster", "fastest"):
        t = time.perf_counter(); n = CODECS[name](buf)
        r["full"][name] = [n, round(time.perf_counter() - t, 5)]
    return r


def kept_one(row):
    with open(full(row["path"]), "rb") as f: f.seek(row["offset"]); buf = f.read(KEPT_SLICE)
    r = {"id": row["id"], "format": row["format"], "bytes": len(buf), "full": {}}
    for name in ("medium", "faster", "fastest"):
        t = time.perf_counter(); n = CODECS[name](buf); r["full"][name] = [n, round(time.perf_counter() - t, 5)]
    return r


# --- choosing files -----------------------------------------------------------------------------
def choose(rows, group, cap, count):
    """Largest first up to 10 files and half the cap, then a fixed random order (as DEV-073)."""
    rows = [r for r in rows if 0 < r["size"] <= FILE_CAP]
    big = sorted(rows, key=lambda r: (-r["size"], r["path"]))[:10]
    names = {r["path"] for r in big}
    rest = sorted((r for r in rows if r["path"] not in names), key=lambda r: order(group, r["path"]))
    out, seen, total, missing = [], set(), 0, 0
    for i, r in enumerate(big + rest):
        limit = cap // 2 if i < len(big) else cap
        if len(out) >= count: break
        if total + r["size"] > limit: continue
        try:
            with open(full(r["path"]), "rb") as f: h = hashlib.file_digest(f, "sha256").hexdigest()
            if os.stat(full(r["path"])).st_size != r["size"]: missing += 1; continue
        except OSError: missing += 1; continue
        if h in seen: continue
        seen.add(h); total += r["size"]
        ext = os.path.splitext(r["path"])[1].lower()
        out.append({"id": f"{group}-{len(out):04d}", "format": r["format"], "size": r["size"], "path": r["path"],
                    "ext": ext if ext in KNOWN_EXT else "other", "half": "ab"[int(order("half", h)[0], 16) & 1]})
    return out, missing


def sample(a):
    bases = json.loads(a.sources.read_text("utf-8"))["bases"]
    packed, kept, disk = defaultdict(list), [], Counter()
    for line in a.scan.open(encoding="utf-8"):
        d = json.loads(line); label, _, rel = d["path"].partition("/")
        r = {"path": os.path.join(bases[label], rel), "size": d["size"], "format": d["format"] or "unrecognized"}
        if d["payload"] == "compressed" and not d["limited"]: packed[r["format"]].append(r); disk[r["format"]] += r["size"]
        else: kept.append(r); disk["<kept>"] += r["size"]
    s = {"disk_bytes": dict(disk), "missing": {}, "ceiling": [], "trial": [], "kept": []}
    for f in OPEN:
        rows, s["missing"]["ceiling-" + f] = choose(packed[f], "c-" + f, CEIL_CAP, CEIL_FILES); s["ceiling"] += rows
    for f in sorted(packed):
        rows, s["missing"]["trial-" + f] = choose(packed[f], "t-" + f, TRIAL_CAP, TRIAL_FILES); s["trial"] += rows
    rng = random.Random(order("kept"))
    kept = [r for r in kept if r["size"]]
    while len(s["kept"]) < KEPT_SLICES:
        r = rng.choices(kept, [k["size"] for k in kept])[0]
        off = rng.randrange(max(1, r["size"] - KEPT_SLICE + 1))
        if not os.path.exists(full(r["path"])) or os.stat(full(r["path"])).st_size != r["size"]: continue
        s["kept"].append({"id": f"k-{len(s['kept']):02d}", "offset": off, **r})
    (a.work / "sample.json").write_text(json.dumps(s, ensure_ascii=False), "utf-8")
    pub = {"seed": SEED, "disk_bytes": s["disk_bytes"], "missing": s["missing"], "groups": {}}
    for part in ("ceiling", "trial"):
        for r in s[part]:
            g = pub["groups"].setdefault(r["id"].rsplit("-", 1)[0], {"files": 0, "bytes": 0})
            g["files"] += 1; g["bytes"] += r["size"]
    (a.out / "sample-summary.json").write_text(json.dumps(pub, indent=1), "utf-8")
    print(json.dumps(pub["groups"], indent=0)); print(pub["missing"])


def init(dll):
    global Z
    low_priority()
    Z = ctypes.CDLL(str(dll)); Z.zlibVersion.restype = ctypes.c_char_p
    v = Z.zlibVersion()
    assert v.startswith(b"1.") and b"ng" not in v, v
    Z.deflateInit2_.argtypes = [ctypes.c_void_p] + [ctypes.c_int] * 5 + [ctypes.c_char_p, ctypes.c_int]


def run(a, fn, rows, out):
    """Append rows as they finish; a rerun continues where it stopped."""
    done = {json.loads(l)["id"] for l in out.open(encoding="utf-8")} if out.exists() else set()
    todo = [r for r in rows if r["id"] not in done]
    if a.limit:
        g = Counter(); keep = []
        for r in todo:
            g[r["format"]] += 1
            if g[r["format"]] <= a.limit: keep.append(r)
        todo = keep
    t = time.time()
    with ProcessPoolExecutor(a.workers, initializer=init, initargs=(a.zlib,)) as ex, out.open("a", encoding="utf-8", newline="\n") as f:
        for n, r in enumerate(ex.map(fn, todo), 1):
            f.write(json.dumps(r, separators=(",", ":")) + "\n"); f.flush()
            if n % 100 == 0 or n == len(todo): print(f"{out.stem} {n}/{len(todo)} {time.time() - t:.0f}s", flush=True)


def solid(a, rows):
    low_priority(); out = a.out / "solid.jsonl"
    for f in OPEN:
        pick, total = [], 0
        for r in sorted((r for r in rows if r["format"] == f), key=lambda r: order("solid", r["id"])):
            if total + r["size"] <= 128 * MIB: pick.append(r); total += r["size"]
        trees = {k: a.work / "solid" / f / k for k in ("packed", "opened")}
        for d in trees.values(): d.mkdir(parents=True, exist_ok=True)
        n = 0
        for r in pick:
            try: buf, parts, _, _ = unpack(r)
            except Exception: continue
            # The container's own bytes are inverted: with its magic left in place, every tier but
            # smallest would still take the opened file for a compressed one and store it.
            opened = parts if r["format"] == "png" else [x if i % 2 else x.translate(FLIP) for i, x in enumerate(parts)]
            if r["format"] == "png" and len(parts) > 1: opened = [x.translate(FLIP) for x in parts[:-1]] + parts[-1:]
            n += 1; (trees["packed"] / (r["id"] + ".bin")).write_bytes(buf); (trees["opened"] / (r["id"] + ".bin")).write_bytes(b"".join(opened))
        for tree, tier in (("packed", "medium"), ("packed", "smallest"), ("opened", "fastest"), ("opened", "faster"),
                           ("opened", "medium"), ("opened", "smaller"), ("opened", "smallest")):
            arc = a.work / "solid.sarc"; arc.unlink(missing_ok=True); t = time.perf_counter()
            subprocess.run([a.seedarc, "compress", trees[tree], "-o", arc, "--tier", tier, "--jobs", "2"], check=True, capture_output=True)
            t = time.perf_counter() - t
            subprocess.run([a.seedarc, "verify", arc, "--jobs", "2"], check=True, capture_output=True)
            row = {"format": f, "tree": tree, "tier": tier, "files": n, "archive": arc.stat().st_size, "seconds": round(t, 2),
                   "input": sum(p.stat().st_size for p in trees[tree].iterdir())}
            print(row, flush=True)
            with out.open("a", encoding="utf-8", newline="\n") as o: o.write(json.dumps(row) + "\n")
            arc.unlink()


def main():
    p = argparse.ArgumentParser(); p.add_argument("steps", nargs="+")
    for n in ("scan", "sources", "work", "out", "zlib", "seedarc"): p.add_argument("--" + n, type=Path)
    p.add_argument("--workers", type=int, default=2); p.add_argument("--limit", type=int, default=0)
    a = p.parse_args(); a.work.mkdir(parents=True, exist_ok=True); a.out.mkdir(parents=True, exist_ok=True)
    for step in a.steps:
        if step == "sample": sample(a); continue
        s = json.loads((a.work / "sample.json").read_text("utf-8"))
        if step == "ceiling": run(a, ceiling_one, s["ceiling"], a.out / "ceiling.jsonl")
        elif step == "trial":
            run(a, kept_one, s["kept"], a.out / "kept.jsonl"); run(a, trial_one, s["trial"], a.out / "trial.jsonl")
        elif step == "solid": solid(a, s["ceiling"])
        else: sys.exit("unknown step " + step)


if __name__ == "__main__": main()
