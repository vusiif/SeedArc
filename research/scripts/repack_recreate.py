# SPDX-License-Identifier: GPL-3.0-or-later
"""V2-F6 stage B (research/ideas/repack-jpeg-zip-r0.md): take JPEG and DEFLATE files apart with real
libraries, put them back in a process of their own, and compare every byte.

Reads private files only. Paths stay in --work (git-ignored); rows in --out carry anonymous ids.

  sample  -> work/jpeg.json, out/jpeg-sample.json   choose JPEG files from the DEV-073 scan
  jpeg    -> out/jpeg.jsonl      Lepton and Brunsli
  deflate -> out/deflate.jsonl   preflate-rs the sample of stage A
  chunked -> out/chunked.jsonl   exploratory: preflate-rs fed in pieces, without its effort limit
  speed   -> out/speed.jsonl     exploratory: JPEG alone on the machine, with and without AVX2
  odd     -> out/odd.jsonl       damaged and unusual input; only crashes and wrong bytes matter
"""
import argparse, ctypes, json, lzma, os, random, shutil, struct, subprocess, sys, tempfile, time, zlib
from collections import Counter
from compression import zstd
from concurrent.futures import ProcessPoolExecutor
from ctypes import wintypes
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import repack_ceiling as A

MIB = 1 << 20
LIMIT = 900           # seconds for one step of one file
MEMORY = 1024 * MIB   # committed memory of one step, enforced by a job object
PER_STREAM = 8        # assumed bookkeeping bytes per stream (lengths and position)
TOOLS = {}
STEPS = {"lepton": ("rs", "lenc", "ldec"), "brunsli": ("cpp", "benc", "bdec"),
         "preflate-rs": ("rs", "pre", "post"), "preflate-cpp": ("cpp", "pre", "post")}


class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [(f"m{i}", ctypes.c_size_t) for i in range(8)]


def peak(handle):
    c = Counters(cb=ctypes.sizeof(Counters)); f = ctypes.windll.psapi.GetProcessMemoryInfo
    f.argtypes = [ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD]
    return c.m0 if f(int(handle), ctypes.byref(c), c.cb) else 0


class JobLimits(ctypes.Structure):      # JOBOBJECT_EXTENDED_LIMIT_INFORMATION, 64-bit
    _fields_ = [("times", ctypes.c_int64 * 2), ("flags", wintypes.DWORD), ("sets", ctypes.c_size_t * 2), ("active", wintypes.DWORD),
                ("affinity", ctypes.c_size_t), ("classes", wintypes.DWORD * 2), ("io", ctypes.c_uint64 * 6),
                ("process", ctypes.c_size_t), ("job", ctypes.c_size_t), ("peaks", ctypes.c_size_t * 2)]


def make_job():
    """Every codec process joins this job: it cannot take more than MEMORY and dies with this script."""
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = ctypes.c_void_p; k.CreateJobObjectW.argtypes = [ctypes.c_void_p] * 2
    k.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k.AssignProcessToJobObject.argtypes = [ctypes.c_void_p] * 2
    job = k.CreateJobObjectW(None, None); i = JobLimits(flags=0x100 | 0x2000, process=MEMORY)
    assert ctypes.sizeof(i) == 144 and k.SetInformationJobObject(job, 9, ctypes.byref(i), 144), ctypes.get_last_error()
    TOOLS["job"], TOOLS["assign"] = job, k.AssignProcessToJobObject


def step(tool, mode, data, tmp):
    """Run one codec step. Returns (bytes or None, {"ms", "cpu", "peak"[, "error"]})."""
    src, dst = tmp / "in", tmp / "out"
    src.write_bytes(data); dst.unlink(missing_ok=True)
    p = subprocess.Popen([TOOLS[tool], mode, src, dst], stdout=subprocess.PIPE, stderr=subprocess.PIPE, creationflags=0x4000)
    if not TOOLS["assign"](TOOLS["job"], int(p._handle)): p.kill(); p.communicate(); raise OSError("no memory cap")
    try: text, err = p.communicate(timeout=LIMIT)
    except subprocess.TimeoutExpired: p.kill(); p.communicate(); return None, {"error": "timeout"}
    r = {"peak": round(peak(p._handle) / MIB, 1)}
    if p.returncode == 4 or b"memory allocation of" in err: return None, {**r, "error": "memory"}
    if p.returncode not in (0, 3): return None, {**r, "error": f"crash:{p.returncode & 0xFFFFFFFF:x}"}
    j = json.loads(text); r |= {"ms": round(j["wall"] * 1e3, 3), "cpu": round(j["cpu"] * 1e3, 1)}
    return (dst.read_bytes(), r) if p.returncode == 0 else (None, {**r, "error": j["error"]})


