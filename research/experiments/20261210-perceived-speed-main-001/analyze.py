# SPDX-License-Identifier: GPL-3.0-or-later
"""perceived-speed-r1 analysis (research/ideas/perceived-speed-r1.md §3, §8). Written before the run.

    analyze.py raw.jsonl summary.json summary.md

Rules (fixed before any data):
- Every time is the median over the repetitions of the wall time; runs with a non-zero exit or a
  failed check are counted and reported, and leave the medians.
- H1 (preview is the whole frame): for every SeedArc archive of a big tree and every sampled frame
  with three small samples (head, mid, tail), spread = max/min of the three medians - 1. H1 holds
  when every such frame has spread < 15%; not enough data when no frame has three samples.
- H2 (smallest previews like verify): on each big tree, every sample of the `smallest` archive has
  a median >= 70% of that archive's `verify` median. H2 holds when it is true on every big tree.
- H3 (listing grows linearly, > 1 s at 100k): `seedarc list` medians on many-1000/10000/100000;
  least-squares slope of log(time) on log(files) in [0.8, 1.3], and the 100k median > 1 s. Both
  parts are reported; H3 holds only when both do.
- H4 (writing and checking matter): cargo `medium`, (extract - verify) / extract > 30%.
- 7-Zip pairs: 1 <-> fastest, 5 <-> medium, 9 <-> smallest; ratio = SeedArc median / 7-Zip median
  for list, the median over samples of the preview, test and full extract.
"""
import json
import math
import statistics
import sys
from collections import defaultdict

PAIRS = {'1': 'fastest', '5': 'medium', '9': 'smallest'}


def med(xs):
    return statistics.median(xs) if xs else None


