"""Exploratory, not part of the fixed rules: time cost, and ZIP re-weighted by extension. python extra.py <scan.jsonl>, in this folder."""
import json, os, sys
from collections import Counter, defaultdict
rd = lambda n: [json.loads(l) for l in open(n, encoding="utf-8")]
R, K = rd("ceiling.jsonl"), rd("kept.jsonl"); D = json.load(open("sample-summary.json"))["disk_bytes"]
known = {".zip", ".zipx", ".pptx", ".docx", ".xlsx", ".jar", ".apk", ".whl", ".aar", ".xpi", ".gz", ".tgz", ".png"}
for t in ("medium", "faster", "fastest"):
    kept = sum(k["full"][t][1] for k in K) / sum(k["bytes"] for k in K) * D["<kept>"]; tot = 0
    for f in ("zip", "gzip", "png"):
        g = [r for r in R if r["format"] == f]; s = sum(r["size"] for r in g)
        sec = sum(r["seconds"][t] for r in g) / s * D[f]; tot += sec
        print(t, f, f"unpacked x{sum(r['unpacked'] for r in g)/s:.1f}, recompressing adds {sec/kept:.1%} to the time of the rest")
    print(t, f"together {tot/kept:.1%}")
ext = Counter()
for l in open(sys.argv[1], encoding="utf-8"):
    d = json.loads(l)
    if d["format"] == "zip" and d["payload"] == "compressed" and not d["limited"]:
        e = os.path.splitext(d["path"])[1].lower(); ext[e if e in known else "other"] += d["size"]
G = defaultdict(list)
for r in R:
    if r["format"] == "zip": G[r["ext"]].append(r)
got = tot = 0
for e, b in ext.items():
    g = G.get(e)
    if not g: print("zip", e, "not sampled", b >> 20, "MiB"); tot += b; continue
    p = sum(r["size"] - min(r["size"], r["repack"]["smallest"]) for r in g) / sum(r["size"] for r in g); got += b * p; tot += b
print(f"zip re-weighted by extension: smallest {got/tot:.1%}")
o = {f: sum(r["size"] - min(r["size"], r["repack"]["smallest"]) for r in R if r["format"] == f) / sum(r["size"] for r in R if r["format"] == f) for f in ("gzip", "png")}
s = got + sum(o[f] * D[f] for f in o); print(f"three formats {s/sum(D[f] for f in ('zip','gzip','png')):.1%}, {s/2**30:.1f} GiB, {s/sum(D.values()):.2%} of the scan")
n = Counter()
for r in R: n[r["format"]] += r["unpacked"] > 20 * r["size"]
print("files that grow more than 20 times", dict(n))
