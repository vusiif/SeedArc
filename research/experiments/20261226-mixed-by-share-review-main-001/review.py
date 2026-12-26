# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent recount of 20261225-mixed-by-share-neon-001 from its raw rows and frame tables.

Shares no code with mixed_by_share_{frames,analyze}.py. Usage: python -B review.py
"""
import json
import statistics as st
from math import prod
from pathlib import Path

HERE = Path(__file__).resolve().parent
DATA = HERE.parent / "20261225-mixed-by-share-neon-001/results/india"
rows = [json.loads(x) for x in (DATA / "raw.jsonl").read_text("utf-8").splitlines() if x.strip()]
frames = json.loads((DATA / "frames.json").read_text("utf-8"))
short = lambda m: m.split("/")[1].removesuffix("-sdk")
T = sorted({r["tree"] for r in rows})
M = ["zstd-9", "zstd-12", "zstd-13", "zstd-14", "zstd-15", "zstd-16", "zstd-17", "zstd-18",
     "lzma2-1", "lzma2-3", "lzma2-4", "lzma2-5"]
A = {(r["tree"], short(r["method"])): r for r in rows}
mean, geo = st.mean, lambda v: prod(v) ** (1 / len(v))

print("== 1 integrity")
assert len(rows) == 72 and len(A) == 72 and set(A) == {(t, m) for t in T for m in M}
assert all(r["ok"] and r["method"].endswith("/store") and r["format"] == "sarc2" for r in rows)
assert all(len(r["encode_s"]) == len(r["encode_cpu_s"]) == 2 for r in rows)
print("72 rows, all ok; jobs", {m: {A[t, m]["jobs"] for t in T} for m in ("zstd-15", "lzma2-5")},
      "reduced by memory", sum(r["jobs_reduced_by_memory"] for r in rows))
for k in ("encode_s", "encode_cpu_s", "decode_s"):
    s = sorted(((max(r[k]) / min(r[k]) - 1) * 100, r["tree"], short(r["method"])) for r in rows)
    print(f"two runs differ, {k}: median {st.median(x[0] for x in s):.1f} %, worst",
          [f"{a:.1f} % {b} {c}" for a, b, c in s[-3:]])
for t in T:
    fs = {short(m): v for m, v in frames[t].items()}
    assert set(fs) == {"zstd-9", "zstd-15", "lzma2-5"}
    shape = {tuple((f["raw"], f["group"]) for f in v["frames"]) for v in fs.values()}
    assert len(shape) == 1
    for m, v in fs.items():
        assert v["archive_bytes"] == A[t, m]["archive_bytes"], (t, m)
        assert sum(f["stored"] for f in v["frames"]) + v["index_bytes"] == v["archive_bytes"]
print("frame tables: same frames for the three recipes, sizes add up to the archives")

size = lambda t, m: A[t, m]["archive_bytes"]
wall = lambda t, m: min(A[t, m]["encode_s"])
cpu = lambda t, m: min(A[t, m]["encode_cpu_s"])

print("\n== 2 against zstd-15, mean over trees: size, wall, cpu, decode wall")
for m in M:
    r = lambda f: mean(f(t, m) / f(t, "zstd-15") for t in T)
    print(f"{m:8} {100 * (r(size) - 1):+6.2f} % {r(wall):6.3f} {r(cpu):6.3f} "
          f"{r(lambda t, m: min(A[t, m]['decode_s'])):5.2f}")

print("\n== 3 criterion 1: steps, at most 1.5 times and 3 %")
def step(a, b, f=wall):
    return mean(f(t, b) / f(t, a) for t in T), 100 * mean(1 - size(t, b) / size(t, a) for t in T)
for a, b in (("zstd-12", "zstd-15"), ("zstd-12", "zstd-13"), ("zstd-13", "zstd-14"), ("zstd-14", "zstd-15"),
             ("zstd-12", "zstd-14"), ("zstd-15", "lzma2-5"), ("zstd-15", "lzma2-4"), ("lzma2-4", "lzma2-5"),
             ("zstd-15", "zstd-16"), ("zstd-16", "lzma2-5"), ("zstd-16", "lzma2-4")):
    (w, s), (c, _) = step(a, b), step(a, b, cpu)
    print(f"{a:8} -> {b:8} wall {w:5.3f} cpu {c:5.3f} smaller {s:+6.2f} %  {'ok' if max(w, c) <= 1.5 and s <= 3 else 'too far'}")

print("\n== 4 criterion 2: mixing by share")
for label, axis, own_share, pool in (("as registered (cpu, linear in p)", cpu, False, M),
                                     ("wall", wall, False, M),
                                     ("linear in the bytes really given to B", cpu, True, M),
                                     ("only the recipes of the first plan", cpu, False,
                                      [m for m in M if m not in ("zstd-16", "zstd-17", "zstd-18", "lzma2-4")]),
                                     ("only the two ends and the axis of today", cpu, False,
                                      ["zstd-9", "zstd-12", "zstd-15", "lzma2-5"])):
    over, free, worst, n = 0, 0, -9.0, 0
    for t in T:
        fs = {short(m): v for m, v in frames[t].items()}
        for a, b in (("zstd-9", "zstd-15"), ("zstd-15", "lzma2-5")):
            for q in (1, 2, 3):
                total = in_b = stored = 0
                for i, (x, y) in enumerate(zip(fs[a]["frames"], fs[b]["frames"])):
                    use_b = (i + 1) * q // 4 != i * q // 4
                    total += x["raw"]
                    in_b += x["raw"] if use_b else 0
                    stored += y["stored"] if use_b else x["stored"]
                stored += max(fs[a]["index_bytes"], fs[b]["index_bytes"])
                w = in_b / total
                time = (1 - w) * axis(t, a) + w * axis(t, b)
                p = w if own_share else q / 4
                excess = 100 * (stored / ((1 - p) * size(t, a) + p * size(t, b)) - 1)
                worst, over, n = max(worst, excess), over + (excess > 1), n + 1
                free += not any(size(t, m) <= stored and axis(t, m) <= time for m in pool)
    print(f"{label:42} over 1 %: {over}/{n}, worst {worst:+.2f} %; not dominated {free}/{n} = {100 * free / n:.1f} %")

print("\n== 5 the rule of AXIS-001 for a point on the axes")
print("time at least 1.15 times, at least 0.5 % smaller, larger (> 0.1 %) on at most 10 % of trees, on none by > 1 %")
def rule(a, b):
    # geometric means, as axis_analyze.py has them
    w, s = geo([wall(t, b) / wall(t, a) for t in T]), 100 * (1 - geo([size(t, b) / size(t, a) for t in T]))
    grow = {t: 100 * (size(t, b) / size(t, a) - 1) for t in T}
    bad = {t: round(g, 2) for t, g in grow.items() if g > 0.1}
    ok = w >= 1.15 and s >= 0.5 and len(bad) <= 0.1 * len(T) and max(grow.values()) <= 1
    return ok, w, s, bad, [t for t in T if wall(t, b) < wall(t, a)]
for new, before, after in (("zstd-13", "zstd-12", "zstd-15"), ("zstd-14", "zstd-12", "zstd-15"),
                           ("lzma2-4", "zstd-15", "lzma2-5"), ("zstd-16", "zstd-15", "lzma2-5"),
                           ("zstd-17", "zstd-15", "lzma2-5"), ("zstd-18", "zstd-15", "lzma2-5")):
    for a, b in ((before, new), (new, after)):
        ok, w, s, bad, faster = rule(a, b)
        print(f"{new:8} {a:8}->{b:8} {'pass' if ok else 'FAIL'} wall {w:.3f} smaller {s:+.2f} % larger on {bad} faster on {faster}")
ok = rule("zstd-15", "lzma2-5")
print("today: zstd-15->lzma2-5", ok)

print("\n== 6 per tree, wall and size against zstd-15")
for t in T:
    print(f"{t:14}", *(f"{m} {wall(t, m) / wall(t, 'zstd-15'):.2f}x {100 * (size(t, m) / size(t, 'zstd-15') - 1):+.1f}%"
                       for m in ("zstd-12", "zstd-14", "zstd-16", "lzma2-4", "lzma2-5")), sep=" | ")
