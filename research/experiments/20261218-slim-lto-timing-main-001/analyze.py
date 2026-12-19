# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize raw.jsonl of research/experiments/20261218-slim-lto-timing-main-001.

    python -I analyze.py <raw.jsonl>  > summary.md

Per tier and operation: wall seconds of cargo + rustup in one round, mean / min / max over the
rounds, for old (no LTO) and new (LTO); peak RSS is the largest of the six runs.
"""
import json
import statistics
import sys
from collections import defaultdict

rows = [json.loads(line) for line in open(sys.argv[1], encoding='utf-8')]
TIERS = ('smallest', 'smaller', 'medium', 'faster', 'fastest')
OPS = ('compress', 'extract', 'verify')

for r in rows:
    if r['kind'] in ('build', 'binary'):
        print('-', json.dumps({k: v for k, v in r.items() if k != 'flags'}, sort_keys=True))
        if r.get('flags'):
            print('  flags:', ' | '.join(r['flags'].split('\n')).strip())
checks = [r for r in rows if r['kind'] == 'check']
print(f"- checks: {sum(r['ok'] for r in checks)}/{len(checks)} passed")
print()

wall = defaultdict(lambda: defaultdict(float))   # (binary, tier, op) -> {rep: seconds}
rss = defaultdict(int)
for r in rows:
    if r['kind'] == 'run':
        key = (r['binary'], r['tier'], r['label'])
        wall[key][r['rep']] += r['wall_s']
        rss[key] = max(rss[key], r['maxrss_bytes'])

print('| tier | op | old mean (min-max) | new mean (min-max) | diff | peak MB old / new |')
print('| --- | --- | --- | --- | --- | --- |')
for tier in TIERS:
    for op in OPS:
        cells = []
        means = []
        for b in ('old', 'new'):
            v = list(wall[(b, tier, op)].values())
            means.append(statistics.mean(v))
            cells.append(f'{statistics.mean(v):.2f} ({min(v):.2f}-{max(v):.2f})')
        diff = (means[1] / means[0] - 1) * 100
        print(f'| {tier} | {op} | {cells[0]} | {cells[1]} | {diff:+.1f}% | '
              f'{rss[("old", tier, op)] // 1_000_000} / {rss[("new", tier, op)] // 1_000_000} |')

sizes = {}
for r in rows:
    if r['kind'] == 'size' and r['binary'] == 'old':
        sizes[(r['tier'], r['pool'])] = r['archive_bytes']
print()
print('| tier | cargo bytes | rustup bytes |')
print('| --- | --- | --- |')
for tier in TIERS:
    print(f"| {tier} | {sizes.get((tier, 'a'))} | {sizes.get((tier, 'b'))} |")
