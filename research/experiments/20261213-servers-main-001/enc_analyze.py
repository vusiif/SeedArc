# SPDX-License-Identifier: GPL-3.0-or-later
"""Analysis for research/experiments/20261212-rev002-servers-main-001 (India part), with the rules
fixed in record.md before the run:

- correctness: every pack exit 0, every verify exit 0, old / new byte-identical in every
  repetition x tree x tier;
- memory: median peak RSS over the repetitions per tree x tier, new / old; ratios > 1.02 listed;
- time: median wall per tree x tier, new / old; ratios > 1.05 listed as regressions to look at.

    enc_analyze.py raw.jsonl [--json out.json]   (prints a Markdown table)
"""
import argparse
import json
from collections import defaultdict
from statistics import median


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('raw')
    ap.add_argument('--json')
    a = ap.parse_args()
    rows = [json.loads(l) for l in open(a.raw, encoding='utf-8')]
    packs = [r for r in rows if r['kind'] == 'pack']
    ident = [r for r in rows if r['kind'] == 'identity']
    end = next(r for r in rows if r['kind'] == 'end')
    failures = [r for r in packs if r['run']['exit'] != 0 or ('verify' in r and r['verify']['exit'] != 0)]
    not_identical = [r for r in ident if not r['identical']]
    groups = defaultdict(lambda: defaultdict(list))
    for r in packs:
        groups[(r['tree'], r['tier'])][r['bin']].append(r)
    table = []
    for (tree, tier), by in groups.items():
        o, n = by['old'], by['new']
        rss_o = median(x['run']['maxrss_bytes'] for x in o)
        rss_n = median(x['run']['maxrss_bytes'] for x in n)
        wall_o = median(x['run']['wall_s'] for x in o)
        wall_n = median(x['run']['wall_s'] for x in n)
        table.append(dict(tree=tree, tier=tier, reps=min(len(o), len(n)), archive_bytes=n[0].get('archive_bytes'),
                          rss_old_mib=round(rss_o / 2**20), rss_new_mib=round(rss_n / 2**20),
                          rss_ratio=round(rss_n / rss_o, 3), wall_old_s=round(wall_o, 2),
                          wall_new_s=round(wall_n, 2), wall_ratio=round(wall_n / wall_o, 3),
                          rss_range_old=[round(min(x['run']['maxrss_bytes'] for x in o) / 2**20),
                                         round(max(x['run']['maxrss_bytes'] for x in o) / 2**20)],
                          rss_range_new=[round(min(x['run']['maxrss_bytes'] for x in n) / 2**20),
                                         round(max(x['run']['maxrss_bytes'] for x in n) / 2**20)]))
    verdict = dict(pack_or_verify_failures=len(failures), byte_mismatches=len(not_identical),
                   identity_checks=len(ident), end=end,
                   rss_over_1_02=[(t['tree'], t['tier'], t['rss_ratio']) for t in table if t['rss_ratio'] > 1.02],
                   wall_over_1_05=[(t['tree'], t['tier'], t['wall_ratio']) for t in table if t['wall_ratio'] > 1.05])
    print('| tree | tier | archive B | peak RSS old / new MiB | new/old | wall old / new s | new/old |')
    print('| --- | --- | ---: | ---: | ---: | ---: | ---: |')
    for t in table:
        print(f"| {t['tree']} | {t['tier']} | {t['archive_bytes']:,} | {t['rss_old_mib']} / {t['rss_new_mib']} | "
              f"{t['rss_ratio']:.3f} | {t['wall_old_s']} / {t['wall_new_s']} | {t['wall_ratio']:.3f} |")
    print()
    print(json.dumps(verdict, indent=1))
    if a.json:
        with open(a.json, 'w', encoding='utf-8') as f:
            json.dump(dict(table=table, verdict=verdict), f, indent=1, sort_keys=True)
            f.write('\n')


if __name__ == '__main__':
    main()
