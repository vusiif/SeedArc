# SPDX-License-Identifier: GPL-3.0-or-later
"""Local Windows timing for research/experiments/20261214-review-followup-main-001, part 3: MSVC
/guard:cf (control flow guard), the part of R25 the Linux server cannot measure.

    python -I -B guardcf_bench.py BASE_EXE GUARD_EXE DATA_DIR WORK_DIR OUT_JSONL

BASE_EXE and GUARD_EXE are seedarc.exe from the same tree, Release, without and with /guard:cf
(compile and link; the vcpkg zstd / liblzma libraries are not rebuilt with it). DATA_DIR is the
cargo pool of dup-local-dev-r1. The two run alternately (ABBA over four rounds): compress
fastest and medium, extract medium, verify smallest, all --jobs 4. Their archives must be equal
byte for byte. Local timing on a desktop is indicative only, not a formal measurement.
"""
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import time

base, guard, data, work, out = map(Path, sys.argv[1:6])
work.mkdir(parents=True, exist_ok=True)
log = out.open('a')
failures = []


def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def emit(row):
    log.write(json.dumps(row, sort_keys=True) + '\n')
    log.flush()


def timed(argv, label, **info):
    t0 = time.perf_counter()
    p = subprocess.run([str(a) for a in argv], capture_output=True)
    row = dict(kind='run', label=label, wall_s=round(time.perf_counter() - t0, 3), exit=p.returncode,
               tail=(p.stdout + p.stderr).decode(errors='replace')[-300:], **info)
    emit(row)
    if p.returncode:
        failures.append(label)
    return row


def clear(p):
    if p.is_dir():
        shutil.rmtree(p)
    elif p.exists():
        p.unlink()


emit(dict(kind='start', platform=platform.platform(), processor=platform.processor(),
          base_sha256=sha(base), guard_sha256=sha(guard), data=str(data.name)))
smallest = work / 'smallest.sarc'
clear(smallest)
timed([base, 'compress', data, '-o', smallest, '--tier', 'smallest', '--jobs', '4'], 'prep.compress-smallest')
bins = {'base': base, 'guard': guard}
order = ['base', 'guard', 'guard', 'base', 'base', 'guard', 'guard', 'base']
archives = {}
for step, name in enumerate(order):
    exe, info = bins[name], dict(binary=name, step=step)
    for tier in ('fastest', 'medium'):
        a = work / f'{name}-{tier}.sarc'
        clear(a)
        timed([exe, 'compress', data, '-o', a, '--tier', tier, '--jobs', '4'], f'compress-{tier}', tier=tier, **info)
        archives.setdefault(tier, {})[name] = sha(a) if a.exists() else None
    dest = work / 'out'
    clear(dest)
    timed([exe, 'extract', work / f'{name}-medium.sarc', '-o', dest, '--jobs', '4'], 'extract-medium', **info)
    clear(dest)
    timed([exe, 'verify', smallest, '--jobs', '4'], 'verify-smallest', **info)
for tier, by in archives.items():
    same = len(by) == 2 and None not in by.values() and len(set(by.values())) == 1
    emit(dict(kind='check', what=f'{tier} archives equal', ok=same))
    if not same:
        failures.append(f'{tier} archives differ')
emit(dict(kind='end', failures=failures))
print(json.dumps(dict(failures=failures)))
sys.exit(1 if failures else 0)
