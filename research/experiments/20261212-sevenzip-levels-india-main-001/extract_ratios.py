# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract wall time, SeedArc against 7-Zip, from group A repetition 1 (the only one that extracts).
The fixed analyze.py of sevenzip-levels-r1 does not report extract; this adds it, nothing else.

    extract_ratios.py raw.jsonl
"""
import json
import sys

PAIRS = [('1', 'fastest'), ('3', 'faster'), ('5', 'medium'), ('7', 'smaller'), ('9', 'smallest')]
rows = [json.loads(l) for l in open(sys.argv[1], encoding='utf-8')]
rows = [r for r in rows if r.get('kind') == 'pack']
fails = [(r['group'], r['tree'], r['tool'], r['level']) for r in rows
         if r['pack']['exit'] or r.get('test', {}).get('exit')
         or (r.get('extract') and r['extract']['exit'])
         or (r.get('extract_check') and not r['extract_check']['tree_equal'])]
print('failures:', fails or 'none')
print('extract wall s, SeedArc / 7-Zip = ratio (group A, repetition 1, SeedArc --jobs auto)')
for tree in sorted({r['tree'] for r in rows}):
    cells = []
    for z, s in PAIRS:
        a = next(r for r in rows if r['group'] == 'A' and r['rep'] == 1 and r['tree'] == tree and r['tool'] == '7z' and r['level'] == z)
        b = next(r for r in rows if r['group'] == 'A' and r['rep'] == 1 and r['tree'] == tree and r['tool'] == 'sa' and r['level'] == s)
        x, y = b['extract']['wall_s'], a['extract']['wall_s']
        cells.append(f'{s} {x:.1f}/{y:.1f}={x / y:.2f}')
    print(f'{tree:<7}', ' | '.join(cells))
