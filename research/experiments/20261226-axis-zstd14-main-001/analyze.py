# SPDX-License-Identifier: GPL-3.0-or-later
"""Judge zstd-14 as a point of the axes; the rules are those of record.md, fixed before the run.

    analyze.py raw.jsonl data.jsonl        judge
    analyze.py --self-test                 the factors of today's points from the rows of AXIS-001
"""
import json
import math
from pathlib import Path
from statistics import median
import sys

OLD = Path(__file__).resolve().parent.parent / '20261223-tier-axis-main-001'
KNOWN = ('fastest', 'zstd-12', 'faster', 'medium')
gmean = lambda v: math.exp(sum(map(math.log, v)) / len(v))


def load(path):
    rows = [json.loads(line) for line in open(path, encoding='utf-8')]
    trees = {r['tree']: r for r in rows if r['kind'] == 'tree'}
    runs = {}
    for r in rows:
        if r['kind'] in ('full', 'sample'):
            runs.setdefault((r['kind'], r['tree'], r['point']), []).append(r)
    clean = (any(r['kind'] == 'end' and r['failures'] == 0 for r in rows)
             and all(r['exit'] == 0 and r.get('verify_exit', 0) == 0 for v in runs.values() for r in v)
             and all(len({r['bytes'] for r in v}) == 1 for v in runs.values()))
    return trees, runs, clean


def numbers(trees, runs, point):
    """Time and size against medium, and archive bytes per byte the sample at fastest predicts."""
    wall = lambda t, p: min(r['wall_s'] for r in runs['full', t, p])
    size = lambda t, p: runs['full', t, p][0]['bytes']
    factors = []
    for t, i in trees.items():
        if not i['sample_bytes']:
            continue
        packed = i['bytes'] - i['plain_bytes']
        told = i['plain_bytes'] * runs['sample', t, 'fastest'][0]['bytes'] / i['sample_bytes']
        if told > 0.1 * packed:
            factors.append((size(t, point) - packed) / told)
    return (gmean([wall(t, point) / wall(t, 'medium') for t in trees]),
            gmean([size(t, point) / size(t, 'medium') for t in trees]), median(factors))


def step(trees, runs, a, b):
    wall = lambda t, p: min(r['wall_s'] for r in runs['full', t, p])
    grow = {t: runs['full', t, b][0]['bytes'] / runs['full', t, a][0]['bytes'] for t in trees}
    time, size = gmean([wall(t, b) / wall(t, a) for t in trees]), gmean(list(grow.values()))
    larger = [t for t in trees if grow[t] > 1.001]
    ok = time >= 1.15 and size <= 0.995 and len(larger) <= 0.1 * len(trees) and max(grow.values()) <= 1.01
    print(f'{a} -> {b}: {time:.3f} times, {100 * (size - 1):+.2f} %, larger on {larger}, worst {100 * (max(grow.values()) - 1):+.2f} %:',
          'pass' if ok else 'FAIL')
    for t in trees:
        print(f"    {t:12}{trees[t]['bytes'] / 2**20:6.0f} MiB {wall(t, b) / wall(t, a):6.2f} times {100 * (grow[t] - 1):+6.2f} %")
    return ok


old_trees, old_runs, _ = load(OLD / 'raw-in1.jsonl')
if sys.argv[1:] == ['--self-test']:
    for p in ('fastest', 'zstd-6', 'zstd-9', 'zstd-12', 'faster', 'lzma2-5', 'lzma2-7', 'medium', 'lzma2-9e-128'):
        print(p, *(round(x, 4) for x in numbers(old_trees, old_runs, p)))
    step(old_trees, old_runs, 'zstd-12', 'faster')
    raise SystemExit
trees, runs, clean = load(sys.argv[1])
listing = lambda path: {r['tree']: r['manifest_sha256'] for r in map(json.loads, open(path, encoding='utf-8')) if r['kind'] == 'tree'}
same_trees = listing(sys.argv[2]) == listing(OLD / 'data-in1.jsonl')
same_bytes = trees.keys() == old_trees.keys() and all(
    runs[k, t, p][0]['bytes'] == old_runs[k, t, p][0]['bytes']
    for k in ('full', 'sample') for t in trees for p in KNOWN if (k, t, p) in old_runs)
print('1 integrity: runs', clean, '| trees as in AXIS-001', same_trees, '| old points byte for byte the same size', same_bytes)
print('2 the rule for a point')
ok = [step(trees, runs, 'zstd-12', 'zstd-14'), step(trees, runs, 'zstd-14', 'faster')]
print('verdict:', 'zstd-14 qualifies' if clean and same_trees and same_bytes and all(ok) else 'zstd-14 does not qualify')
print('3 numbers for the interface: time, size, size factor (in brackets AXIS-001)')
for p in ('fastest', 'zstd-12', 'zstd-14', 'faster', 'medium'):
    print(f'{p:8}', *(f'{x:.4f}' for x in numbers(trees, runs, p)),
          *((f'({x:.4f})' for x in numbers(old_trees, old_runs, p)) if p in KNOWN else ()))
