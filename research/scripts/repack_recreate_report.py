# SPDX-License-Identifier: GPL-3.0-or-later
"""Report of V2-F6 stage B. usage: repack_recreate_report.py <experiment dir>"""
import json, sys
from collections import Counter, defaultdict
from pathlib import Path

E = Path(sys.argv[1]); MIB = 1 << 20
DISK = {"zip": 31200, "gzip": 5764, "png": 4829}      # MiB found by the DEV-073 scan
def read(n): return [json.loads(l) for l in (E / n).open(encoding="utf-8")] if (E / n).exists() else []
def halves(rows): return (("all", rows), ("a", [r for r in rows if r["half"] == "a"]), ("b", [r for r in rows if r["half"] == "b"]))
def q(v, p): v = sorted(v); return v[min(len(v) - 1, int(p * len(v)))] if v else 0

J = read("jpeg.jsonl"); good = [r for r in J if "error" not in r]
print("## JPEG", len(J), "files,", Counter(r["error"] for r in J if "error" in r), "progressive", sum(r["sof"] == 194 for r in good))
for lib in ("lepton", "brunsli"):
    for name, g in (*halves(good), ("<100 KiB", [r for r in good if r["size"] < 102400]), (">=100 KiB", [r for r in good if r["size"] >= 102400]),
                    ("progressive", [r for r in good if r["sof"] == 194])):
        if not g: continue
        size = sum(r["size"] for r in g); ok = [r for r in g if r[lib]["ok"]]; os = sum(r["size"] for r in ok)
        new = sum(min(r["size"], r[lib]["packed"]) if r[lib]["ok"] else r["size"] for r in g)
        enc = sum(r[lib]["enc"].get("ms", 0) for r in g) / 1e3; dec = sum(r[lib]["dec"]["ms"] for r in ok) / 1e3
        mem = [r[lib]["dec"]["peak"] for r in ok]
        print(f"{lib:8} {name:12} {len(g):4} files {size/MIB:6.1f} MiB  saves {1-new/size:6.2%}  taken {os/size:6.1%}  "
              f"enc {size/1e6/enc:5.1f} MB/s  dec {os/1e6/max(dec,1e-9):5.1f} MB/s  dec peak median {q(mem,.5):.0f} p99 {q(mem,.99):.0f} max {max(mem, default=0):.0f} MiB, over 256: {sum(m > 256 for m in mem)}")
    print(f"{lib}: refused", Counter(r[lib]["enc"].get("error") for r in good if "error" in r[lib]["enc"]), "| decoder errors", Counter(r[lib]["dec"].get("error") for r in good if "error" in r[lib].get("dec", {})),
          "| wrong bytes", sum(1 for r in good if "packed" in r[lib] and not r[lib]["ok"]))
    b = [r for r in good if r[lib]["ok"]]; save = sum(r["size"] - r[lib]["packed"] for r in b) / MIB; s = sum(r[lib]["enc"]["ms"] + r[lib]["dec"]["ms"] for r in b) / 1e3
    print(f"{lib}: {s/save:.2f} s per MiB saved (encode and check)")

D = read("deflate.jsonl"); good = [r for r in D if "error" not in r]
if not D: sys.exit()
print("\n## DEFLATE", len(D), "files,", Counter((r["format"], r["error"]) for r in D if "error" in r))
TIERS = ("smallest", "medium", "faster", "fastest")
def packed(r, t, cap=None):
    if "codec" not in r or (cap and r["preflate-rs"].get("dec", {}).get("peak", 0) > cap): return r["size"], False
    n = r["codec"][t][0] + r["extra"]; return (n, True) if n < r["size"] else (r["size"], False)
def stats(g, t, cap=None):
    size = sum(r["size"] for r in g); new = work = restore = took = 0
    for r in g:
        n, used = packed(r, t, cap); new += n; P = r["preflate-rs"] if "preflate-rs" in r else {}
        work += (P.get("enc", {}).get("ms", 0) + P.get("dec", {}).get("ms", 0) + sum(r.get("codec", {}).get(t, [0, 0, 0])[1:])) / 1e3
        if used: took += r["size"]; restore += (P["dec"]["ms"] + r["codec"][t][2]) / 1e3
    return size, new, work, restore, took
