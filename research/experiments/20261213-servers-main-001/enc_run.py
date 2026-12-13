# SPDX-License-Identifier: GPL-3.0-or-later
"""REV-002 4.1 driver (research/experiments/20261212-rev002-servers-main-001): pack time and peak
memory of two `seedarc` builds on the same trees. Linux only (os.wait4).

    enc_run.py --bin NAME=PATH --bin NAME=PATH --work DIR --out raw.jsonl [--reps 5]
               [--progress F] --tree NAME=ROOT:TIER,TIER ...

For every repetition, tree and tier, each build runs `seedarc compress ROOT -o A --tier T` with
its default options (stdout to /dev/null); the order of the builds alternates every repetition so
slow drift does not favour one. Each archive is hashed (SHA-256) and deleted; the builds must give
identical bytes. Repetition 1 also runs `seedarc verify` on every archive of the last build.
Output: one JSON line per measurement, paths replaced by <tree> and <work>.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

MiB = 1 << 20


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def timed(argv):
    """Wall, CPU and peak RSS of one child; stdout to /dev/null, stderr kept."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    err = proc.stderr.read()
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.monotonic() - t0
    return dict(wall_s=round(wall, 4), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status),
                output=err.decode(errors='replace')[-1000:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', action='append', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--reps', type=int, default=5)
    ap.add_argument('--progress')
    ap.add_argument('--tree', action='append', required=True)
    a = ap.parse_args()
    bins = {}
    for spec in a.bin:
        name, _, path = spec.partition('=')
        bins[name] = Path(path).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    trees, tiers = {}, {}
    for spec in a.tree:
        name, _, rest = spec.partition('=')
        root, _, tier_list = rest.rpartition(':')
        trees[name] = Path(root).resolve()
        tiers[name] = tier_list.split(',')
    out = open(a.out, 'a')
    started = time.monotonic()

    def emit(row):
        for v in row.values():
            if isinstance(v, dict) and 'output' in v:
                text = v['output'].replace(str(work), '<work>')
                for path in trees.values():
                    text = text.replace(str(path), '<tree>')
                v['output'] = text
        out.write(json.dumps(row, sort_keys=True) + '\n')
        out.flush()

    def note(phase):
        if a.progress:
            Path(a.progress).write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))

    emit(dict(kind='start', bins={k: dict(sha256=sha(p), version=subprocess.run(
        [str(p), '--version'], capture_output=True, text=True).stdout.strip()) for k, p in bins.items()},
        trees={k: tiers[k] for k in trees}, reps=a.reps, cpus=os.cpu_count(),
        affinity=len(os.sched_getaffinity(0)),
        mem_available=next(l for l in Path('/proc/meminfo').read_text().splitlines()
                           if l.startswith('MemAvailable'))))
    emit(dict(kind='floor', run=timed(['/bin/true'])))
    for name, root in trees.items():
        files = [p for p in root.rglob('*') if p.is_file()]
        emit(dict(kind='tree', tree=name, files=len(files), bytes=sum(p.stat().st_size for p in files)))

    names = list(bins)
    mismatches = 0
    failures = 0
    for rep in range(1, a.reps + 1):
        order = names if rep % 2 else names[::-1]
        for tree, root in trees.items():
            for tier in tiers[tree]:
                digests = {}
                for name in order:
                    note(f'rep {rep} {tree} {tier} {name}')
                    path = work / f'{name}-{tree}-{tier}.sarc'
                    path.unlink(missing_ok=True)
                    run = timed([bins[name], 'compress', root, '-o', path, '--tier', tier])
                    row = dict(kind='pack', rep=rep, tree=tree, tier=tier, bin=name, run=run)
                    if run['exit'] == 0 and path.exists():
                        row['archive_bytes'] = path.stat().st_size
                        row['archive_sha256'] = digests[name] = sha(path)
                        if rep == 1 and name == names[-1]:
                            row['verify'] = timed([bins[name], 'verify', path])
                            failures += row['verify']['exit'] != 0
                    else:
                        failures += 1
                    emit(row)
                    path.unlink(missing_ok=True)
                same = len(set(digests.values())) == 1 and len(digests) == len(names)
                mismatches += not same
                emit(dict(kind='identity', rep=rep, tree=tree, tier=tier, identical=same))
    emit(dict(kind='end', mismatches=mismatches, failures=failures,
              elapsed_s=round(time.monotonic() - started, 1)))
    note('done')
    out.close()
    if mismatches or failures:
        raise SystemExit(f'{mismatches} byte mismatches, {failures} failures')


if __name__ == '__main__':
    main()
