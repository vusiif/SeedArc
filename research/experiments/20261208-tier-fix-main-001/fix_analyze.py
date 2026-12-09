# SPDX-License-Identifier: GPL-3.0-or-later
"""tier-fix-r1 analysis, the selection rule of record.md, written before any India result.

    fix_analyze.py RAW1.jsonl RAW2.jsonl [MEM.jsonl] OUT.json
"""
import json
import sys

FASTEST = 'solid/zstd-3/g1-r0/frame-32MiB/dedup'
MEDIUM = 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup'


def load(path):
    return [json.loads(l) for l in open(path, encoding='utf-8') if l.strip()]


def main():
    args = sys.argv[1:]
    out = args[-1]
    raws = args[:2]
    mem = args[2] if len(args) == 4 else None
    walls, sizes = {}, {}
    for path in raws:
        for r in load(path):
            if r.get('kind') != 'pack':
                continue
            if r['exit'] != 0:
                raise SystemExit(f'pack failed: {r["tree"]} {r["recipe"]}')
            key = (r['tree'], r['recipe'])
            walls.setdefault(key, []).append(r['wall_s'])
            if sizes.setdefault(key, r['archive_bytes']) != r['archive_bytes']:
                raise SystemExit(f'archive size differs between repetitions: {key}')
    trees = sorted({t for t, _ in walls})
    recipes = sorted({r for _, r in walls})
    t = {k: sum(v) / len(v) for k, v in walls.items()}
    table = {tr: {rc: dict(wall_s=round(t[tr, rc], 2), walls=walls[tr, rc], bytes=sizes[tr, rc])
                  for rc in recipes} for tr in trees}
    verdicts = {}
    for c in recipes:
        if c in (FASTEST, MEDIUM):
            continue
        why = []
        for tr in trees:
            if t[tr, c] > 0.75 * t[tr, MEDIUM]:
                why.append(f'{tr}: {t[tr, c]:.1f} s > 0.75 x medium {t[tr, MEDIUM]:.1f} s')
            if sizes[tr, c] > sizes[tr, FASTEST]:
                why.append(f'{tr}: larger than fastest')
            if sizes[tr, c] < 0.995 * sizes[tr, MEDIUM]:
                why.append(f'{tr}: more than 0.5% smaller than medium')
        verdicts[c] = dict(qualifies=not why, reasons=why)
    ok = [c for c, v in verdicts.items() if v['qualifies']]
    pick = None
    if ok:
        ok.sort(key=lambda c: sizes['all', c])
        pick = ok[0]
        if len(ok) > 1 and sizes['all', ok[1]] <= sizes['all', ok[0]] * 1.001 and t['all', ok[1]] < t['all', ok[0]]:
            pick = ok[1]
    result = dict(table=table, verdicts=verdicts, pick=pick)
    if mem:
        rows = load(mem)
        result['h5'] = [dict(case=r['case'], recipe=r['recipe'], exit=r['exit'], peak=r['maxrss_bytes'],
                             estimate=r['estimate'],
                             estimate_covers=r['estimate'] is not None and r['estimate'] >= r['maxrss_bytes'],
                             ratio=round(r['estimate'] / r['maxrss_bytes'], 3) if r['estimate'] else None)
                        for r in rows]
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(result, f, indent=1, sort_keys=True)
    print(json.dumps(dict(pick=pick, qualifying=ok), indent=1))


main()
