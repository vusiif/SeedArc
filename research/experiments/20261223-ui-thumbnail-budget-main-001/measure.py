# SPDX-License-Identifier: GPL-3.0-or-later
"""What it takes to get pictures out of an archive: measure.py <seedarc> <work>

<work> holds one directory of pictures per sample. Each is packed with two tiers; then one
picture, those of one frame and all of them are extracted three times. Prints a table: the least
of the three, in seconds of the whole process.
"""
import pathlib
import shutil
import subprocess
import sys
import time

exe, work = str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2])


def run(*args):
    start = time.perf_counter()
    done = subprocess.run([exe, *map(str, args)], capture_output=True, text=True, encoding="utf-8")
    if done.returncode != 0:
        sys.exit(f"{args[0]} failed: {done.stderr}")
    return time.perf_counter() - start


def extract(archive, paths):
    best = float("inf")
    for _ in range(3):
        out = work / "out"
        shutil.rmtree(out, ignore_errors=True)
        best = min(best, run("extract", archive, "-o", out, "--jobs", "auto", "--no-recheck", *paths))
        count = sum(1 for p in out.rglob("*") if p.is_file())
        shutil.rmtree(out)
    return best, count


print("| sample | tier | files | MiB | archive | pack s | one s | 32 s | all s | all MiB/s |")
print("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
for sample in sorted(p for p in work.iterdir() if p.is_dir() and p.name != "out"):
    files = sorted(p for p in sample.iterdir())
    raw = sum(p.stat().st_size for p in files) / 2**20
    for tier in ("medium", "smallest"):
        archive = work / f"{sample.name}-{tier}.sarc"
        archive.unlink(missing_ok=True)
        packed = run("compress", sample, "-o", archive, "--tier", tier, "--jobs", "auto")
        names = [p.name for p in files]
        one, _ = extract(archive, names[len(names) // 2:][:1])
        few, _ = extract(archive, names[:32])
        every, count = extract(archive, [])
        assert count == len(files)
        print(f"| {sample.name} | {tier} | {len(files)} | {raw:.0f} | "
              f"{archive.stat().st_size / 2**20:.0f} | {packed:.1f} | {one:.2f} | {few:.2f} | "
              f"{every:.2f} | {raw / every:.0f} |", flush=True)