for half in ("all", "a", "b"):
    rows = D if half == "all" else [r for r in D if r["half"] == half]
    print(f"\nhalf {half}\n| tier | " + " | ".join(DISK) + " | weighted | restore MB/s zip/gzip/png | weighted restore MB/s | s per MiB saved | with 256 MiB cap |\n" + "|---" * 9 + "|")
    for t in TIERS:
        S = {f: stats([r for r in rows if r["format"] == f], t) for f in DISK}; C = {f: stats([r for r in rows if r["format"] == f], t, 256) for f in DISK}
        W = sum(DISK.values()); sv = {f: 1 - S[f][1] / S[f][0] for f in DISK}
        sp = {f: S[f][4] / 1e6 / max(S[f][3], 1e-9) for f in DISK}
        tk = {f: DISK[f] * S[f][4] / S[f][0] for f in DISK}; ws = sum(tk.values()) / sum(tk[f] / sp[f] for f in DISK if tk[f])
        cost = sum(DISK[f] * S[f][2] / (S[f][0] / MIB) for f in DISK) / sum(DISK[f] * sv[f] for f in DISK)
        print(f"| {t} | " + " | ".join(f"{sv[f]:.1%}" for f in DISK) + f" | **{sum(DISK[f]*sv[f] for f in DISK)/W:.1%}** | " + " / ".join(f"{sp[f]:.0f}" for f in DISK)
              + f" | {ws:.0f} | {cost:.2f} | {sum(DISK[f]*(1-C[f][1]/C[f][0]) for f in DISK)/W:.1%} |")
print()
for lib in ("preflate-rs", "preflate-cpp"):
    for f in DISK:
        g = [r for r in good if r["format"] == f and lib in r]
        if not g: continue
        b = sum(r["deflate_bytes"] for r in g); P = [r[lib] for r in g]
        ok = sum(p.get("bytes_ok", 0) for p in P); why = sum((Counter(p["why"]) for p in P), Counter()); mem = [p["dec"]["peak"] for p in P if "peak" in p.get("dec", {})]
        enc = sum(p["enc"].get("ms", 0) for p in P) / 1e3; dec = sum(p.get("dec", {}).get("ms", 0) for p in P) / 1e3; c = sum(p.get("corrections", 0) for p in P)
        print(f"{lib} {f}: bytes taken {ok/b:.1%}, streams {sum(p.get('streams_ok',0) for p in P)}/{sum(r['streams'] for r in g)}, corrections {c/ok:.2%} of the packed bytes, enc {b/1e6/enc:.0f} MB/s dec {ok/1e6/dec:.0f} MB/s (packed) {sum(p.get('plain',0) for p in P)/1e6/dec:.0f} MB/s (plain), "
              f"dec peak median {q(mem,.5):.0f} p99 {q(mem,.99):.0f} max {max(mem,default=0):.0f} over 256: {sum(m>256 for m in mem)}; refused {dict(why)}, whole-file errors {Counter(p['enc'].get('error') for p in P if 'error' in p['enc'])} {Counter(p['dec'].get('error') for p in P if 'error' in p.get('dec',{}))}, wrong {sum(p['mismatch'] for p in P)}")
X = defaultdict(list)
for r in D: X[r["format"], r["ext"]].append(r)
print("\nby extension, medium:")
for k, g in sorted(X.items(), key=lambda x: -sum(r["size"] for r in x[1])):
    s = stats(g, "medium"); print(" ", *k, len(g), f"{s[0]/MIB:.1f} MiB saves {1-s[1]/s[0]:.1%}, {s[2]/max((s[0]-s[1])/MIB,1e-9):.1f} s per MiB saved")
print("\nmedium, files by what they save:")
for lo, hi in ((.5, 1.01), (.2, .5), (.1, .2), (.02, .1), (1e-9, .02), (-1, 1e-9)):
    g = [r for r in D if lo <= 1 - packed(r, "medium")[0] / r["size"] < hi]; s = stats(g, "medium")
    print(f"  {max(lo,0):.0%}-{min(hi,1):.0%}: {len(g)} files, {s[0]/MIB:.0f} MiB, saves {(s[0]-s[1])/MIB:.1f} MiB, {s[2]:.0f} s")
O = read("odd.jsonl")
if O:
    print("\n## odd input")
    for lib in ("lepton", "brunsli", "preflate-rs", "preflate-cpp"):
        g = [r for r in O if r.get("lib") == lib]
        print(lib, len(g), "files; not accepted", {r["file"]: r["enc"]["error"] for r in g if "error" in r["enc"]}, "| wrong or failed", [(r["file"], r["dec"].get("error")) for r in g if r.get("ok") is False],
              "| damaged input", dict(sum((Counter(r["damaged-enc"]) for r in g), Counter())), "| damaged records", dict(sum((Counter(r.get("damaged-dec", {})) for r in g), Counter())))
    print("no streams:", [r["file"] + " " + r["error"] for r in O if "lib" not in r])

