# SPDX-License-Identifier: GPL-3.0-or-later
"""E2 analysis (20261205-e2-time-predict-main-001): fit t = a*bytes + b*files per machine and tier
on the calibration trees C1-C3, predict every other tree, apply the pre-registered verdict.

    e2_analyze.py OUT.json MACHINE=RAW.jsonl [MACHINE=RAW.jsonl ...]

Measured value of a case: the median wall time of its runs (every run must have exit 0).
Fit: least squares without an intercept, a and b kept non-negative (if the unconstrained fit makes
one negative, the better of the two one-term fits is used). Error = predicted / measured - 1.
Verdict (fixed before running): at least 90% of all evaluation cases within +-30%, and no case
with predicted / measured outside 0.5-2.
"""
import json
import statistics
import sys

CAL = ('C1', 'C2', 'C3')


def fit(points):
    """points: (bytes, files, seconds). Returns (a, b, how)."""
    sxx = sum(x * x for x, _, _ in points)
    syy = sum(y * y for _, y, _ in points)
    sxy = sum(x * y for x, y, _ in points)
    sxt = sum(x * t for x, _, t in points)
    syt = sum(y * t for _, y, t in points)
    det = sxx * syy - sxy * sxy
    if det > 0:
        a = (sxt * syy - syt * sxy) / det
        b = (syt * sxx - sxt * sxy) / det
        if a >= 0 and b >= 0:
            return a, b, 'both'
    best = None
    for how, (a, b) in (('bytes', (sxt / sxx, 0.0)), ('files', (0.0, syt / syy))):
        sse = sum((a * x + b * y - t) ** 2 for x, y, t in points)
        if best is None or sse < best[0]:
            best = (sse, a, b, how)
    return best[1], best[2], best[3]


def main():
    out = sys.argv[1]
    cases, fits = [], []
    for spec in sys.argv[2:]:
        machine, path = spec.split('=', 1)
        trees, runs = {}, {}
        for line in open(path, encoding='utf-8'):
            row = json.loads(line)
            if row['kind'] == 'tree':
                trees[row['tree']] = row
            elif row['kind'] == 'run':
                if row['exit'] != 0 or row.get('verify_exit', 0) != 0:
                    raise ValueError(f'{machine}: failed run {row["tree"]} {row["tier"]} round {row["round"]}')
                runs.setdefault((row['tree'], row['tier']), []).append(row['wall_s'])
        tiers = sorted({t for _, t in runs})
        for tier in tiers:
            pts = [(trees[c]['bytes'], trees[c]['files'], statistics.median(runs[(c, tier)])) for c in CAL]
            a, b, how = fit(pts)
            fits.append(dict(machine=machine, tier=tier, a_s_per_mib=a * (1 << 20), b_ms_per_file=b * 1000,
                             terms=how, calibration=[dict(tree=c, measured_s=p[2], fitted_s=a * p[0] + b * p[1])
                                                      for c, p in zip(CAL, pts)]))
            for tree in sorted(trees):
                if tree in CAL:
                    continue
                walls = runs[(tree, tier)]
                measured = statistics.median(walls)
                predicted = a * trees[tree]['bytes'] + b * trees[tree]['files']
                cases.append(dict(machine=machine, tree=tree, tier=tier, files=trees[tree]['files'],
                                  bytes=trees[tree]['bytes'], walls=walls, measured_s=measured,
                                  predicted_s=round(predicted, 3), error=round(predicted / measured - 1, 4),
                                  spread=round((max(walls) - min(walls)) / measured, 4)))
    within = sum(abs(c['error']) <= 0.30 for c in cases)
    worst = max(cases, key=lambda c: max(c['predicted_s'] / c['measured_s'], c['measured_s'] / c['predicted_s']))
    ratio = max(worst['predicted_s'] / worst['measured_s'], worst['measured_s'] / worst['predicted_s'])
    verdict = dict(cases=len(cases), within_30=within, share_within_30=round(within / len(cases), 4),
                   worst_ratio=round(ratio, 3), worst_case=f"{worst['machine']} {worst['tree']} {worst['tier']}",
                   passed=within >= 0.9 * len(cases) and ratio <= 2)
    for m in sorted({c['machine'] for c in cases}):
        mc = [c for c in cases if c['machine'] == m]
        verdict['within_30_' + m] = f'{sum(abs(c["error"]) <= 0.30 for c in mc)}/{len(mc)}'
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(dict(verdict=verdict, fits=fits, cases=cases), f, indent=1, sort_keys=True)
        f.write('\n')
    print(json.dumps(verdict))
    for c in cases:
        print(f"{c['machine']:6} {c['tree']:8} {c['tier']:9} measured {c['measured_s']:8.2f} "
              f"predicted {c['predicted_s']:8.2f} error {c['error']:+.1%}")


if __name__ == '__main__':
    main()
