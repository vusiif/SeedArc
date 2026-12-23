# SPDX-License-Identifier: GPL-3.0-or-later
"""Analysis of tier-axis-r0; the rules are those of record.md, fixed before the run.

    axis_analyze.py india.jsonl [us2.jsonl] [--json-out FILE]
"""
import argparse
import json
import math
from statistics import median

FAMILY = {'fastest': 'fastest', 'zstd-6': 'fastest', 'zstd-9': 'fastest', 'zstd-12': 'fastest',
          'zstd-12-128': 'fastest', 'faster': 'fastest'}  # the probe of a point; the others use lzma2-5
TIERS = ('fastest', 'faster', 'medium', 'smaller', 'smallest')


def gmean(values):
    return math.exp(sum(map(math.log, values)) / len(values))


def load(path):
    rows = [json.loads(l) for l in open(path, encoding='utf-8')]
    trees = {r['tree']: r for r in rows if r['kind'] == 'tree'}
    end = [r for r in rows if r['kind'] == 'end']
    bad = [r for r in rows if r['kind'] in ('full', 'sample') and (r['exit'] or r.get('verify_exit', 0))]
    data, spread = {'full': {}, 'sample': {}}, []
    for r in rows:
        if r['kind'] in data and r['exit'] == 0:
            data[r['kind']].setdefault((r['tree'], r['point']), []).append(r)
    unequal = [k for k, v in data['full'].items() if len({r['bytes'] for r in v}) > 1]
    for k, v in data['full'].items():
        spread.append(max(r['wall_s'] for r in v) / min(r['wall_s'] for r in v))
    best = {kind: {k: dict(min(v, key=lambda r: r['wall_s']), cpu=min(r['user_s'] + r['sys_s'] for r in v))
                   for k, v in d.items()} for kind, d in data.items()}
    return dict(trees=trees, **best, ok=bool(end) and not bad and not unequal, failed=len(bad), unequal=unequal,
                spread=dict(median=round(median(spread), 3), worst=round(max(spread), 3)))


def choose(run):
    """The axis: the tiers stay; another point stays if it earns its place between its neighbours."""
    full, trees = run['full'], list(run['trees'])
    points = [p for p in dict.fromkeys(p for _, p in full) if all((t, p) in full for t in trees)]
    mean = {p: (gmean([full[t, p]['wall_s'] / full[t, 'medium']['wall_s'] for t in trees]),
                gmean([full[t, p]['bytes'] / full[t, 'medium']['bytes'] for t in trees])) for p in points}
    grows = lambda a, b: [t for t in trees if full[t, b]['bytes'] > full[t, a]['bytes'] * 1.001]

    def step_ok(a, b):
        worst = max(full[t, b]['bytes'] / full[t, a]['bytes'] for t in trees)
        return (mean[b][0] >= mean[a][0] * 1.15 and mean[b][1] <= mean[a][1] * 0.995
                and len(grows(a, b)) <= 0.1 * len(trees) and worst <= 1.01)

    axis = [p for p in TIERS if p in points]
    for p in sorted((p for p in points if p not in TIERS), key=lambda p: mean[p][0]):
        i = sum(mean[q][0] < mean[p][0] for q in axis)
        if 0 < i < len(axis) and step_ok(axis[i - 1], p) and step_ok(p, axis[i]):
            axis.insert(i, p)
    steps = [dict(frm=a, to=b, ok=step_ok(a, b), larger_on=grows(a, b)) for a, b in zip(axis, axis[1:])]
    return axis, {p: [round(x, 4) for x in mean[p]] for p in points}, steps


def features(run, tree, point):
    """What a program knows before packing: probe results of the sample, plain and packed bytes, workers."""
    t = run['trees'][tree]
    probe = run['sample'].get((tree, FAMILY.get(point, 'lzma2-5')))
    plain, packed = t['plain_bytes'], t['bytes'] - t['plain_bytes']
    full = run['full'][tree, point]
    s = t['sample_bytes']
    return dict(size=plain * probe['bytes'] / s if s else 0, cpu=plain * probe['cpu'] / s / full['workers'] if s else 0,
                packed=packed, whole=t['bytes'])


def fit(run, trees, point):
    """Constants of one point: size factor a; time = c * cpu + d * all bytes."""
    rows = [(features(run, t, point), run['full'][t, point]) for t in trees]
    a = median([(y['bytes'] - x['packed']) / x['size'] for x, y in rows if x['size'] > 0.1 * x['packed']])
    best = None
    for k in range(41):
        d = k * 0.5e-9
        ratios = [max(y['wall_s'] - d * x['whole'], 1e-3) / x['cpu'] for x, y in rows if x['cpu'] > 0]
        c = median(ratios)
        err = median([abs(math.log((c * x['cpu'] + d * x['whole'] + 1e-3) / y['wall_s'])) for x, y in rows])
        if best is None or err < best[0]:
            best = (err, c, d)
    return a, best[1], best[2]


def judge(cases):
    size = sum(abs(c['size'] - 1) <= 0.15 for c in cases) / len(cases)
    near = sum(1 / 1.5 <= c['time'] <= 1.5 for c in cases) / len(cases)
    far = [c for c in cases if not 1 / 3 <= c['time'] <= 3]
    return dict(cases=len(cases), size_within_15pct=round(size, 3), time_within_1_5x=round(near, 3), time_beyond_3x=len(far),
                size_pass=size >= 0.85, time_pass=near >= 0.85 and not far)


def predict(train, test, axis, leave_one_out):
    cases = []
    for t in test['trees']:
        for p in axis:
            if (t, p) not in test['full']:
                continue
            known = [k for k in train['trees'] if not (leave_one_out and k == t)]
            a, c, d = fit(train, known, p)
            x, y = features(test, t, p), test['full'][t, p]
            cases.append(dict(tree=t, point=p, size=round((a * x['size'] + x['packed']) / y['bytes'], 3),
                              time=round((c * x['cpu'] + d * x['whole']) / y['wall_s'], 3)))
    return dict(judge(cases), cases=cases)


ap = argparse.ArgumentParser()
ap.add_argument('india')
ap.add_argument('us2', nargs='?')
ap.add_argument('--json-out')
a = ap.parse_args()
india = load(a.india)
axis, mean, steps = choose(india)
report = dict(integrity={k: india[k] for k in ('ok', 'failed', 'unequal', 'spread')}, mean_time_size=mean, axis=axis, steps=steps,
              india=predict(india, india, axis, True))
if a.us2:
    us2 = load(a.us2)
    here = [p for p in axis if any(q == p for _, q in us2['full'])]
    report['us2_integrity'] = {k: us2[k] for k in ('ok', 'failed', 'unequal', 'spread')}
    report['us2_larger_on'] = [dict(frm=x, to=y, trees=[t for t in us2['trees'] if us2['full'][t, y]['bytes'] >
                               us2['full'][t, x]['bytes'] * 1.001]) for x, y in zip(here, here[1:])]
    report['us2'] = predict(india, us2, here, False)
if a.json_out:
    open(a.json_out, 'w', encoding='utf-8', newline='\n').write(json.dumps(report, indent=1) + '\n')
print(json.dumps({k: ({q: v[q] for q in v if q != 'cases'} if k in ('india', 'us2') else v) for k, v in report.items()}, indent=1))
