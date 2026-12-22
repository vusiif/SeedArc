"""Cost of taking one file out of a SeedArc archive (GUI-006, step zero).

prepare: copies a fixed selection of a Qt installation and packs it with the five tiers.
measure: times `seedarc extract <archive> -o <new dir> <path>` for chosen files, one at a time.
"""
import argparse, concurrent.futures, hashlib, json, os, pathlib, shutil, statistics, subprocess, time

TIERS = ["smallest", "smaller", "medium", "faster", "fastest"]
LIMIT = 300 * 1024 * 1024


def prepare(a):
    src, work = pathlib.Path(a.qt), pathlib.Path(a.work)
    data = work / "data"
    if data.exists():
        raise SystemExit("data exists already")
    total, manifest = 0, []
    for top in ("include", "bin"):
        for p in sorted((src / top).rglob("*"), key=lambda p: p.as_posix().lower()):
            if not p.is_file():
                continue
            size = p.stat().st_size
            if total + size > LIMIT:
                continue
            total += size
            rel = p.relative_to(src)
            (data / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(p, data / rel)
            manifest.append(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {size}  {rel.as_posix()}\n")
    pathlib.Path(a.out, "manifest.txt").write_text("".join(manifest), encoding="utf-8", newline="\n")

    def pack(tier):
        t = time.perf_counter()
        r = subprocess.run([a.exe, "compress", str(data), "-o", str(work / f"{tier}.sarc"), "--tier", tier],
                           capture_output=True, text=True, encoding="utf-8")
        return tier, r.returncode, round(time.perf_counter() - t, 1), r.stderr[-300:]

    with concurrent.futures.ThreadPoolExecutor(5) as pool:  # pack times are not a result
        for line in pool.map(pack, TIERS):
            print(*line, flush=True)
    print("files", len(manifest), "bytes", total)


def listing(exe, archive):
    out = subprocess.run([exe, "list", str(archive)], capture_output=True, check=True).stdout.decode("utf-8")
    rows = [l.split("\t") for l in out.splitlines() if l]
    return rows


def measure(a):
    work, out = pathlib.Path(a.work), pathlib.Path(a.out)
    raw = open(out / "raw.jsonl", "w", encoding="utf-8", newline="\n")
    scratch = work / "x"
    for tier in TIERS:
        archive = work / f"{tier}.sarc"
        rows = listing(a.exe, archive)
        head = [h.strip().lower() for h in rows[0]]
        if tier == TIERS[0]:
            print(head, rows[1])
        files = [dict(zip(head, r)) for r in rows[1:] if len(r) == len(head)]
        size, dec, path = a.size_col, a.decode_col, a.path_col
        files = [f for f in files if f[size].isdigit() and f[dec].isdigit()]
        by_size = sorted(files, key=lambda f: (int(f[size]), f[path]))
        by_dec = sorted(files, key=lambda f: (int(f[dec]), f[path]))
        picks = {"small": by_size[len(by_size) // 10], "median": by_size[len(by_size) // 2],
                 "largest": by_size[-1], "least_decode": by_dec[0], "most_decode": by_dec[-1]}
        for name, f in picks.items():
            for run in range(6):  # run 0 warms the cache and is not used
                target = scratch / f"{tier}-{name}-{run}"
                target.parent.mkdir(exist_ok=True)
                t = time.perf_counter()
                r = subprocess.run([a.exe, "extract", str(archive), "-o", str(target), f[path]], capture_output=True)
                sec = time.perf_counter() - t
                same = r.returncode == 0 and (target / f[path]).read_bytes() == (work / "data" / f[path]).read_bytes()
                shutil.rmtree(target, ignore_errors=True)
                raw.write(json.dumps({"tier": tier, "pick": name, "path": f[path], "size": int(f[size]),
                                      "decode_bytes": int(f[dec]), "run": run, "seconds": round(sec, 4),
                                      "exit": r.returncode, "same": same, "archive_bytes": archive.stat().st_size}) + "\n")
    raw.close()
    groups = {}
    for l in open(out / "raw.jsonl", encoding="utf-8"):
        d = json.loads(l)
        if d["run"]:
            groups.setdefault((d["tier"], d["pick"]), []).append(d)
    lines = ["| 档 | 文件 | 文件大小 KiB | 要解 MiB | 中位秒 | 最慢秒 | 逐字节相同 |", "| --- | --- | ---: | ---: | ---: | ---: | --- |"]
    for (tier, pick), g in groups.items():
        s = [d["seconds"] for d in g]
        lines.append(f"| {tier} | {pick} | {g[0]['size']/1024:.1f} | {g[0]['decode_bytes']/2**20:.1f} | {statistics.median(s):.3f} | {max(s):.3f} | {all(d['same'] for d in g)} |")
    text = "\n".join(lines) + "\n"
    (out / "summary.md").write_text(text, encoding="utf-8", newline="\n")
    print(text)


p = argparse.ArgumentParser()
p.add_argument("step", choices=["prepare", "measure"])
p.add_argument("--exe", required=True)
p.add_argument("--qt")
p.add_argument("--work", required=True)
p.add_argument("--out", required=True)
p.add_argument("--size-col", default="size")
p.add_argument("--decode-col", default="decode_bytes")
p.add_argument("--path-col", default="path")
a = p.parse_args()
a.exe = str(pathlib.Path(a.exe).resolve())
{"prepare": prepare, "measure": measure}[a.step](a)
