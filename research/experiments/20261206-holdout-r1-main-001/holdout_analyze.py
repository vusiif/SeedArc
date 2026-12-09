# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r1 verdicts (20261206-holdout-r1-main-001), written before any result existed.

    python -I -B holdout_analyze.py raw.jsonl analysis.json

Applies research/ideas/holdout-r1.md §2 exactly:
  H1  every SeedArc run packs (exit 0), verifies and extracts byte-identical to the manifest;
  H2  per pool, archive bytes fastest >= faster >= medium >= smaller >= smallest; an inversion of at
      most 0.5% is tolerated, a larger one fails;
  H3  per pool, pack wall time fastest < faster < medium < smaller (smaller vs smallest not judged);
      an inversion of less than 10% is "within drift", a larger one fails;
  H4  media pool: every tier's archive <= raw bytes x 1.005 + 1 MiB;
  H5  per constraint case: describe's max_frame_raw_bytes <= --max-extract; peak RSS of verify and of
      extract <= --max-decode-memory; peak RSS of compress <= --max-pack-memory; and the recipe is the
      rule pick of cases.json.
External references are tabulated, not judged.
"""
import json
from pathlib import Path
import sys

TIERS = ['fastest', 'faster', 'medium', 'smaller', 'smallest']
MiB = 1024 * 1024


def within(value, limit):
    return value is not None and value <= limit  # not measured counts as a failure


def main():
    raw, out = Path(sys.argv[1]), Path(sys.argv[2])
    rows = [json.loads(l) for l in raw.read_text(encoding='utf-8').splitlines() if l.strip()]
    pools = {r['pool']: r for r in rows if r['kind'] == 'pool'}
    runs = {}
    for r in rows:
        if r['kind'] in ('seedarc', 'external'):
            runs[(r['pool'], r['run'])] = r  # the last row of a resumed run wins
    seedarc = [r for r in runs.values() if r['kind'] == 'seedarc']
    result = dict(pools={p: dict(files=v['files'], bytes=v['bytes']) for p, v in pools.items()})

    h1 = [dict(pool=r['pool'], run=r['run'], pack_exit=r['exit'], roundtrip=r.get('roundtrip'),
               verify_exit=r.get('verify', {}).get('exit'), extract_exit=r.get('extract', {}).get('exit'))
          for r in seedarc if not (r['exit'] == 0 and r.get('roundtrip_ok'))]
    result['H1'] = dict(runs=len(seedarc), failures=h1, pass_=not h1)

    def tier(pool, t):
        return runs.get((pool, 'tier-' + t))

    h2, h3 = [], []
    for pool in pools:
        for a, b in zip(TIERS, TIERS[1:]):
            ra, rb = tier(pool, a), tier(pool, b)
            if not (ra and rb and ra['exit'] == 0 and rb['exit'] == 0):
                h2.append(dict(pool=pool, pair=[a, b], verdict='missing'))
                continue
            x, y = ra['archive_bytes'], rb['archive_bytes']
            v = 'ok' if y <= x else 'tolerated' if y <= x * 1.005 else 'fail'
            h2.append(dict(pool=pool, pair=[a, b], bytes=[x, y], ratio=round(y / x, 5), verdict=v))
            if b != 'smallest':
                s, t = ra['pack']['wall_s'], rb['pack']['wall_s']
                v = 'ok' if s < t else 'within drift' if s <= t * 1.10 else 'fail'
                h3.append(dict(pool=pool, pair=[a, b], wall_s=[s, t], verdict=v))
    result['H2'] = dict(pairs=h2, pass_=all(p['verdict'] in ('ok', 'tolerated') for p in h2))
    result['H3'] = dict(pairs=h3, pass_=bool(h3) and all(p['verdict'] in ('ok', 'within drift') for p in h3))

    h4 = []
    if 'media' in pools:
        limit = pools['media']['bytes'] * 1.005 + MiB
        for t in TIERS:
            r = tier('media', t)
            got = r['archive_bytes'] if r and r['exit'] == 0 else None
            h4.append(dict(tier=t, archive_bytes=got, ratio=round(got / pools['media']['bytes'], 5) if got else None,
                           verdict='missing' if got is None else 'ok' if got <= limit else 'fail'))
    result['H4'] = dict(rows=h4, pass_=bool(h4) and all(r['verdict'] == 'ok' for r in h4))

    h5 = []
    for r in seedarc:
        if not r['run'].startswith('case-'):
            continue
        args = dict(zip(r['args'][::2], r['args'][1::2])) if '--fast-decode' not in r['args'] else {}
        checks = dict(recipe_is_rule_pick=r.get('recipe') == r['expect'])
        if r['exit'] == 0:
            if '--max-extract' in args:
                checks['max_frame_within_Z'] = within(r['describe'].get('max_frame_raw_bytes'), int(args['--max-extract']))
            if '--max-decode-memory' in args:
                d = int(args['--max-decode-memory'])
                checks['verify_rss_within_D'] = within(r['verify']['maxrss_bytes'], d)
                checks['extract_rss_within_D'] = within(r['extract']['maxrss_bytes'], d)
            if '--max-pack-memory' in args:
                checks['pack_rss_within_M'] = within(r['pack']['maxrss_bytes'], int(args['--max-pack-memory']))
        h5.append(dict(pool=r['pool'], run=r['run'], recipe=r.get('recipe'), constraints=r.get('constraints'),
                       max_frame_raw_bytes=r.get('describe', {}).get('max_frame_raw_bytes'),
                       pack_rss=r['pack']['maxrss_bytes'], verify_rss=r.get('verify', {}).get('maxrss_bytes'),
                       extract_rss=r.get('extract', {}).get('maxrss_bytes'), checks=checks,
                       verdict='ok' if r['exit'] == 0 and all(checks.values()) else 'fail'))
    result['H5'] = dict(rows=h5, pass_=bool(h5) and all(r['verdict'] == 'ok' for r in h5))

    table = []
    for (pool, run), r in sorted(runs.items()):
        if r['kind'] == 'seedarc' and r['run'].startswith('tier-') or r['kind'] == 'external':
            pack = r['pack'] if r['kind'] == 'seedarc' else r
            table.append(dict(pool=pool, run=run, exit=r['exit'], archive_bytes=r.get('archive_bytes'),
                              ratio=round(r['archive_bytes'] / pools[pool]['bytes'], 5) if r.get('archive_bytes') else None,
                              pack_wall_s=pack['wall_s'], pack_rss=pack['maxrss_bytes'],
                              verify_wall_s=r.get('verify', {}).get('wall_s'), extract_wall_s=r.get('extract', {}).get('wall_s')))
    result['size_time_table'] = table
    out.write_text(json.dumps(result, indent=1, sort_keys=True) + '\n', encoding='utf-8', newline='\n')
    print(json.dumps({h: result[h]['pass_'] for h in ('H1', 'H2', 'H3', 'H4', 'H5')}))


if __name__ == '__main__':
    main()
