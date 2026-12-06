# SPDX-License-Identifier: GPL-3.0-or-later
"""T4 analysis (20261206-t4-constraint-rules-main-001).

    t4_analyze.py plan.json RAW.jsonl OUT.json

For every case and tree: the rule pick's complete archive bytes against the smallest of its
neighbours that meet the same constraint. Gap = rule / best neighbour - 1 (0 or less: the rule
pick is the smallest). Verdict (fixed before running, r1 §6 T4): each case and tree passes when the
gap is at most 1%; a larger gap needs a written reason or a rule change. Every pack must have exit
0, and every rule pick must verify.
"""
import json
import sys


def main():
    plan = json.load(open(sys.argv[1], encoding='utf-8'))
    size = {}
    for line in open(sys.argv[2], encoding='utf-8'):
        row = json.loads(line)
        if row['kind'] != 'pack':
            continue
        if row['exit'] != 0 or row.get('verify_exit', 0) != 0:
            raise ValueError(f'failed pack: {row["tree"]} {row["recipe"]}')
        size[(row['tree'], row['recipe'])] = row['archive_bytes']
    trees = sorted({t for t, _ in size})
    results = []
    for case in plan['cases']:
        for tree in trees:
            rule = size[(tree, case['rule'])]
            ns = [(size[(tree, n['recipe'])], n['change'], n['recipe']) for n in case['neighbours']]
            best = min(ns)
            gap = rule / best[0] - 1
            results.append(dict(case=case['case'], tree=tree, rule=case['rule'], rule_bytes=rule,
                                best_neighbour=best[2], best_change=best[1], best_bytes=best[0],
                                gap=round(gap, 5), passed=gap <= 0.01,
                                neighbours={r: s for s, _, r in ns}))
    failed = [r for r in results if not r['passed']]
    verdict = dict(case_trees=len(results), passed=len(results) - len(failed),
                   failed=[f"{r['case']} {r['tree']} {r['gap']:+.2%} ({r['best_change']})" for r in failed])
    with open(sys.argv[3], 'w', encoding='utf-8') as f:
        json.dump(dict(verdict=verdict, results=results), f, indent=1, sort_keys=True)
        f.write('\n')
    print(json.dumps(verdict, indent=1))
    for r in results:
        print(f"{r['case']:14} {r['tree']:7} rule {r['rule_bytes']:>11,} best {r['best_bytes']:>11,} "
              f"gap {r['gap']:+.2%}  {'ok' if r['passed'] else 'OVER'}  best: {r['best_change']}")


if __name__ == '__main__':
    main()
