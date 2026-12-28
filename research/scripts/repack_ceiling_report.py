# SPDX-License-Identifier: GPL-3.0-or-later
"""Read 20261228-repack-ceiling-main-001 and apply the rules fixed in its record.md."""
import json, sys
from collections import Counter, defaultdict
from pathlib import Path

E = Path(sys.argv[1]); MIB = 1 << 20
read = lambda n: [json.loads(l) for l in (E / n).open(encoding="utf-8")]
disk = json.loads((E / "sample-summary.json").read_text("utf-8"))["disk_bytes"]
TIERS = ("smallest", "medium", "faster", "fastest"); res = {}

# A1
rows = read("ceiling.jsonl")
def saved(rs, tier): return sum(r["size"] - min(r["size"], r["repack"][tier]) if "repack" in r else 0 for r in rs) / sum(r["size"] for r in rs)
print("## A1\n| format | files | MiB | unusable | exact zlib | " + " | ".join(TIERS) + " | direct smallest | half a / b |\n" + "|---" * 11 + "|")
for f in ("zip", "gzip", "png"):
    g = [r for r in rows if r["format"] == f]; ok = [r for r in g if "repack" in r]; size = sum(r["size"] for r in g)
    t = sum(r["exact_tested"] for r in ok); s = {k: saved(g, k) for k in TIERS}
    direct = sum(r["size"] - min(r["size"], r.get("direct_smallest", r["size"])) for r in g) / size
    h = [saved([r for r in g if r["half"] == x], "smallest") for x in "ab"]
    res[f] = s | {"direct": direct, "a": h[0], "b": h[1]}
    left = sum(sum(r["skipped"].values()) for r in ok)
    print(f"| {f} | {len(g)} | {size/MIB:.0f} | {len(g)-len(ok)} files, {left/MIB:.1f} MiB streams | {sum(r['exact_same'] for r in ok)/t:.1%} of {t/MIB:.0f} MiB | "
          + " | ".join(f"{s[k]:.1%}" for k in TIERS) + f" | {direct:.1%} | {h[0]:.1%} / {h[1]:.1%} |")
D = sum(disk[f] for f in ("zip", "gzip", "png"))
for k in (*TIERS, "direct", "a", "b"): print(f"weighted {k}: {sum(res[f][k]*disk[f] for f in ('zip','gzip','png'))/D:.2%}")
ext = defaultdict(list)
for r in rows: ext[r["format"], r["ext"]].append(r)
for k, g in sorted(ext.items(), key=lambda x: -sum(r["size"] for r in x[1])):
    print(*k, len(g), f"{sum(r['size'] for r in g)/MIB:.1f} MiB smallest {saved(g,'smallest'):.1%} medium {saved(g,'medium'):.1%} skipped", sum((Counter(r.get("skipped", {})) for r in g), Counter()).most_common(3))
print("errors", Counter(r["error"] for r in rows if "error" in r))
for f in ("zip", "gzip", "png"):
    g = sorted((r for r in rows if r["format"] == f), key=lambda r: -r["size"])
    print(f, "without the 10 largest: smallest", f"{saved(g[10:], 'smallest'):.1%}", " files that save >=10%:", sum(1 for r in g if "repack" in r and r["repack"]["smallest"] <= .9 * r["size"]), "/", len(g))

# A2
t = [r for r in read("trial.jsonl") if "full" in r]; kept = read("kept.jsonl")
kb = sum(k["bytes"] for k in kept); formats = sorted({r["format"] for r in t})
print("\n## A2 formats", len(formats), "not sampled", sorted(set(disk) - set(formats) - {"<kept>"}))
def score(rs, tier, seg, pct):
    base = sum(k["full"][tier][1] for k in kept) / kb * disk["<kept>"]; got = full = cost = 0
    for f in formats:
        g = [r for r in rs if r["format"] == f]
        if not g: continue
        w = disk[f] / sum(r["size"] for r in g)
        for r in g:
            n, sec = r["full"][tier]; raw, out, ts = r["trial"][str(seg)]; pick = out * 100 <= raw * (100 - pct)
            full += w * (r["size"] - n); cost += w * ts
            if pick: got += w * (r["size"] - n); cost += w * sec
    return got / full, cost / base, full, got
best = None
for half in "ab":
    rs = [r for r in t if r["half"] == half]
    print(f"half {half}: medium\n| segment | threshold | captured | extra time | pass |\n|---|---|---|---|---|")
    for seg in (64, 256):
        for pct in (3, 5, 10):
            c, x, full, got = score(rs, "medium", seg, pct); ok = c >= .5 and x <= .03
            print(f"| {seg} KiB | {pct}% | {c:.1%} | {x:.2%} | {ok} | full saves {full/2**30:.2f} GiB, trial {got/2**30:.2f}")
            if half == "a" and ok and (best is None or (c, -x) > best[0]): best = ((c, -x), seg, pct)
print("chosen on a:", best)
if best:
    for tier in ("medium", "faster", "fastest"): print(tier, "on b:", "captured {:.1%} extra {:.2%}".format(*score([r for r in t if r["half"] == "b"], tier, *best[1:])[:2]))
print("per format, medium: full saves | files"); 
for f in formats:
    g = [r for r in t if r["format"] == f]; s = sum(r["size"] for r in g)
    p = lambda seg, pct: sum(r["size"] - r["full"]["medium"][0] for r in g if r["trial"][str(seg)][1] * 100 <= r["trial"][str(seg)][0] * (100 - pct)) / s
    print(f"{f:6} {len(g):5} {s/MIB:7.1f} MiB disk {disk[f]/2**30:6.2f} GiB full {(s-sum(r['full']['medium'][0] for r in g))/s:7.2%}  64/3 {p(64,3):6.2%} 64/10 {p(64,10):6.2%} 256/3 {p(256,3):6.2%} 256/10 {p(256,10):6.2%}")
if (E / "solid.jsonl").exists():
    print("\n## solid")
    for r in read("solid.jsonl"): print(r)
