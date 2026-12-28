# SPDX-License-Identifier: GPL-3.0-or-later
"""V2-F6 stage C: JPEG repacking on public photos, timed on an idle Linux machine.

  repack_timing.py run <photos> <bin> <out> [--rounds 3]     writes <out>/runs.jsonl and parallel.jsonl
  repack_timing.py report <out>

One process per step, at most 1 GiB of address space each. Time is the library call alone as the tool
reports it; peak memory is the whole process. In "parallel" the time is the wall clock of the whole
group, process starts included, with 1, 2 and 4 restorers at once.
"""
import argparse, hashlib, json, os, statistics, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

LIBS = {"brunsli": ("repack_cpp", "benc", "bdec"), "lepton": ("repack_rs", "lenc", "ldec"), "lepton-v3": ("repack_rs_v3", "lenc", "ldec")}
MIB, CAP, LIMIT = 1 << 20, 1 << 30, 300


def step(tool, mode, src, dst):
    import resource
    dst.unlink(missing_ok=True)
    with tempfile.TemporaryFile() as o:
        p = subprocess.Popen(["timeout", "-k", "5", str(LIMIT), str(tool), mode, str(src), str(dst)], stdout=o, stderr=subprocess.DEVNULL,
                             preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_AS, (CAP, CAP)))
        _, status, use = os.wait4(p.pid, 0); p.returncode = os.waitstatus_to_exitcode(status)
        o.seek(0); text = o.read().decode("utf-8", "replace")
    r = {"exit": p.returncode, "peak": round(use.ru_maxrss / 1024, 1)}
    try: r |= json.loads(text)
    except ValueError: r["error"] = "no output"
    if p.returncode and "error" not in r: r["error"] = f"exit {p.returncode}"
    return r


def run(a):
    files = sorted(a.photos.glob("*.jpg")); a.out.mkdir(parents=True, exist_ok=True); assert files
    sha = {f: hashlib.sha256(f.read_bytes()).digest() for f in files}
    with tempfile.TemporaryDirectory(dir=a.out) as t, (a.out / "runs.jsonl").open("w", newline="\n") as log, (a.out / "parallel.jsonl").open("w", newline="\n") as par:
        t = Path(t); packed = {}
        for n in range(a.rounds):
            names = list(LIBS)[n % 3:] + list(LIBS)[:n % 3]                 # no library is always first
            for f in files:
                for lib in names:
                    tool, enc, dec = LIBS[lib]; z = t / f"{lib}-{f.stem}"; back = t / "back"
                    r = {"file": f.name, "size": f.stat().st_size, "lib": lib, "round": n, "enc": step(a.bin / tool, enc, f, z)}
                    if "error" not in r["enc"]:
                        r["packed"] = z.stat().st_size; r["dec"] = step(a.bin / tool, dec, z, back)
                        r["ok"] = "error" not in r["dec"] and hashlib.sha256(back.read_bytes()).digest() == sha[f]
                        if r["ok"]: packed[lib, f] = z
                    log.write(json.dumps(r) + "\n"); log.flush()
            print("round", n + 1, time.strftime("%H:%M:%S"), flush=True)
        for n in range(a.rounds):
            for lib, (tool, _, dec) in LIBS.items():
                for g in ("photo", "web"):
                    work = [(f, z) for (l, f), z in packed.items() if l == lib and f.name.startswith(g)]
                    if not work: continue
                    for k in (1, 2, 4):
                        def one(x, k=k):
                            d = t / f"p-{x[0].stem}"; r = step(a.bin / tool, dec, x[1], d); d.unlink(missing_ok=True); return "error" not in r
                        w = time.perf_counter()
                        with ThreadPoolExecutor(k) as pool: good = all(pool.map(one, work))
                        w = time.perf_counter() - w
                        par.write(json.dumps({"lib": lib, "group": g, "at_once": k, "round": n, "wall": w, "bytes": sum(f.stat().st_size for f, _ in work), "ok": good}) + "\n"); par.flush()
    print("done", time.strftime("%H:%M:%S"))


def report(a):
    R = [json.loads(x) for x in (a.out / "runs.jsonl").open()]; P = [json.loads(x) for x in (a.out / "parallel.jsonl").open()]
    rounds = sorted({r["round"] for r in R}); med = statistics.median
    print("| group | library | files | MiB | saves | saves, files over 256 MiB kept | taken | wrong | enc MB/s | dec MB/s (rounds) | dec peak median / max MiB | over 256 | s per MiB saved |")
    print("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for g in ("photo", "web"):
        for lib in LIBS:
            by = [[r for r in R if r["lib"] == lib and r["round"] == n and r["file"].startswith(g)] for n in rounds]; q = by[0]
            if not q: continue
            ok = [r for r in q if r.get("ok")]; size = sum(r["size"] for r in q)
            if not ok: print(f"| {g} | {lib} | {len(q)} | nothing taken |"); continue
            save = lambda k: sum(max(0, r["size"] - r["packed"]) for r in ok if k(r))
            speed = lambda s: [sum(r["size"] for r in b if r.get("ok")) / 1e6 / sum(r[s]["wall"] for r in b if r.get("ok")) for b in by]
            sec = med(sum(r["enc"]["wall"] + r["dec"]["wall"] for r in b if r.get("ok")) for b in by); peak = [r["dec"]["peak"] for r in ok]; d = speed("dec")
            over = lambda r: max(r["dec"]["peak"], 0) > 256
            print(f"| {g} | {lib} | {len(q)} | {size/MIB:.1f} | {save(lambda r: True)/size:.2%} | {save(lambda r: not over(r))/size:.2%} | {len(ok)} | {sum('packed' in r and not r['ok'] for b in by for r in b)} | "
                  f"{med(speed('enc')):.1f} | {med(d):.1f} ({', '.join(f'{x:.1f}' for x in d)}) | {med(peak):.0f} / {max(peak):.0f} | {sum(map(over, ok))} | {sec / max(save(lambda r: True) / MIB, 1e-9):.2f} |")
    print("\nrestoring several files at once, MB/s of original, median:")
    for g in ("photo", "web"):
        for lib in LIBS:
            v = [[p["bytes"] / 1e6 / p["wall"] for p in P if (p["lib"], p["group"], p["at_once"]) == (lib, g, k)] for k in (1, 2, 4)]
            if all(v): print(f"  {g:6} {lib:10}" + "".join(f"  {k} at once {med(x):6.1f}" for k, x in zip((1, 2, 4), v)))
    print("  failures", sum(not p["ok"] for p in P), "| step errors", sorted({(r["file"], r["lib"], r[s]["error"]) for r in R for s in ("enc", "dec") if "error" in r.get(s, {})}))


if __name__ == "__main__":
    p = argparse.ArgumentParser(); s = p.add_subparsers(dest="cmd", required=True)
    q = s.add_parser("run"); q.add_argument("photos", type=Path); q.add_argument("bin", type=Path); q.add_argument("out", type=Path); q.add_argument("--rounds", type=int, default=3)
    q = s.add_parser("report"); q.add_argument("out", type=Path)
    a = p.parse_args(); run(a) if a.cmd == "run" else report(a)