def load(row):
    buf = Path(A.full(row["path"])).read_bytes()
    if len(buf) != row["size"]: raise A.Unusable("changed")
    return buf


# --- JPEG --------------------------------------------------------------------------------------
def jpeg_lib(name, buf, tmp):
    tool, enc, dec = STEPS[name]
    packed, e = step(tool, enc, buf, tmp)
    if packed is None: return {"enc": e, "ok": False}
    back, d = step(tool, dec, packed, tmp)
    return {"enc": e, "dec": d, "ok": back == buf, "packed": len(packed)}


def jpeg_one(row):
    r = {k: row[k] for k in ("id", "format", "half", "size")}
    try: buf = load(row)
    except (OSError, A.Unusable) as e: return {**r, "error": str(e) if isinstance(e, A.Unusable) else type(e).__name__}
    sof = next((buf[i + 1] for i in markers(buf) if buf[i + 1] in range(0xC0, 0xD0) and buf[i + 1] not in (0xC4, 0xC8, 0xCC)), 0)
    r |= {"sof": sof}
    with tempfile.TemporaryDirectory(dir=TOOLS["tmp"]) as t:
        for name in ("lepton", "brunsli"): r[name] = jpeg_lib(name, buf, Path(t))
    return r


def markers(b):
    i = 2
    while i + 4 <= len(b) and b[i] == 0xFF:
        yield i
        if b[i + 1] == 0xDA: return
        i += 2 + struct.unpack_from(">H", b, i + 2)[0]


# --- DEFLATE -----------------------------------------------------------------------------------
def blobs(parts): return b"".join(struct.pack("<I", len(p)) + p for p in parts)


def unblob(b):
    at, out = 0, []
    while at < len(b): n = struct.unpack_from("<I", b, at)[0]; out.append(b[at + 4:at + 4 + n]); at += 4 + n
    return out


def split(fmt, buf):
    """Container bytes in pieces, and the raw DEFLATE streams that sat between them."""
    parts, streams, skipped = A.OPEN[fmt](buf)
    if fmt == "png":
        if not streams: return [buf], [], skipped
        z, used, _ = streams[0]
        return [b"".join(parts[:-2]) + z[:2] + z[used - 4:]], [z[2:used - 4]], skipped
    return parts[::2], [buf[s:s + n] for s, n, _ in streams], skipped


def join(fmt, keep, streams):
    if fmt != "png" or not streams:
        return b"".join(x for i, k in enumerate(keep) for x in ((k, streams[i]) if i < len(streams) else (k,)))
    k, out, p = keep[0], [keep[0][:8]], 8          # IDAT chunks were left empty; the zlib ends come last
    q, lens = 8, []
    while k[q + 4:q + 8] != b"IEND":
        n = struct.unpack_from(">I", k, q)[0]
        if k[q + 4:q + 8] == b"IDAT": lens.append(n); q += 12
        else: q += 12 + n
    tail = 6 + sum(lens) - 6 - len(streams[0]); z = None
    ends = k[len(k) - tail:]; z = ends[:2] + streams[0] + ends[2:]; k = k[:len(k) - tail]; at = 0
    while p + 12 <= len(k):
        n = struct.unpack_from(">I", k, p)[0]
        if k[p + 4:p + 8] == b"IDAT": out += [k[p:p + 8], z[at:at + n], k[p + 8:p + 12]]; at += n; p += 12
        else: out.append(k[p:p + 12 + n]); p += 12 + n
    return b"".join(out) + k[p:]


def lz_pair(data, cap):
    d = 1 << 16
    while d < min(len(data), cap): d <<= 1
    f = [{"id": lzma.FILTER_LZMA2, "preset": 9 | lzma.PRESET_EXTREME, "dict_size": d}]
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=f), lambda c: lzma.decompress(c, format=lzma.FORMAT_RAW, filters=f)


