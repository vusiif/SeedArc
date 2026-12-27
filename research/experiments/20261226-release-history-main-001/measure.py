"""Keeps several releases of one program in one history archive, and compares the sizes.

python -I measure.py <seedarc.exe> <folder with the installers> <new work folder> <result.jsonl>
Needs innounp and zstd on the PATH. The installers are unpacked, never run.
"""
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

VERSIONS = ["1.0.0", "1.1.0", "1.1.1", "1.1.2"]
TIER = "medium"
exe, installers, work, result = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
work.mkdir()
out = result.open("x", encoding="utf-8", newline="\n")


def run(*args, ok=True):
    r = subprocess.run([str(a) for a in args], capture_output=True)
    if ok and r.returncode != 0:
        sys.exit(f"{args}: {r.returncode}\n{r.stderr.decode(errors='replace')}")
    return r


def put(**row):
    print(json.dumps(row, ensure_ascii=False), file=out)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def tree(folder):
    return {p.relative_to(folder).as_posix(): (p.stat().st_size, p.stat().st_mtime_ns, sha(p))
            for p in sorted(folder.rglob("*")) if p.is_file()}


put(kind="tools", seedarc_sha256=sha(Path(exe)), tier=TIER,
    zstd=run("zstd", "--version").stdout.decode().strip())
trees = {}
every = work / "all"
every.mkdir()
for v in VERSIONS:
    setup = installers / f"SeedArc-{v}-x64-setup.exe"
    raw = work / f"raw-{v}"
    raw.mkdir()
    # Its exit code is not to be trusted for warnings; what counts is that the files are there.
    run(shutil.which("innounp"), "-x", "-q", "-y", f"-d{raw}", setup, ok=False)
    (raw / "{app}").rename(every / v)
    trees[v] = tree(every / v)
    put(kind="version", version=v, installer_bytes=setup.stat().st_size, installer_sha256=sha(setup),
        files=len(trees[v]), bytes=sum(x[0] for x in trees[v].values()),
        manifest={p: [x[0], x[2]] for p, x in trees[v].items()})

history = work / "history.sarc"
before = 0
for i, v in enumerate(VERSIONS):
    single = work / f"single-{v}.sarc"
    run(exe, "compress", every / v, "-o", single, "--format", "sarc2", "--tier", TIER)
    first = ["--tier", TIER] if i == 0 else []
    run(exe, "snapshot", history, every / v, *first, "--note", v)
    now = history.stat().st_size
    put(kind="kept", version=v, separate=single.stat().st_size, history=now, added=now - before)
    before = now
run(exe, "compress", every, "-o", work / "all.sarc", "--format", "sarc2", "--tier", TIER)
put(kind="all_at_once", bytes=(work / "all.sarc").stat().st_size)

for i, v in enumerate(VERSIONS):
    got = work / f"got-{v}"
    run(exe, "extract", history, "-o", got, "--at", i)
    again = {}
    for fmt in ("sarc", "sarc2"):
        a, b = work / f"a-{fmt}-{v}.sarc", work / f"b-{fmt}-{v}.sarc"
        run(exe, "compress", every / v, "-o", a, "--format", fmt, "--tier", TIER)
        run(exe, "compress", got, "-o", b, "--format", fmt, "--tier", TIER)
        again[fmt] = a.read_bytes() == b.read_bytes()
    put(kind="taken_out", version=v, same_files_and_times=tree(got) == trees[v],
        packed_again_identical=again)

for a, b in zip(VERSIONS, VERSIONS[1:]):
    same = [p for p, x in trees[b].items() if p in trees[a] and trees[a][p][2] == x[2]]
    changed = [p for p in trees[b] if p in trees[a] and p not in same]
    row = dict(kind="step", old=a, new=b, same_files=len(same),
               same_bytes=sum(trees[b][p][0] for p in same),
               new_files=[p for p in trees[b] if p not in trees[a]],
               gone_files=[p for p in trees[a] if p not in trees[b]], changed=[])
    for p in changed:
        alone = len(run("zstd", "-19", "--long=27", "-c", every / b / p).stdout)
        patch = len(run("zstd", "-19", "--long=27", f"--patch-from={every / a / p}", "-c",
                        every / b / p).stdout)
        row["changed"].append(dict(path=p, bytes=trees[b][p][0], zstd_alone=alone, zstd_patch=patch))
    put(**row)
out.close()
