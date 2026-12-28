# SPDX-License-Identifier: GPL-3.0-or-later
"""Two checks before ADR-0038, on this PC, one capped process at a time (synthetic pictures and the
private stage B sample; nothing leaves the PC).

  photo_egg_checks.py <jpeg.json> <brunsli_mem.exe> <tmp> <out.json> <GCC build> <Clang build>
"""
import hashlib, json, random, subprocess, sys
from collections import Counter
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import photo_egg_memory as M, repack_recreate as R

pick, exe, t, out, *others = [Path(x).resolve() for x in sys.argv[1:]]
R.MEMORY = 2048 << 20; R.make_job(); assert M.cap_works(); t.mkdir(exist_ok=True); result = {}
odd = {n: b for n, b in M.odd() if not n.startswith("smooth") and len(b) < 30 << 20}

# 1. What an output buffer that is too small does.
src, dst, back = t / "in", t / "o", t / "b"
for name in ("tiny", "gray", "metadata-8mb"):
    src.write_bytes(odd[name]); dst.unlink(missing_ok=True)
    full = M.step(exe, "api", src, dst); n = dst.stat().st_size; good = dst.read_bytes(); c = Counter(); lies = other = largest_lie = 0
    g = random.Random(name); sizes = sorted({*range(1, 64), *range(max(1, n - 40), n + 41), *(g.randrange(1, n + 1) for _ in range(120))})
    for s in sizes:
        dst.unlink(missing_ok=True); r = M.step(exe, "cut", src, dst, s); e = r["exit"]
        c["packed" if e == 0 else "refused" if e == 3 else f"crash {e:x}" if isinstance(e, int) else e] += 1
        if e == 0:
            back.unlink(missing_ok=True); d = M.step(exe, "dec", dst, back, len(odd[name])); wrong = d["exit"] != 0 or back.read_bytes() != odd[name]
            lies += wrong; largest_lie = max(largest_lie, s * wrong); other += not wrong and dst.read_bytes() != good
    result[f"cut {name}"] = {"needs": n, "tried": len(sizes), **c, "reported success, does not restore": lies, "largest such buffer": largest_lie, "restores, but not the bytes of the large buffer": other}
    print(name, result[f"cut {name}"], flush=True)
for f in (src, dst, back): f.unlink(missing_ok=True)

# 2. Three compilers on Windows: the same bytes? (WSL could not start on this day)
rows = json.loads(pick.read_text("utf-8")); random.Random(1).shuffle(rows)
rows = [r for r in rows if r["size"] > 1 << 20][:20] + [r for r in rows if r["size"] <= 1 << 20][:60]
win = {}
for n, b in [*odd.items(), *((r["id"], R.load(r)) for r in rows)]:
    (t / f"{n}.jpg").write_bytes(b); assert M.step(exe, "tight", t / f"{n}.jpg", t / f"{n}.win")["exit"] == 0
    win[n] = hashlib.sha256((t / f"{n}.win").read_bytes()).digest()
for label, exe2 in zip(("gcc", "clang"), others):
    same = [n for n in win if M.step(exe2, "tight", t / f"{n}.jpg", t / f"{n}.x")["exit"] == 0 and hashlib.sha256((t / f"{n}.x").read_bytes()).digest() == win[n]]
    result[f"msvc against {label}"] = {"files": len(win), "same bytes": len(same), "other": [n for n in win if n not in same]}; print(label, result[f"msvc against {label}"])
for f in t.iterdir(): f.unlink()
t.rmdir(); out.write_text(json.dumps(result, indent=1) + "\n", "utf-8", newline="\n")