def z_pair(level): return lambda x: (zstd.compress(x, level=level), zstd.decompress)


CODECS = {"smallest": (1 << 62, lambda x: lz_pair(x, 256 * MIB)), "medium": (A.FRAME, lambda x: lz_pair(x, 64 * MIB)),
          "faster": (A.FRAME, z_pair(15)), "fastest": (A.FRAME, z_pair(3))}


def recompress(data, names=tuple(CODECS)):
    r = {}
    for name in names:
        frame, f = CODECS[name]
        t = time.perf_counter(); got = [f(data[i:i + frame]) for i in range(0, len(data), frame)]; t1 = time.perf_counter()
        back = [d(c) for c, d in got]; t2 = time.perf_counter()
        assert b"".join(back) == data
        r[name] = [sum(len(c) for c, _ in got), round((t1 - t) * 1e3, 2), round((t2 - t1) * 1e3, 2)]
    return r


def preflate(lib, streams, tmp):
    """Per stream (plaintext, corrections), or None when it must stay packed."""
    tool, enc, dec = STEPS[lib]
    got, e = step(tool, enc, blobs(streams), tmp); r = {"enc": e, "why": {}, "mismatch": 0}
    if got is None: return [None] * len(streams), r
    b = unblob(got); why = [x.decode() for x in b[::3]]; r["why"] = dict(Counter(w for w in why if w))
    out = [(b[3 * i + 1], b[3 * i + 2]) if not w else None for i, w in enumerate(why)]
    idx = [i for i, o in enumerate(out) if o]
    if idx:
        back, r["dec"] = step(tool, dec, blobs([x for i in idx for x in out[i]]), tmp)
        back = unblob(back) if back is not None else None
        for n, i in enumerate(idx):
            if back is None or back[n] != streams[i]: out[i] = None; r["mismatch"] += back is not None
    r |= {"streams_ok": sum(o is not None for o in out), "bytes_ok": sum(len(s) for s, o in zip(streams, out) if o),
          "plain": sum(len(o[0]) for o in out if o), "corrections": sum(len(o[1]) for o in out if o)}
    return out, r


def deflate_one(row):
    r = {k: row[k] for k in ("id", "format", "ext", "half", "size")}
    try: buf = load(row); keep, streams, skipped = split(row["format"], buf)
    except A.Unusable as e: return {**r, "error": str(e)}
    except (OSError, zlib.error, ValueError, struct.error, IndexError) as e: return {**r, "error": type(e).__name__}
    r |= {"streams": len(streams), "deflate_bytes": sum(map(len, streams)), "skipped": dict(skipped)}
    if not streams: return r
    if join(row["format"], keep, streams) != buf: return {**r, "error": "container"}
    with tempfile.TemporaryDirectory(dir=TOOLS["tmp"]) as t:
        out, r["preflate-rs"] = preflate("preflate-rs", streams, Path(t))
    data = b"".join(keep) + b"".join(o[0] if o else s for o, s in zip(out, streams))
    r["extra"] = r["preflate-rs"].get("corrections", 0) + PER_STREAM * len(streams)
    if any(out): r["codec"] = recompress(data)
    return r


# --- exploratory ---------------------------------------------------------------------------------
def chunked_one(row):
    r = {k: row[k] for k in ("id", "format", "ext", "half", "size")}
    try: buf = load(row); keep, streams, _ = split(row["format"], buf)
    except (A.Unusable, OSError, zlib.error, ValueError, struct.error, IndexError) as e: return {**r, "error": type(e).__name__}
    if not streams: return r
    with tempfile.TemporaryDirectory(dir=TOOLS["tmp"]) as t:
        got, r["enc"] = step("rs", "prec", blobs(streams), Path(t))
        if got is None: return r
        b, i, out, why = unblob(got), 0, [], Counter()
        while i < len(b):
            if b[i]: why[b[i].decode()] += 1; out.append(None); i += 1; continue
            n = int(b[i + 1]); out.append(b[i + 1:i + 2 + 2 * n]); i += 2 + 2 * n
        idx = [i for i, o in enumerate(out) if o]; r |= {"why": dict(why), "mismatch": 0}
        if idx:
            back, r["dec"] = step("rs", "posc", blobs([x for i in idx for x in out[i]]), Path(t))
            back = unblob(back) if back is not None else [None] * len(idx)
            for x, i in zip(back, idx):
                if x != streams[i]: out[i] = None; r["mismatch"] += 1
    plain = [b"".join(o[1::2]) if o else None for o in out]
    r |= {"bytes_ok": sum(len(s) for s, o in zip(streams, out) if o), "deflate_bytes": sum(map(len, streams)), "plain": sum(map(len, filter(None, plain))),
          "extra": sum(len(x) + 4 for o in out if o for x in o[2::2]) + PER_STREAM * len(streams)}
    if row["redo"] and any(out):
        data = b"".join(keep) + b"".join(s if p is None else p for p, s in zip(plain, streams)); r["codec"] = recompress(data, ("medium", "faster", "fastest"))
    return r


