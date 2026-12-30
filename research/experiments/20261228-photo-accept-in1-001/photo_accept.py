"""Acceptance of egg/photos@1 on unseen photos (design draft section 8). python3 -I photo_accept.py <seedarc> <photos> <new work dir> <results> <rounds>
The lines, fixed before the run and judged on the whole set: at least 15% smaller than medium; median single-thread
extract at 5 MB/s or more; nothing restored wrong; no crash; packing within its memory budget; decoding within
512 MiB (+64 MiB for the program); the same bytes with 1, 2 and 4 threads. The folders are listed, not judged."""
import hashlib, json, os, pathlib, shutil, statistics, subprocess, sys, time
exe, src, work, res, rounds = str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3]).resolve(), pathlib.Path(sys.argv[4]), int(sys.argv[5])
PACK, DECODE, SLACK = 1536 << 20, 512 << 20, 64 << 20
(work / "in").mkdir(parents=True); bad = []; rows = []
files = sorted((p for p in src.rglob("*.jpg")), key=lambda p: p.relative_to(src).as_posix())
sums = {}
for i, p in enumerate(files):
    n = p.relative_to(src).as_posix(); q = work / "in" / n; q.parent.mkdir(parents=True, exist_ok=True)
    d = p.read_bytes(); q.write_bytes(d); sums[n] = (hashlib.sha256(d).hexdigest(), len(d)); os.utime(q, ns=(1_700_000_000_123_456_700 + i * 10**9,) * 2)
listed = dict(reversed(l.split("  ", 1)) for l in (src / "SHA256SUMS").read_text().splitlines())
assert listed == {n: s[0] for n, s in sums.items()}, "the photos differ from their list"
def run(what, *a):
    log = work / "err.txt"; t = time.perf_counter()
    with open(log, "wb") as e:
        p = subprocess.Popen([exe, *map(str, a)], stdout=subprocess.DEVNULL, stderr=e)
        if hasattr(os, "wait4"): _, st, u = os.wait4(p.pid, 0); code, peak = os.waitstatus_to_exitcode(st), u.ru_maxrss << 10
        else: code, peak = p.wait(), 0
    dt = time.perf_counter() - t
    row = {"what": what, "code": code, "seconds": round(dt, 3), "peak": peak}; rows.append(row)
    if code: bad.append(f"{what}: exit {code}: {log.read_text(errors='replace')[-300:]}")
    return row
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest() if p.exists() else "none"
groups = {"all": ""} | {g: g for g in sorted({n.split("/")[0] for n in sums})}
summary = {}
for g, sub in groups.items():
    want = {(n[len(sub) + 1:] if sub else n): s for n, s in sums.items() if not sub or n.startswith(sub + "/")}
    raw = sum(s[1] for s in want.values()); a, m = work / f"{g}-egg.sarc", work / f"{g}-medium.sarc"; here = work / "in" / sub
    egg = ["compress", here, "--format", "sarc2", "--recipe", "egg/photos@1"]
    pk = run(f"{g} pack egg", *egg, "-o", a, "--jobs", 1, "--memory-budget", PACK)
    if pk["peak"] > PACK: bad.append(f"{g}: packing used {pk['peak'] >> 20} MiB")
    md = run(f"{g} pack medium", "compress", here, "-o", m, "--format", "sarc2", "--tier", "medium", "--jobs", 4)
    if pk["code"] or md["code"]: continue
    if g == "all":
        for j in (2, 4):
            b = work / f"all-{j}.sarc"; run(f"all pack egg jobs {j}", *egg, "-o", b, "--jobs", j)
            if sha(b) != sha(a): bad.append(f"jobs {j} gives other bytes")
            b.unlink(missing_ok=True)
    ex = []; ve = []
    for r in range(rounds):
        out = work / "out"; x = run(f"{g} extract {r + 1}", "extract", a, "-o", out, "--jobs", 1); ex.append(x)
        got = {p.relative_to(out).as_posix(): (hashlib.sha256(p.read_bytes()).hexdigest(), p.stat().st_size) for p in out.rglob("*") if p.is_file()}
        wrong = sum(got.get(n) != s for n, s in want.items()) + len(got.keys() - want.keys())
        if wrong: bad.append(f"{g} round {r + 1}: {wrong} files wrong")
        shutil.rmtree(out, ignore_errors=True); ve.append(run(f"{g} verify {r + 1}", "verify", a, "--jobs", 1))
    peak = max(x["peak"] for x in ex + ve)
    if peak > DECODE + SLACK: bad.append(f"{g}: decoding used {peak >> 20} MiB")
    mb = lambda x: round(raw / 1e6 / x["seconds"], 2)
    summary[g] = {"files": len(want), "raw": raw, "egg": a.stat().st_size, "medium": m.stat().st_size, "smaller_pct": round((1 - a.stat().st_size / m.stat().st_size) * 100, 2),
                  "pack_mb_s": mb(pk), "extract_mb_s": [mb(x) for x in ex], "extract_median": statistics.median(map(mb, ex)), "verify_median": statistics.median(map(mb, ve)),
                  "pack_peak_mib": pk["peak"] >> 20, "decode_peak_mib": peak >> 20, "sha256": sha(a), "medium_sha256": sha(m)}
    print(g, json.dumps(summary[g]), flush=True)
    a.unlink(); m.unlink()
one = []; (work / "one").mkdir()
for n, s in sums.items(): # each photo alone, listed only: how many gain nothing
    f = work / "one" / "x.jpg"; f.write_bytes((work / "in" / n).read_bytes()); a = work / "one.sarc"
    if run(f"single {n}", "compress", work / "one", "-o", a, "--format", "sarc2", "--recipe", "egg/photos@1", "--jobs", 1)["code"] == 0:
        one.append((n, s[1], a.stat().st_size)); a.unlink()
gain = {g: sorted(round((1 - c / b) * 100, 1) for n, b, c in one if not sub or n.startswith(sub + "/")) for g, sub in groups.items()}
for g, v in gain.items(): print("alone", g, "photos", len(v), "saved % min/median/max", v[0], statistics.median(v), v[-1], "| gained nothing:", sum(x <= 0.5 for x in v), flush=True)
al = summary.get("all")
judged = {"15% smaller than medium": bool(al) and al["smaller_pct"] >= 15, "extract 5 MB/s": bool(al) and al["extract_median"] >= 5, "nothing wrong, no crash, memory, same bytes": not bad}
(res / "accept.json").write_text(json.dumps({"summary": summary, "alone": one, "problems": bad, "judged": judged, "runs": rows}, indent=1))
for k, v in judged.items(): print("PASS" if v else "FAIL", k)
for b in bad: print("PROBLEM", b)
sys.exit(0 if all(judged.values()) else 3)
