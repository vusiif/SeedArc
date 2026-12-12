# SPDX-License-Identifier: GPL-3.0-or-later
"""Analysis of the P5 run (record.md, "预先登记的取值规则").

    p5_analyze.py raw.jsonl analysis.json

Per tree x tier and op (verify, extract): median wall over the repetitions for every jobs value,
its ratio to the fastest, median user+sys CPU and the largest peak RSS. The default is the smallest
jobs value (in the order given to the run) whose median is within 1.10 x the fastest on every
tree x tier, checked separately for verify and extract. 7-Zip -mx=5 rows are reported as the
reference. Also checks: every exit code 0, every repetition-1 extract equal to the tree.
"""
import json
import statistics
import sys
from collections import defaultdict

LIMIT = 1.10


def main(raw, out):
    rows = [json.loads(l) for l in open(raw, encoding='utf-8')]
    start = next(r for r in rows if r['kind'] == 'start')
    order = start['jobs']
    trees = {r['tree']: r for r in rows if r['kind'] == 'tree'}
    packs = {(r['tree'], r['tool'], r['level']): r for r in rows if r['kind'] == 'pack'}
    runs = [r for r in rows if r['kind'] in ('verify', 'extract')]
    bad = [dict(rep=r['rep'], tree=r['tree'], level=r['level'], jobs=r['jobs'], kind=r['kind'], exit=r['run']['exit'])
           for r in runs if r['run']['exit'] != 0]
    checks = [r['check'] for r in runs if 'check' in r]
    groups = defaultdict(list)
    for r in runs:
        groups[(r['kind'], r['tree'], r['tool'], r['level'], r['jobs'])].append(r['run'])
    table = []
    cells = sorted({(k[0], k[1], k[2], k[3]) for k in groups})
    for op, tree, tool, level in cells:
        jobs = order if tool == 'sa' else ['default']
        stats = {}
        for j in jobs:
            g = groups.get((op, tree, tool, level, j), [])
            if not g:
                continue
            stats[j] = dict(n=len(g), wall_median=round(statistics.median(x['wall_s'] for x in g), 3),
                            wall_min=round(min(x['wall_s'] for x in g), 3),
                            cpu_median=round(statistics.median(x['user_s'] + x['sys_s'] for x in g), 3),
                            rss_max_mib=round(max(x['maxrss_bytes'] for x in g) / 2**20, 1))
        best = min(s['wall_median'] for s in stats.values())
        for s in stats.values():
            s['ratio'] = round(s['wall_median'] / best, 3)
        pack = packs.get((tree, tool, level), {})
        table.append(dict(op=op, tree=tree, tool=tool, level=level, frames=(pack.get('method') or {}).get('frames'),
                          archive_bytes=pack.get('archive_bytes'), stats=stats))
    pick = {}
    for op in ('verify', 'extract'):
        ok = None
        failing = {}
        for j in order:
            miss = [f"{t['tree']}/{t['level']}" for t in table
                    if t['op'] == op and t['tool'] == 'sa' and t['stats'][j]['ratio'] > LIMIT]
            failing[j] = miss
            if not miss and ok is None:
                ok = j
        pick[op] = dict(default=ok, failing=failing)
    result = dict(jobs_order=order, cpus=start.get('cpus'), mem_available=start.get('mem_available'),
                  trees={k: dict(files=v['files'], bytes=v['bytes']) for k, v in trees.items()},
                  nonzero_exits=bad, extract_checks=len(checks),
                  extract_checks_equal=all(c['files_equal'] and c['empty_dirs_equal'] for c in checks),
                  pick=pick, table=table)
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(result, f, indent=1)
        f.write('\n')
    print('exits nonzero', len(bad), 'checks', len(checks), result['extract_checks_equal'])
    for op in ('extract', 'verify'):
        print(f'== {op}: default by rule = {pick[op]["default"]}')
        for j, miss in pick[op]['failing'].items():
            print(f'   jobs {j}: over {LIMIT} on {len(miss)}: {", ".join(miss)}')
        for t in (t for t in table if t['op'] == op):
            cols = '  '.join(f"{j}:{s['wall_median']:.2f}s x{s['ratio']:.2f} {s['rss_max_mib']:.0f}M"
                             for j, s in t['stats'].items())
            print(f"   {t['tree']:<11}{t['tool']} {t['level']:<9} frames={t['frames']}  {cols}")


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