def speed(a):
    init(a.rs, a.cpp, a.work); TOOLS["v3"] = str(a.rs).replace("target", "target-v3"); STEPS["lepton-v3"] = ("v3", "lenc", "ldec")
    rows = sorted((r for r in json.loads((a.work / "jpeg.json").read_text("utf-8")) if r["size"] >= MIB), key=lambda r: A.order("speed", r["id"]))[:30]
    with tempfile.TemporaryDirectory(dir=TOOLS["tmp"]) as t, (a.out / "speed.jsonl").open("w", encoding="utf-8", newline="\n") as f:
        for n in range(3):
            for r in rows:
                buf = load(r)
                for lib in ("lepton", "lepton-v3", "brunsli"): f.write(json.dumps({"id": r["id"], "size": r["size"], "round": n, "lib": lib, **jpeg_lib(lib, buf, Path(t))}) + "\n")


# --- odd input ---------------------------------------------------------------------------------
def odd(a):
    init(a.rs, a.cpp, a.work); out = a.out / "odd.jsonl"; rng = random.Random("repack-odd-r0")
    src = sorted(p for p in a.odd.iterdir() if p.is_file()); rows = []
    with tempfile.TemporaryDirectory(dir=TOOLS["tmp"]) as t:
        t = Path(t)
        for p in src:
            buf = p.read_bytes(); jpeg = p.suffix == ".jpg"; names = ("lepton", "brunsli") if jpeg else ("preflate-rs", "preflate-cpp")
            if jpeg: good = buf
            else:
                fmt = {".zip": "zip", ".gz": "gzip", ".png": "png"}[p.suffix]
                try: good = blobs(split(fmt, buf)[1])
                except Exception as e: rows.append({"file": p.name, "error": f"container:{type(e).__name__}"}); continue
                if not good: rows.append({"file": p.name, "error": "no streams"}); continue
            for name in names:
                tool, enc, dec = STEPS[name]; packed, e = step(tool, enc, good, t); row = {"file": p.name, "lib": name, "enc": e}
                if packed is not None:
                    b = unblob(packed) if not jpeg else None
                    keep = packed if jpeg else blobs([x for i in range(0, len(b), 3) if not b[i] for x in b[i + 1:i + 3]])
                    back, d = step(tool, dec, keep, t); row["dec"] = d
                    want = good if jpeg else blobs([s for i, s in enumerate(unblob(good)) if not b[3 * i]])
                    row["ok"] = back == want; row["refused"] = 0 if jpeg else sum(bool(x) for x in b[::3]); c = Counter()
                    for _ in range(a.mutations):         # damaged archives reach the decoder
                        c[mutate(tool, dec, keep, jpeg, rng, t)] += 1
                    row["damaged-dec"] = dict(c)
                c = Counter()
                for _ in range(a.mutations): c[mutate(tool, enc, good, jpeg, rng, t)] += 1
                row["damaged-enc"] = dict(c); rows.append(row); print(row, flush=True)
    out.write_text("".join(json.dumps(r) + "\n" for r in rows), "utf-8", newline="\n")


