# SPDX-License-Identifier: GPL-3.0-or-later
"""E2 measurement (20261205-e2-time-predict-main-001), the same on every machine.

    e2_run.py --seedarc BIN --work DIR --out RAW.jsonl --run-id ID [--rounds 3]
              [--tiers fastest,faster,medium,smaller,smallest] NAME=TREE [NAME=TREE ...]

For each tree: regular files and their total bytes (links refused), then one untimed full read to
warm the cache. Then ROUNDS rounds; in each, every (tree, tier) is packed once with
`seedarc compress TREE -o WORK/e2.sarc --tier TIER` (no --jobs: automatic), in an order shuffled by
sha256(run id, round, tree, tier). Wall clock around the child; on Linux also user / sys CPU and
maxrss from wait4 (elsewhere null). Round 1's archive of each case is checked with `seedarc verify`.
Archives are deleted right after; their size and SHA-256 are kept. One JSON line per tree and per
run, flushed as it goes. Tree paths are not written (only names): personal data stays anonymous.
"""
import argparse
import hashlib
import json
import os
import platform
from pathlib import Path
import subprocess
import sys
import time

TIERS = 'fastest,faster,medium,smaller,smallest'


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def scan(root):
    files = total = empty_dirs = 0
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for d in dirnames:
            if os.path.islink(os.path.join(dirpath, d)):
                raise ValueError('link in tree')
        if not dirnames and not filenames and dirpath != str(root):
            empty_dirs += 1
        for name in filenames:
            p = os.path.join(dirpath, name)
            if os.path.islink(p) or not os.path.isfile(p):
                raise ValueError('not a regular file in tree')
            files += 1
            total += os.path.getsize(p)
    return files, total, empty_dirs


def warm(root):
    for dirpath, _, filenames in os.walk(root):
        for name in filenames:
            with open(os.path.join(dirpath, name), 'rb') as f:
                while f.read(1 << 22):
                    pass


def timed(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if hasattr(os, 'wait4'):
        _, status, usage = os.wait4(proc.pid, 0)
        wall = time.monotonic() - t0
        code = os.waitstatus_to_exitcode(status)
        out = proc.stdout.read().decode(errors='replace')
        cpu = dict(user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                   maxrss_bytes=usage.ru_maxrss * 1024)
    else:
        out = proc.communicate()[0].decode(errors='replace')
        wall = time.monotonic() - t0
        code = proc.returncode
        cpu = dict(user_s=None, sys_s=None, maxrss_bytes=None)
    return dict(wall_s=round(wall, 3), exit=code, output=out[-2000:], **cpu)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seedarc', required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--run-id', required=True)
    ap.add_argument('--rounds', type=int, default=3)
    ap.add_argument('--tiers', default=TIERS)
    ap.add_argument('trees', nargs='+')
    a = ap.parse_args()
    trees = dict(t.split('=', 1) for t in a.trees)
    tiers = a.tiers.split(',')
    a.work.mkdir(parents=True, exist_ok=True)
    archive = a.work / 'e2.sarc'
    log = a.out.open('a', encoding='utf-8')

    def emit(**kw):
        log.write(json.dumps(kw, sort_keys=True) + '\n')
        log.flush()

    emit(kind='start', run_id=a.run_id, time=time.strftime('%Y-%m-%dT%H:%M:%S%z'),
         platform=platform.platform(), python=sys.version.split()[0], cpu_count=os.cpu_count(),
         seedarc_sha256=sha(a.seedarc), rounds=a.rounds, tiers=tiers)
    for name, root in trees.items():
        files, total, empty = scan(root)
        t0 = time.monotonic()
        warm(root)
        emit(kind='tree', tree=name, files=files, bytes=total, empty_dirs=empty,
             warm_read_s=round(time.monotonic() - t0, 3))
    for r in range(1, a.rounds + 1):
        cases = sorted(((n, t) for n in trees for t in tiers),
                       key=lambda c: hashlib.sha256(f'{a.run_id}:{r}:{c[0]}:{c[1]}'.encode()).hexdigest())
        for order, (name, tier) in enumerate(cases):
            if archive.exists():
                archive.unlink()
            res = timed([a.seedarc, 'compress', trees[name], '-o', str(archive), '--tier', tier])
            for path, label in ((trees[name], '<' + name + '>'), (str(a.work), '<work>')):
                res['output'] = res['output'].replace(path, label)  # no local paths in the record
            row = dict(kind='run', round=r, order=order, tree=name, tier=tier, **res)
            if res['exit'] == 0:
                row['archive_bytes'] = archive.stat().st_size
                row['archive_sha256'] = sha(archive)
                if r == 1:
                    v = timed([a.seedarc, 'verify', str(archive)])
                    row['verify_exit'] = v['exit']
                    row['verify_wall_s'] = v['wall_s']
                archive.unlink()
            emit(**row)
            print(f'round {r} {order + 1}/{len(cases)} {name} {tier} {res["wall_s"]} s exit {res["exit"]}',
                  flush=True)
    emit(kind='end', time=time.strftime('%Y-%m-%dT%H:%M:%S%z'))


if __name__ == '__main__':
    main()
