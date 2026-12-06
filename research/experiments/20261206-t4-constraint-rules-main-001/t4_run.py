# SPDX-License-Identifier: GPL-3.0-or-later
"""T4 measurement (20261206-t4-constraint-rules-main-001), the same on every machine.

    t4_run.py --seedarc BIN --plan plan.json --work DIR --out RAW.jsonl NAME=TREE [NAME=TREE ...]

For each tree, every recipe of the plan is packed once with `seedarc compress TREE -o
WORK/t4.sarc --recipe RECIPE` (no --jobs: automatic; the bytes do not depend on it). The archive
size and SHA-256 are recorded, then the archive is deleted; rule picks are also checked with
`seedarc verify`. Wall clock around the child, and on Linux user / sys CPU and maxrss (wait4).
One JSON line per tree and per pack, flushed as it goes; tree paths are not written. A recipe
already recorded in RAW for that tree is skipped, so the run can be resumed.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import time


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def scan(root):
    files = total = 0
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for name in dirnames + filenames:
            if os.path.islink(os.path.join(dirpath, name)):
                raise ValueError('link in tree')
        for name in filenames:
            files += 1
            total += os.path.getsize(os.path.join(dirpath, name))
    return files, total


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
    ap.add_argument('--plan', type=Path, required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('trees', nargs='+')
    a = ap.parse_args()
    plan = json.loads(a.plan.read_text(encoding='utf-8'))
    rules = {c['rule'] for c in plan['cases']}
    trees = dict(t.split('=', 1) for t in a.trees)
    done = set()
    if a.out.exists():
        for line in a.out.read_text(encoding='utf-8').splitlines():
            row = json.loads(line)
            if row['kind'] == 'pack' and row['exit'] == 0:
                done.add((row['tree'], row['recipe']))
    a.work.mkdir(parents=True, exist_ok=True)
    archive = a.work / 't4.sarc'
    log = a.out.open('a', encoding='utf-8')

    def emit(**kw):
        log.write(json.dumps(kw, sort_keys=True) + '\n')
        log.flush()

    emit(kind='start', time=time.strftime('%Y-%m-%dT%H:%M:%S%z'), platform=platform.platform(),
         python=sys.version.split()[0], cpu_count=os.cpu_count(), seedarc_sha256=sha(a.seedarc),
         plan_sha256=sha(a.plan))
    total = len(trees) * len(plan['recipes'])
    n = 0
    for name, root in trees.items():
        files, size = scan(root)
        emit(kind='tree', tree=name, files=files, bytes=size)
        for recipe in plan['recipes']:
            n += 1
            if (name, recipe) in done:
                continue
            if archive.exists():
                archive.unlink()
            res = timed([a.seedarc, 'compress', root, '-o', str(archive), '--recipe', recipe])
            for path, label in ((root, '<' + name + '>'), (str(a.work), '<work>')):
                res['output'] = res['output'].replace(path, label)
            row = dict(kind='pack', tree=name, recipe=recipe, rule=recipe in rules, **res)
            if res['exit'] == 0:
                row['archive_bytes'] = archive.stat().st_size
                row['archive_sha256'] = sha(archive)
                if recipe in rules:
                    v = timed([a.seedarc, 'verify', str(archive)])
                    row['verify_exit'] = v['exit']
                    row['verify_wall_s'] = v['wall_s']
                archive.unlink()
            emit(**row)
            print(f'{n}/{total} {name} {recipe} {res["wall_s"]} s exit {res["exit"]}', flush=True)
    emit(kind='end', time=time.strftime('%Y-%m-%dT%H:%M:%S%z'))


if __name__ == '__main__':
    main()
