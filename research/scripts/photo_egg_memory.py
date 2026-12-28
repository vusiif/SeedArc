# SPDX-License-Identifier: GPL-3.0-or-later
"""research/ideas/photo-egg-r0.md, step 2: is Brunsli's memory known before it is taken?

  photo_egg_memory.py run <jpeg.json> <brunsli_mem.exe> <tmp> <out>    one capped process at a time
  photo_egg_memory.py report <out>

Reads private files only; rows carry anonymous ids. The two formulas below were fixed before the run.
"""
import ctypes, io, json, os, random, subprocess, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import repack_recreate as R

MIB = 1 << 20
CONST = 16 * MIB     # program, histograms, entropy tables
PACK, UNPACK = 1024 * MIB, 256 * MIB


def pack_need(r, buffer=None):
    """From the parsed picture alone: input, output, a copy of its metadata, coefficients, words."""
    need = 2 * r["nonzero"] + 3 * r["blocks"] + 4096
    words = r["words"] if need <= r["words"] else 11 * need // 5       # the library grows the table by 1.2
    return 2 * r["size"] + (buffer or r["size"]) + 131 * r["blocks"] + 8 * (words + 3 * r["blocks"] + 128) + CONST


def unpack_need(r): return r["packed"] + 2 * r["size"] + 131 * r["blocks"] + CONST


