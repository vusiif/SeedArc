# SPDX-License-Identifier: GPL-3.0-or-later
"""ADR-0019 pre-adoption measurement: seedarc_filter_probe on 2 trees x 5 tiers x {none, x86}, and
the product (seedarc compress --tier T, then describe) on each tree and tier for the byte
cross-check. Three jobs at a time; one JSON line per job appended to raw.jsonl here; stderr to
research/local/<run-id>/.

  python -I -B run.py <seedarc_filter_probe> <seedarc> <bin-all root> <dev-all root>
"""
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import sys
import threading
import time

HERE = Path(__file__).resolve().parent
LOCAL = HERE.parents[1] / 'local' / HERE.name
TIERS = ['smallest', 'smaller', 'medium', 'faster', 'fastest']
THREADS = {'smallest': 1, 'smaller': 2, 'medium': 4, 'faster': 4, 'fastest': 4}
lock = threading.Lock()


def emit(row):
    with lock, open(HERE / 'raw.jsonl', 'a', encoding='utf-8', newline='\n') as f:
        f.write(json.dumps(row) + '\n')
    print(json.dumps(row), flush=True)


def probe(tool, roots, tree, tier, flt):
    t0 = time.time()
    with open(LOCAL / f'probe-{tree}-{tier}-{flt}.stderr', 'wb') as err:
        p = subprocess.run([tool, roots[tree], '--tier', tier, '--filter', flt,
                            '--threads', str(THREADS[tier]), '--label', tree],
                           stdout=subprocess.PIPE, stderr=err)
    row = dict(kind='probe', tree=tree, tier=tier, filter=flt, exit=p.returncode,
               wall_s=round(time.time() - t0, 1))
    if p.returncode == 0:
        row.update(json.loads(p.stdout))
    emit(row)


def product(cli, roots, tree, tier):
    out = LOCAL / f'{tree}-{tier}.sarc'
    out.unlink(missing_ok=True)
    t0 = time.time()
    p = subprocess.run([cli, 'compress', roots[tree], '-o', str(out), '--tier', tier], capture_output=True)
    row = dict(kind='product', tree=tree, tier=tier, exit=p.returncode, wall_s=round(time.time() - t0, 1))
    if p.returncode == 0:
        d = json.loads(subprocess.run([cli, 'describe', str(out)], capture_output=True, check=True).stdout)
        row.update({k: d[k] for k in ('archive_bytes', 'files', 'frames', 'alias_files', 'raw_bytes',
                                      'trailer_stored_bytes', 'recipe')})
        out.unlink()
    else:
        row['stderr'] = p.stderr.decode('utf-8', 'replace')[-500:]
    emit(row)


def main():
    tool, cli, bin_root, dev_root = sys.argv[1:5]
    roots = {'bin-all': bin_root, 'dev-all': dev_root}
    LOCAL.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(3) as pool:
        jobs = []
        for tree in roots:
            for tier in TIERS:
                jobs.append(pool.submit(product, cli, roots, tree, tier))
                for flt in ('none', 'x86'):
                    jobs.append(pool.submit(probe, tool, roots, tree, tier, flt))
        for j in jobs:
            j.result()


if __name__ == '__main__':
    main()
