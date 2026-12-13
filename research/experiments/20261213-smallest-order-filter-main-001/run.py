# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs of research/ideas/smallest-order-filter-r0.md: 10 seedarc_order_probe encodes and one
product cross-check (seedarc compress --tier smallest on bin-all), three at a time. Appends one JSON
line per run to raw.jsonl in this directory; stderr of each run goes to research/local.

  python -I -B run.py <seedarc_order_probe> <seedarc> <bin-all root> <dev-all root>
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
RUNS = [('bin-all', 'path', 'none'), ('bin-all', 'path', 'image'), ('bin-all', 'path', 'code'),
        ('bin-all', 'ext', 'none'), ('bin-all', 'name', 'none'),
        ('dev-all', 'path', 'none'), ('dev-all', 'path', 'image'), ('dev-all', 'path', 'code'),
        ('dev-all', 'ext', 'none'), ('dev-all', 'name', 'none')]
lock = threading.Lock()


def emit(row):
    with lock, open(HERE / 'raw.jsonl', 'a', encoding='utf-8', newline='\n') as f:
        f.write(json.dumps(row) + '\n')
    print(json.dumps(row), flush=True)


def probe(tool, roots, tree, order, bcj):
    log = LOCAL / f'{tree}-{order}-{bcj}.stderr'
    t0 = time.time()
    with open(log, 'wb') as err:
        p = subprocess.run([tool, roots[tree], '--order', order, '--bcj', bcj, '--label', tree],
                           stdout=subprocess.PIPE, stderr=err)
    row = dict(kind='probe', tree=tree, order=order, bcj=bcj, exit=p.returncode,
               wall_s=round(time.time() - t0, 1))
    if p.returncode == 0:
        row.update(json.loads(p.stdout))
    emit(row)


def product(cli, roots):
    out = LOCAL / 'bin-all-smallest.sarc'
    out.unlink(missing_ok=True)
    t0 = time.time()
    p = subprocess.run([cli, 'compress', roots['bin-all'], '-o', str(out), '--tier', 'smallest'],
                       capture_output=True)
    row = dict(kind='product', tree='bin-all', tier='smallest', exit=p.returncode,
               wall_s=round(time.time() - t0, 1))
    if p.returncode == 0:
        d = json.loads(subprocess.run([cli, 'describe', str(out)], capture_output=True, check=True).stdout)
        row.update({k: d[k] for k in ('archive_bytes', 'files', 'alias_files', 'raw_bytes',
                                      'trailer_stored_bytes')})
        out.unlink()
    emit(row)


def main():
    tool, cli, bin_root, dev_root = sys.argv[1:5]
    only = sys.argv[5] if len(sys.argv) > 5 else None  # rerun one tree's probes only
    roots = {'bin-all': bin_root, 'dev-all': dev_root}
    LOCAL.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(3) as pool:
        jobs = [pool.submit(probe, tool, roots, *r) for r in RUNS if only in (None, r[0])]
        if only is None:
            jobs.append(pool.submit(product, cli, roots))
        for j in jobs:
            j.result()


if __name__ == '__main__':
    main()