def step(exe, *args):
    p = subprocess.Popen([exe, *map(str, args)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=0x4000)
    if not R.TOOLS["assign"](R.TOOLS["job"], int(p._handle)): p.kill(); p.communicate(); raise OSError("no memory cap")
    try: text, _ = p.communicate(timeout=300)
    except subprocess.TimeoutExpired: p.kill(); p.communicate(); return {"exit": "timeout"}
    return {"exit": p.returncode & 0xFFFFFFFF, **(json.loads(text) if p.returncode in (0, 3) else {})}


def cap_works():
    code = "import sys\ntry: bytearray(3 << 30)\nexcept MemoryError: sys.exit(7)\n"
    p = subprocess.Popen([sys.executable, "-I", "-c", "input();" + "exec(%r)" % code], stdin=subprocess.PIPE)
    assert R.TOOLS["assign"](R.TOOLS["job"], int(p._handle)); p.communicate(b"\n"); return p.returncode == 7


def odd():
    """Pictures made to be awkward."""
    import numpy as np
    from PIL import Image
    g = np.random.Generator(np.random.PCG64(20261228))
    def jpg(a, mode="RGB", **k):
        b = io.BytesIO(); Image.fromarray(a, mode).save(b, "JPEG", **k); return b.getvalue()
    noise = lambda h, w, c=3: g.integers(0, 256, (h, w, c), np.uint8)
    n24 = noise(4000, 6000)
    yield "noise-24mp-q100-444", jpg(n24, quality=100, subsampling=0)
    yield "noise-24mp-q100-420", jpg(n24, quality=100, subsampling=2)
    yield "noise-24mp-q30-444", jpg(n24, quality=30, subsampling=0)
    y, x = np.mgrid[0:9000, 0:12000]
    yield "smooth-108mp-444", jpg(np.stack([(x // 50) % 256, (y // 40) % 256, ((x + y) // 90) % 256], 2).astype(np.uint8), quality=90, subsampling=0)
    a = noise(4000, 4000); a[:, (np.arange(4000) // 8) % 5 == 0] = 128
    yield "detail-off-the-sample", jpg(a, quality=100, subsampling=0)
    m = noise(3000, 4000)
    yield "progressive", jpg(m, quality=95, progressive=True)
    yield "gray", jpg(m[:, :, 0], "L", quality=95)
    yield "cmyk", jpg(noise(2000, 3000, 4), "CMYK", quality=95)
    yield "restart", jpg(m, quality=95, restart_marker_blocks=1)
    base = jpg(m, quality=80)
    yield "tail-8mb", base + g.bytes(8_000_000)
    seg = b"".join(b"\xff\xe5\xff\xff" + g.bytes(65533) for _ in range(120))
    yield "metadata-8mb", base[:2] + seg + base[2:]
    yield "tiny", jpg(noise(16, 16), quality=90)


def one(exe, tmp, name, group, buf):
    src, brn, back = tmp / "in", tmp / "brn", tmp / "back"
    src.write_bytes(buf); r = {"id": name, "group": group, "size": len(buf)}
    for f in (brn, back): f.unlink(missing_ok=True)
    if group == "odd": r["api"] = step(exe, "api", src, brn); brn.unlink(missing_ok=True)
    e = r["tight"] = step(exe, "tight", src, brn)
    r |= {k: e[k] for k in ("blocks", "nonzero", "words") if k in e}
    if e["exit"] == 0:
        r["packed"] = brn.stat().st_size; r["dec"] = step(exe, "dec", brn, back, len(buf))
        r["same"] = r["dec"]["exit"] == 0 and back.read_bytes() == buf
    return r


def run(pick, exe, tmp, out):
    R.MEMORY = 2048 * MIB; R.make_job(); assert cap_works(), "the memory cap does not hold"; print("cap holds", flush=True)
    tmp.mkdir(parents=True, exist_ok=True); rows = json.loads(pick.read_text("utf-8"))
    with (out / "runs.jsonl").open("w", newline="\n") as log:
        def put(r): log.write(json.dumps(r) + "\n"); log.flush()
        for name, buf in odd(): put(one(exe, tmp, name, "odd", buf))
        for row in rows:
            try: buf = R.load(row)
            except (OSError, R.A.Unusable): put({"id": row["id"], "group": "pc", "gone": True}); continue
            put(one(exe, tmp, row["id"], "pc", buf))
    for f in tmp.iterdir(): f.unlink()


def report(out):
    S = [json.loads(x) for x in (out / "runs.jsonl").open()]
    print("gone", sum("gone" in r for r in S)); S = [r for r in S if "gone" not in r]
    for g in ("odd", "pc"):
        q = [r for r in S if r["group"] == g]; ok = [r for r in q if r["tight"]["exit"] == 0]; P = [r for r in q if "commit" in r["tight"]]
        print(f"\n{g}: {len(q)} files, {sum(r['size'] for r in q)/MIB:.0f} MiB; packed {len(ok)}, restored wrong {sum(not r['same'] for r in ok)}, exits {sorted({str(r['tight']['exit']) for r in q})}")
        for what, need, got in (("pack", pack_need, lambda r: r["tight"]["commit"]), ("restore", unpack_need, lambda r: r.get("dec", {}).get("commit"))):
            v = sorted((need(r) - got(r), need(r) / got(r), r["id"], got(r)) for r in (P if what == "pack" else ok) if got(r))
            print(f"  {what}: under-estimated {sum(d < 0 for d, *_ in v)}; estimate minus real {v[0][0]/MIB:.1f} to {v[-1][0]/MIB:.1f} MiB; median ratio {sorted(x[1] for x in v)[len(v)//2]:.2f}; largest real {max(x[3] for x in v)/MIB:.0f} MiB")
        fit = [r for r in ok if pack_need(r) <= PACK and unpack_need(r) <= UNPACK]; size = sum(r["size"] for r in q)
        print(f"  within 1 GiB / 256 MiB: {len(fit)} files, {sum(r['size'] for r in fit)/size:.2%} of bytes; saves {sum(max(0, r['size']-r['packed']) for r in fit)/size:.2%}")
        for r in q:
            if g == "odd" or r not in fit and r["size"] > 4 * MIB or r["tight"]["exit"]:
                a = r.get("api", {}).get("commit", 0) / MIB; t = r["tight"]
                print(f"    {r['id']}: {r['size']/MIB:.1f} MiB, exit {t['exit']}, api {a:.0f}, tight {t.get('commit', 0)/MIB:.0f}, need {pack_need(r)/MIB if 'blocks' in r else 0:.0f}, restore {r.get('dec', {}).get('commit', 0)/MIB:.0f} need {unpack_need(r)/MIB if 'packed' in r else 0:.0f}")


if __name__ == "__main__":
    a = sys.argv
    run(Path(a[2]), a[3], Path(a[4]), Path(a[5])) if a[1] == "run" else report(Path(a[2]))