def main():
    raw, out_json, out_md = sys.argv[1:4]
    rows = [json.loads(l) for l in open(raw, encoding='utf-8') if l.strip()]
    trees = {r['tree']: r for r in rows if r['kind'] == 'tree'}
    packs = {(r['tree'], r['tool'], r['level']): r for r in rows if r['kind'] == 'pack'}
    failures = []
    times = defaultdict(list)  # (tree, tool, level, op) -> walls
    rss = defaultdict(list)
    prev = defaultdict(list)   # (tree, tool, level, sample) -> walls
    sample_info = {}
    checks = []
    for r in rows:
        if r['kind'] not in ('list', 'full', 'preview'):
            continue
        run = r['run']
        bad = run['exit'] != 0 or (r['kind'] == 'preview' and not r['ok'])
        if 'check' in r and not (r['check']['files_equal'] and r['check']['empty_dirs_equal']):
            bad = True
        if 'check' in r:
            checks.append(dict(tree=r['tree'], tool=r['tool'], level=r['level'], **r['check']))
        if bad:
            failures.append({k: r.get(k) for k in ('kind', 'op', 'rep', 'tree', 'tool', 'level', 'sample')}
                            | dict(exit=run['exit']))
            continue
        if r['kind'] == 'preview':
            key = (r['tree'], r['tool'], r['level'], r['sample'])
            prev[key].append(run['wall_s'])
            sample_info[key] = {k: r[k] for k in ('sample_kind', 'frame', 'frame_pos', 'pos', 'size', 'decode')}
            rss[(r['tree'], r['tool'], r['level'], 'preview')].append(run['maxrss_bytes'])
        else:
            key = (r['tree'], r['tool'], r['level'], r['op'])
            times[key].append(run['wall_s'])
            rss[key].append(run['maxrss_bytes'])
    T = {k: med(v) for k, v in times.items()}
    P = {k: med(v) for k, v in prev.items()}

    # H1
    h1_frames = []
    groups = defaultdict(dict)
    for (tree, tool, level, sid), t in P.items():
        info = sample_info[(tree, tool, level, sid)]
        if tool == 'sa' and info['sample_kind'] == 'small':
            groups[(tree, level, info['frame'])][info['pos']] = t
    for (tree, level, frame), g in sorted(groups.items()):
        if len(g) == 3:
            spread = max(g.values()) / min(g.values()) - 1
            h1_frames.append(dict(tree=tree, level=level, frame=frame, spread=round(spread, 4),
                                  medians=g, ok=spread < 0.15))
    h1 = None if not h1_frames else all(f['ok'] for f in h1_frames)

    # H2
    h2_rows = []
    for tree, info in trees.items():
        if info['tree_kind'] != 'big':
            continue
        v = T.get((tree, 'sa', 'smallest', 'test'))
        for (t2, tool, level, sid), t in P.items():
            if (t2, tool, level) == (tree, 'sa', 'smallest') and v:
                h2_rows.append(dict(tree=tree, sample_kind=sample_info[(t2, tool, level, sid)]['sample_kind'],
                                    preview_s=t, verify_s=v, ratio=round(t / v, 4), ok=t >= 0.7 * v))
    h2 = None if not h2_rows else all(r['ok'] for r in h2_rows)

    # H3
    pts = sorted((trees[t]['files'], T[(t, 'sa', 'medium', 'list')]) for t in trees
                 if trees[t]['tree_kind'] == 'many' and (t, 'sa', 'medium', 'list') in T)
    h3 = dict(points=pts)
    if len(pts) >= 2:
        xs = [math.log(n) for n, _ in pts]
        ys = [math.log(t) for _, t in pts]
        mx, my = statistics.mean(xs), statistics.mean(ys)
        slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs)
        top = pts[-1]
        h3.update(slope=round(slope, 4), slope_ok=0.8 <= slope <= 1.3, top_files=top[0], top_s=top[1],
                  top_ok=top[0] >= 100000 and top[1] > 1.0)
        h3['holds'] = h3['slope_ok'] and h3['top_ok']
    else:
        h3['holds'] = None

    # H4
    e, v = T.get(('cargo', 'sa', 'medium', 'extract')), T.get(('cargo', 'sa', 'medium', 'test'))
    h4 = dict(extract_s=e, verify_s=v)
    if e and v:
        h4.update(share=round((e - v) / e, 4), holds=(e - v) / e > 0.30)
    else:
        h4['holds'] = None

    # Tables.
    table = []
    for (tree, tool, level), p in sorted(packs.items()):
        pv = [P[k] for k in P if k[:3] == (tree, tool, level)]
        small = [P[k] for k in P if k[:3] == (tree, tool, level) and sample_info[k]['sample_kind'] == 'small']
        table.append(dict(tree=tree, tool=tool, level=level, archive_bytes=p.get('archive_bytes'),
                          frames=(p.get('method') or {}).get('frames'), blocks=(p.get('method') or {}).get('blocks'),
                          pack_s=p['pack']['wall_s'],
                          list_s=T.get((tree, tool, level, 'list')), describe_s=T.get((tree, tool, level, 'describe')),
                          list_rss=med(rss.get((tree, tool, level, 'list'), [])),
                          preview_small_median_s=med(small), preview_max_s=max(pv) if pv else None,
                          preview_rss=max(rss.get((tree, tool, level, 'preview'), []), default=None),
                          read_s=T.get((tree, tool, level, 'read')), test_s=T.get((tree, tool, level, 'test')),
                          extract_s=T.get((tree, tool, level, 'extract')),
                          extract_rss=med(rss.get((tree, tool, level, 'extract'), []))))
    by = {(r['tree'], r['tool'], r['level']): r for r in table}
    ratios = []
    for tree in trees:
        for lv, tier in PAIRS.items():
            a, b = by.get((tree, 'sa', tier)), by.get((tree, '7z', lv))
            if not a or not b:
                continue
            row = dict(tree=tree, pair=f'{tier}/mx{lv}')
            for k in ('list_s', 'preview_small_median_s', 'test_s', 'extract_s'):
                row[k] = round(a[k] / b[k], 3) if a.get(k) and b.get(k) else None
            ratios.append(row)
    summary = dict(failures=failures, checks=checks, H1=dict(holds=h1, frames=h1_frames),
                   H2=dict(holds=h2, rows=h2_rows), H3=h3, H4=h4, table=table, ratios_vs_7zip=ratios)
    with open(out_json, 'w', encoding='utf-8') as f:
        json.dump(summary, f, indent=1, sort_keys=True, default=str)

    def fmt(x, nd=3):
        return '-' if x is None else (f'{x:.{nd}f}' if isinstance(x, float) else str(x))

    lines = ['# perceived-speed-r1 summary', '',
             f'Failures: {len(failures)}; full-extract checks: {sum(1 for c in checks if c["files_equal"] and c["empty_dirs_equal"])}/{len(checks)} equal.',
             '', f'- H1: {h1} ({len(h1_frames)} frames)', f'- H2: {h2} ({len(h2_rows)} samples)',
             f'- H3: {h3.get("holds")} (slope {h3.get("slope")}, 100k {fmt(h3.get("top_s"))} s)',
             f'- H4: {h4.get("holds")} (share {h4.get("share")})', '',
             '| tree | tool | level | bytes | frames/blocks | list s | describe s | preview small s | preview max s | read s | test s | extract s |',
             '| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |']
    for r in table:
        lines.append(f'| {r["tree"]} | {r["tool"]} | {r["level"]} | {r["archive_bytes"]} | '
                     f'{r["frames"] if r["tool"] == "sa" else r["blocks"]} | {fmt(r["list_s"])} | {fmt(r["describe_s"])} | '
                     f'{fmt(r["preview_small_median_s"])} | {fmt(r["preview_max_s"])} | {fmt(r["read_s"])} | '
                     f'{fmt(r["test_s"])} | {fmt(r["extract_s"])} |')
    lines += ['', '| tree | pair | list | preview small | test | extract |', '| --- | --- | --- | --- | --- | --- |']
    for r in ratios:
        lines.append(f'| {r["tree"]} | {r["pair"]} | {fmt(r["list_s"])} | {fmt(r["preview_small_median_s"])} | '
                     f'{fmt(r["test_s"])} | {fmt(r["extract_s"])} |')
    with open(out_md, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    print(json.dumps(dict(H1=h1, H2=h2, H3=h3.get('holds'), H4=h4.get('holds'), failures=len(failures))))


if __name__ == '__main__':
    main()
