# SPDX-License-Identifier: GPL-3.0-or-later
"""sevenzip-levels-r1 analysis, fixed before any result (plan §5).

    analyze.py MACHINE=raw.jsonl [MACHINE=raw.jsonl ...] --out summary.json [--md summary.md]

Per machine and tree, group A uses the median of its repetitions. It writes:
1. pairs: SeedArc / 7-Zip ratios of size, pack wall, test wall and pack peak RSS for each named pair
   (1-fastest, 3-faster, 5-medium, 7-smaller, 9-smallest);
2. dominance: a point is dominated when the other tool has a point no larger and no slower
   (pack wall); size within 0.1% and time within 5% count as a tie, not dominance;
3. single-thread pairs (group B) and the 7-Zip filter effect (group C: -mf=off against group A);
4. consistency: for each pair and quantity, whether every machine gives the same direction
   (ratio above 1 or below 1, ties counted as either).
Any failed pack, test or extract check is listed under `failures`; failed archives are left out of
the medians. Nothing here decides who wins.
"""
import argparse
import json
from pathlib import Path
from statistics import median

PAIRS = [('1', 'fastest'), ('3', 'faster'), ('5', 'medium'), ('7', 'smaller'), ('9', 'smallest')]
SIZE_TIE, TIME_TIE = 0.001, 0.05


def load(path):
    return [json.loads(l) for l in Path(path).read_text().splitlines() if l.strip()]


def ok(r):
    good = r['pack']['exit'] == 0 and 'archive_bytes' in r and r.get('test', {}).get('exit') == 0
    if 'extract_check' in r or 'extract' in r:
        good = good and r.get('extract', {}).get('exit') == 0 and r.get('extract_check', {}).get('tree_equal') is True
    return good


def point(rows):
    return dict(n=len(rows), bytes=median(r['archive_bytes'] for r in rows),
                pack_s=median(r['pack']['wall_s'] for r in rows),
                pack_cpu_s=median(r['pack']['user_s'] + r['pack']['sys_s'] for r in rows),
                test_s=median(r['test']['wall_s'] for r in rows),
                pack_rss=median(r['pack']['maxrss_bytes'] for r in rows),
                test_rss=median(r['test']['maxrss_bytes'] for r in rows),
                method=rows[0].get('method'))


def ratio(a, b):
    return round(a / b, 4) if b else None


def dominates(p, q):
    """p dominates q: no larger and no slower, and not a tie on both."""
    size_tie = abs(p['bytes'] - q['bytes']) <= SIZE_TIE * q['bytes']
    time_tie = abs(p['pack_s'] - q['pack_s']) <= TIME_TIE * q['pack_s']
    no_larger = p['bytes'] <= q['bytes'] or size_tie
    no_slower = p['pack_s'] <= q['pack_s'] or time_tie
    return no_larger and no_slower and not (size_tie and time_tie)


def machine_summary(rows):
    failures = [dict(group=r['group'], rep=r['rep'], tree=r['tree'], tool=r['tool'], level=r['level'],
                     args=r['args'], pack_exit=r['pack']['exit'], test_exit=r.get('test', {}).get('exit'),
                     extract=r.get('extract_check')) for r in rows if r.get('kind') == 'pack' and not ok(r)]
    packs = [r for r in rows if r.get('kind') == 'pack' and ok(r)]
    floor = next((r['maxrss_bytes'] for r in rows if r.get('kind') == 'floor'), None)
    start = next((r for r in rows if r.get('kind') == 'start'), {})
    trees = sorted({r['tree'] for r in packs})
    out = dict(start=start, rss_floor_bytes=floor, failures=failures, trees={})
    for tree in trees:
        def pts(group, tool, level, args=None):
            sel = [r for r in packs if r['group'] == group and r['tree'] == tree and r['tool'] == tool
                   and r['level'] == level and (args is None or r['args'] == args)]
            return point(sel) if sel else None
        t = dict(pairs=[], single_thread=[], filter_off=[], dominated=dict(sevenzip=[], seedarc=[]))
        a7 = {lv: pts('A', '7z', lv) for lv, _ in PAIRS}
        asa = {tier: pts('A', 'sa', tier) for _, tier in PAIRS}
        for lv, tier in PAIRS:
            p, q = asa[tier], a7[lv]
            if p and q:
                t['pairs'].append(dict(sevenzip=lv, tier=tier, seedarc_point=p, sevenzip_point=q,
                                       size=ratio(p['bytes'], q['bytes']), pack=ratio(p['pack_s'], q['pack_s']),
                                       test=ratio(p['test_s'], q['test_s']), pack_rss=ratio(p['pack_rss'], q['pack_rss'])))
            b7, bsa = pts('B', '7z', lv), pts('B', 'sa', tier)
            if b7 and bsa:
                t['single_thread'].append(dict(sevenzip=lv, tier=tier, size=ratio(bsa['bytes'], b7['bytes']),
                                               pack=ratio(bsa['pack_s'], b7['pack_s']),
                                               seedarc_point=bsa, sevenzip_point=b7))
            c7 = pts('C', '7z', lv, ['-mf=off'])
            if c7 and q:
                t['filter_off'].append(dict(sevenzip=lv, size_off_over_on=ratio(c7['bytes'], q['bytes']),
                                            pack_off_over_on=ratio(c7['pack_s'], q['pack_s']),
                                            seedarc_over_off=ratio(p['bytes'], c7['bytes']) if p else None,
                                            method_on=q['method'], method_off=c7['method']))
        for lv, q in a7.items():
            if q and any(p and dominates(p, q) for p in asa.values()):
                t['dominated']['sevenzip'].append(lv)
        for tier, p in asa.items():
            if p and any(q and dominates(q, p) for q in a7.values()):
                t['dominated']['seedarc'].append(tier)
        out['trees'][tree] = t
    return out


