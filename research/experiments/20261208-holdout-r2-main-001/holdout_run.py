# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r2 measurement for one pool (20261208-holdout-r2-main-001), the same on every machine.

    holdout_run.py --seedarc BIN --cases cases.json --manifest MANIFEST.tsv --work DIR --out RAW.jsonl
                   POOL=DIR

Plan: research/ideas/holdout-r2.md (H1-H6). A copy of the r1 driver (left unchanged) with three
changes: no external references (user 2026-12-08); the pool row records the memory available to
the run (MemTotal and the cgroup v2 memory.max of this process, the smaller one, as the core reads
it) for H6; and a `/bin/true` row records the maxrss floor a child inherits (tier-fix-r1). This
process reads files in 1 MiB blocks and never holds file data. For the pool, in this order:
  1. scan (files, bytes; no links allowed) and one warm-up read of every file (timed);
  2. every run of cases.json ('tiers' then 'cases'): `seedarc compress DIR -o WORK/h.sarc --tier T
     [ARGS] --jobs auto`; then `describe`, `verify`, and `extract` to WORK/x, whose files are
     compared with the manifest (paths, sizes, SHA-256; nothing else may appear); x and the archive
     are deleted;
Wall clock around each child; on Linux user / sys CPU and maxrss of the child and its waited
descendants (wait4). One JSON line per step, flushed as it goes; tree and work paths are replaced
by placeholders, file names are never written. A run already recorded with exit 0 is skipped, so the
pool can be resumed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import time


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def files_of(root):
    """{relative posix path: path} of the files under root; links and other entries are errors."""
    out = {}
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for name in dirnames + filenames:
            p = os.path.join(dirpath, name)
            if os.path.islink(p):
                raise ValueError('link in tree')
        for name in filenames:
            p = Path(dirpath, name)
            if not p.is_file():
                raise ValueError('not a regular file in tree')
            out[p.relative_to(root).as_posix()] = p
    return out


def timed(argv, cwd=None):
    t0 = time.monotonic()
    proc = subprocess.Popen(list(map(str, argv)), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd)
    if hasattr(os, 'wait4'):
        out = proc.stdout.read()  # the child ends by closing its output; wait4 then reaps it
        _, status, usage = os.wait4(proc.pid, 0)
        wall = time.monotonic() - t0
        proc.returncode = code = os.waitstatus_to_exitcode(status)
        cpu = dict(user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                   maxrss_bytes=usage.ru_maxrss * 1024)
    else:
        out = proc.communicate()[0]
        wall = time.monotonic() - t0
        code = proc.returncode
        cpu = dict(user_s=None, sys_s=None, maxrss_bytes=None)
    return dict(wall_s=round(wall, 3), exit=code, output=out.decode(errors='replace')[-3000:], **cpu)


def memory_limit():
    """MemTotal and the cgroup v2 memory.max of this process (walking up), and the smaller one."""
    total = None
    try:
        for line in Path('/proc/meminfo').read_text().splitlines():
            if line.startswith('MemTotal:'):
                total = int(line.split()[1]) * 1024
    except OSError:
        pass
    cgroup = None
    try:
        rel = next(l.split(':', 2)[2] for l in Path('/proc/self/cgroup').read_text().splitlines()
                   if l.startswith('0::'))
        d = Path('/sys/fs/cgroup' + rel)
        while True:
            f = d / 'memory.max'
            if f.is_file():
                v = f.read_text().strip()
                if v != 'max':
                    cgroup = int(v) if cgroup is None else min(cgroup, int(v))
            if d == Path('/sys/fs/cgroup') or d.parent == d:
                break
            d = d.parent
    except (OSError, StopIteration, ValueError):
        pass
    known = [x for x in (total, cgroup) if x]
    return dict(mem_total_bytes=total, cgroup_memory_max_bytes=cgroup,
                memory_limit_bytes=min(known) if known else None)