def mutate(tool, mode, data, jpeg, rng, tmp):
    """Damage the bytes a codec reads. Blob lengths belong to this harness and stay valid."""
    parts = [bytearray(data)] if jpeg else [bytearray(x) for x in unblob(data)]
    if not parts: return "refused"      # nothing was accepted, so there is nothing to damage
    pick = [i for i, x in enumerate(parts) if x and (jpeg or mode == "pre" or i % 2)] or [0]
    x = parts[rng.choice(pick)]
    if x and rng.random() < .3: del x[rng.randrange(len(x)):]
    for _ in range(rng.choice((1, 1, 4, 32))):
        if x: x[rng.randrange(min(len(x), rng.choice((64, 1024, 1 << 30))))] = rng.randrange(256)
    _, r = step(tool, mode, bytes(x) if jpeg else blobs(parts), tmp)
    e = r.get("error", "accepted")
    return e if e.startswith(("crash", "timeout", "memory")) or e == "accepted" else "refused"


# --- driver -------------------------------------------------------------------------------------
def init(rs, cpp, work):
    A.low_priority(); TOOLS.update(rs=str(rs), cpp=str(cpp), tmp=work / "tmp"); TOOLS["tmp"].mkdir(exist_ok=True); make_job()
    ctypes.windll.kernel32.SetErrorMode(3)      # a crashing codec must not open a dialog


def run(a, fn, rows, out):
    done = {json.loads(l)["id"] for l in out.open(encoding="utf-8")} if out.exists() else set()
    todo = [r for r in rows if r["id"] not in done]; t = time.time()
    if a.limit: todo = [r for f in dict.fromkeys(r["format"] for r in todo) for r in [x for x in todo if x["format"] == f][-a.limit:]]
    with ProcessPoolExecutor(a.workers, initializer=init, initargs=(a.rs, a.cpp, a.work)) as ex, out.open("a", encoding="utf-8", newline="\n") as f:
        for n, r in enumerate(ex.map(fn, todo), 1):
            f.write(json.dumps(r, separators=(",", ":")) + "\n"); f.flush()
            if n % 100 == 0 or n == len(todo): print(f"{out.stem} {n}/{len(todo)} {time.time() - t:.0f}s", flush=True)


def sample(a):
    bases = json.loads(a.sources.read_text("utf-8"))["bases"]; rows = []
    for line in a.scan.open(encoding="utf-8"):
        d = json.loads(line); label, _, rel = d["path"].partition("/")
        if d["format"] == "jpeg": rows.append({"path": os.path.join(bases[label], rel), "size": d["size"], "format": "jpeg"})
    pick, missing = A.choose(rows, "r-jpeg", 512 * MIB, 1000)
    (a.work / "jpeg.json").write_text(json.dumps(pick, ensure_ascii=False), "utf-8")
    pub = {"disk_files": len(rows), "disk_bytes": sum(r["size"] for r in rows), "files": len(pick), "bytes": sum(r["size"] for r in pick),
           "small": sum(r["size"] < 102400 for r in pick), "halves": Counter(r["half"] for r in pick), "missing": missing}
    (a.out / "jpeg-sample.json").write_text(json.dumps(pub, indent=1), "utf-8"); print(pub)


def main():
    p = argparse.ArgumentParser(); p.add_argument("steps", nargs="+")
    for n in ("scan", "sources", "work", "out", "rs", "cpp", "odd"): p.add_argument("--" + n, type=Path)
    p.add_argument("--workers", type=int, default=2); p.add_argument("--limit", type=int, default=0); p.add_argument("--mutations", type=int, default=100)
    a = p.parse_args(); a.out.mkdir(parents=True, exist_ok=True)
    for s in a.steps:
        if s == "sample": sample(a)
        elif s == "jpeg": run(a, jpeg_one, json.loads((a.work / "jpeg.json").read_text("utf-8")), a.out / "jpeg.jsonl")
        elif s == "deflate": run(a, deflate_one, json.loads((a.work / "sample.json").read_text("utf-8"))["ceiling"], a.out / "deflate.jsonl")
        elif s == "chunked":
            limited = {r["id"] for r in map(json.loads, (a.out / "deflate.jsonl").open(encoding="utf-8")) if set(r.get("preflate-rs", {}).get("why", {})) & {"CompressionEffortLimit", "Length"}}
            run(a, chunked_one, [{**r, "redo": r["id"] in limited} for r in json.loads((a.work / "sample.json").read_text("utf-8"))["ceiling"]], a.out / "chunked.jsonl")
        elif s == "speed": speed(a)
        elif s == "odd": odd(a)
        else: sys.exit("unknown step " + s)


if __name__ == "__main__": main()