def consistency(machines):
    result = {}
    names = list(machines)
    trees = set.intersection(*(set(m['trees']) for m in machines.values())) if machines else set()
    for tree in sorted(trees):
        for lv, tier in PAIRS:
            for qty in ('size', 'pack', 'test', 'pack_rss'):
                vals = []
                for n in names:
                    pair = next((p for p in machines[n]['trees'][tree]['pairs'] if p['tier'] == tier), None)
                    vals.append(pair[qty] if pair else None)
                if None in vals:
                    continue
                tie = SIZE_TIE if qty == 'size' else TIME_TIE
                above = all(v >= 1 - tie for v in vals)
                below = all(v <= 1 + tie for v in vals)
                result[f'{tree}/{tier}/{qty}'] = dict(values=dict(zip(names, vals)), same_direction=above or below)
    return result


def markdown(summary):
    lines = []
    for machine, m in summary['machines'].items():
        lines.append(f'## {machine}\n')
        if m['failures']:
            lines.append(f'**Failures: {len(m["failures"])}** (see summary.json)\n')
        for tree, t in m['trees'].items():
            lines.append(f'### {tree}\n')
            lines.append('| 7z | tier | 7z MB / s | SeedArc MB / s | size | pack | test | pack RSS |')
            lines.append('| --- | --- | --- | --- | ---: | ---: | ---: | ---: |')
            for p in t['pairs']:
                a, b = p['sevenzip_point'], p['seedarc_point']
                lines.append(f"| -mx={p['sevenzip']} | {p['tier']} | {a['bytes'] / 1e6:.2f} / {a['pack_s']:.1f} | "
                             f"{b['bytes'] / 1e6:.2f} / {b['pack_s']:.1f} | {p['size']} | {p['pack']} | {p['test']} | "
                             f"{p['pack_rss']} |")
            d = t['dominated']
            lines.append(f"\nDominated 7-Zip levels: {d['sevenzip'] or 'none'}; dominated tiers: {d['seedarc'] or 'none'}\n")
    unstable = [k for k, v in summary['consistency'].items() if not v['same_direction']]
    if summary['consistency']:
        lines.append(f'Machine-dependent directions: {unstable or "none"}\n')
    return '\n'.join(lines) + '\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs', nargs='+', help='MACHINE=raw.jsonl')
    ap.add_argument('--out', required=True)
    ap.add_argument('--md')
    a = ap.parse_args()
    machines = {}
    for spec in a.runs:
        name, _, path = spec.partition('=')
        machines[name] = machine_summary(load(path))
    summary = dict(machines=machines, consistency=consistency(machines) if len(machines) > 1 else {})
    Path(a.out).write_text(json.dumps(summary, indent=1, sort_keys=True) + '\n')
    if a.md:
        Path(a.md).write_text(markdown(summary), encoding='utf-8')


if __name__ == '__main__':
    main()