def remove(path):
    if path.is_dir():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seedarc', required=True)
    ap.add_argument('--cases', type=Path, required=True)
    ap.add_argument('--manifest', type=Path, required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('pool')
    a = ap.parse_args()
    pool, root = a.pool.split('=', 1)
    root = Path(root).resolve()
    cases = json.loads(a.cases.read_text(encoding='utf-8'))
    want = {}
    for line in a.manifest.read_text(encoding='utf-8').splitlines():
        tree, size, digest = line.split('\t')
        if tree.startswith(pool + '/'):
            want[tree[len(pool) + 1:]] = (int(size), digest)
    done = set()
    if a.out.exists():
        for line in a.out.read_text(encoding='utf-8').splitlines():
            row = json.loads(line)
            if row.get('pool') == pool and row.get('exit') == 0 and 'run' in row:
                done.add(row['run'])
    a.work.mkdir(parents=True, exist_ok=True)
    archive, extracted = a.work / 'h.sarc', a.work / 'x'
    log = a.out.open('a', encoding='utf-8')

    def scrub(text):
        return text.replace(str(root), '<pool>').replace(str(a.work.resolve()), '<work>')

    def emit(**kw):
        if 'output' in kw:
            kw['output'] = scrub(kw['output'])
        log.write(json.dumps(kw, sort_keys=True) + '\n')
        log.flush()

    # 1. Scan and warm-up read.
    have = files_of(root)
    if set(have) != set(want):
        raise ValueError(f'{pool}: tree has {len(have)} files, manifest {len(want)}')
    t0 = time.monotonic()
    nbytes = 0
    for p in have.values():
        with open(p, 'rb') as f:
            for block in iter(lambda: f.read(1 << 20), b''):
                nbytes += len(block)
    emit(kind='pool', pool=pool, files=len(have), bytes=nbytes, warm_read_s=round(time.monotonic() - t0, 3),
         time=time.strftime('%Y-%m-%dT%H:%M:%S%z'), platform=platform.platform(), cpu_count=os.cpu_count(),
         python=sys.version.split()[0], seedarc_sha256=sha(a.seedarc), cases_sha256=sha(a.cases),
         **memory_limit())
    emit(kind='floor', pool=pool, **{k: v for k, v in timed(['/bin/true']).items() if k != 'output'})

    # 2. SeedArc runs.
    runs = [dict(run='tier-' + t, tier=t, args=[]) for t in cases['tiers']]
    runs += [dict(run='case-' + c['case'], tier=c['tier'], args=c['args'], expect=c['rule']) for c in cases['cases']]
    for r in runs:
        if r['run'] in done:
            continue
        remove(archive)
        remove(extracted)
        res = timed([a.seedarc, 'compress', root, '-o', archive, '--tier', r['tier'], *r['args'], '--jobs', 'auto'])
        row = dict(kind='seedarc', pool=pool, **r, pack=res, exit=res['exit'])
        lines = res['output'].splitlines()
        row['recipe'] = next((l.split()[1] for l in lines if l.startswith('recipe: ')), None)
        row['constraints'] = [l[len('constraint: '):] for l in lines if l.startswith('constraint: ')]
        row['workers'] = next((l[len('workers: '):] for l in lines if l.startswith('workers: ')), None)
        if res['exit'] == 0:
            row['archive_bytes'] = archive.stat().st_size
            row['archive_sha256'] = sha(archive)
            d = subprocess.run([a.seedarc, 'describe', archive], capture_output=True, text=True)
            row['describe'] = json.loads(d.stdout) if d.returncode == 0 else dict(exit=d.returncode)
            row['verify'] = timed([a.seedarc, 'verify', archive])
            row['extract'] = timed([a.seedarc, 'extract', archive, '-o', extracted])
            check = dict(missing=0, extra=0, differ=0)
            if row['extract']['exit'] == 0:
                got = files_of(extracted)
                check['extra'] = len(set(got) - set(want))
                for rel, (size, digest) in want.items():
                    p = got.get(rel)
                    if p is None:
                        check['missing'] += 1
                    elif p.stat().st_size != size or sha(p) != digest:
                        check['differ'] += 1
            row['roundtrip_ok'] = row['verify']['exit'] == 0 and row['extract']['exit'] == 0 and \
                not any(check.values())
            row['roundtrip'] = check
            for k in ('verify', 'extract'):
                row[k]['output'] = scrub(row[k]['output'])
        remove(archive)
        remove(extracted)
        row['pack']['output'] = scrub(row['pack']['output'])
        emit(**row)
        print(f"{pool} {r['run']} {res['wall_s']} s exit {res['exit']} roundtrip {row.get('roundtrip_ok')}",
              flush=True)

    emit(kind='pool-end', pool=pool, time=time.strftime('%Y-%m-%dT%H:%M:%S%z'))


if __name__ == '__main__':
    main()