# Exploratory, written after the main results were seen.
S = read("speed.jsonl")
if S:
    print("\n## JPEG alone on the machine: MB/s of original file, best and median of 3 rounds,", len({r["id"] for r in S}), "files of 1 MiB or more")
    for lib in ("lepton", "lepton-v3", "brunsli"):
        for k in ("enc", "dec"):
            v = []
            for n in range(3):
                g = [r for r in S if r["lib"] == lib and r["round"] == n]; v.append(sum(r["size"] for r in g) / 1e3 / sum(r[k]["ms"] for r in g))
            print(f"{lib:10} {k} best {max(v):.1f} median {sorted(v)[1]:.1f}")
        print(f"{lib:10} wrong {sum(not r['ok'] for r in S if r['lib'] == lib)} size {sum(r['packed'] for r in S if r['lib'] == lib and r['round'] == 0)/sum(r['size'] for r in S if r['lib'] == lib and r['round'] == 0):.4f}")
C = {r["id"]: r for r in read("chunked.jsonl")}
if C:
    print("\n## preflate-rs in pieces, no effort limit:", len(C), "files, refused", dict(sum((Counter(r.get("why", {})) for r in C.values()), Counter())),
          "| step errors", Counter(r[s]["error"] for r in C.values() for s in ("enc", "dec") if "error" in r.get(s, {})), "| wrong", sum(r.get("mismatch", 0) for r in C.values()))
    for f in DISK:
        g = [r for r in C.values() if r["format"] == f and "enc" in r]; mem = [r["dec"]["peak"] for r in g if "dec" in r]; me = [r["enc"]["peak"] for r in g]
        print(f"{f}: bytes taken {sum(r.get('bytes_ok',0) for r in g)/sum(r.get('deflate_bytes', 0) for r in g):.1%}, dec peak p99 {q(mem,.99):.0f} max {max(mem):.0f} over 256: {sum(m>256 for m in mem)}, enc peak max {max(me):.0f}, "
              f"dec {sum(r.get('bytes_ok',0) for r in g)/1e3/sum(r['dec']['ms'] for r in g if 'dec' in r):.0f} MB/s packed, enc {sum(r.get('bytes_ok',0) for r in g)/1e3/sum(r['enc'].get('ms',0) for r in g):.0f}")
    print("\n| tier | half | zip | gzip | png | weighted | s per MiB saved | restore MB/s |\n|---|---|---|---|---|---|---|---|")
    for t in TIERS[1:]:
        for half in ("ab", "a", "b"):
            sv, cost, sp = {}, {}, {}
            for f in DISK:
                size = new = work = took = rest = 0
                for r in (r for r in D if r["format"] == f and r["half"] in half):
                    c = C.get(r["id"], {}); size += r["size"]; n = r["size"]
                    if "codec" in c: z = c["codec"][t]; n = z[0] + c["extra"]
                    elif "codec" in r and "dec" in c and c.get("bytes_ok") == r["preflate-rs"]["bytes_ok"]: z = r["codec"][t]; n = z[0] + c["extra"]
                    elif "codec" in r: z = r["codec"][t]; n = z[0] + r["extra"]
                    else: z = (0, 0, 0)
                    work += (c.get("enc", {}).get("ms", 0) + c.get("dec", {}).get("ms", 0) + z[1] + z[2]) / 1e3
                    if n < r["size"]: new += n; took += r["size"]; rest += (c.get("dec", r.get("preflate-rs", {}).get("dec", {})).get("ms", 0) + z[2]) / 1e3
                    else: new += r["size"]
                sv[f] = 1 - new / size; cost[f] = work / (size / MIB); sp[f] = (took / size, took / 1e6 / rest)
            W = sum(DISK.values())
            print(f"| {t} | {half} | " + " | ".join(f"{sv[f]:.1%}" for f in DISK) + f" | **{sum(DISK[f]*sv[f] for f in DISK)/W:.1%}** | {sum(DISK[f]*cost[f] for f in DISK)/sum(DISK[f]*sv[f] for f in DISK):.2f} | {sum(DISK[f]*sp[f][0] for f in DISK)/sum(DISK[f]*sp[f][0]/sp[f][1] for f in DISK):.0f} |")
