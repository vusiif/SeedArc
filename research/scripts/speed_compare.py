# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the SeedArc cells of two speed_matrix.py runs (DEV-047: CRC32C retest).

  python -I research/scripts/speed_compare.py BEFORE_RAW_JSONL AFTER_RAW_JSONL > compare.md

Per tree and recipe: archive bytes (must be equal: the change must not touch the bytes), pack
wall clock (process), decode (verify's decode_wall_ms), 90% extraction, peak RSS; the 75%
budget reruns are compared as their own row. Only cells present in both runs are listed.
"""
import json
import sys


def load(path):
    rows = [json.loads(line) for line in open(path, encoding='utf-8')]
    packs, probes = {}, {}
    for r in rows:
        if not r['cell'].startswith('seedarc '):
            continue
        if 'archive_bytes' in r:
            packs[(r['tree'], r['cell'], bool(r.get('budget_bytes')))] = r
        elif r.get('op') == 'full decode':
            probes[(r['tree'], r['cell'], 'decode')] = r.get('decode_wall_s', r['wall_s'])
        elif r.get('op') == 'extract 90%':
            probes[(r['tree'], r['cell'], 'x90')] = r['wall_s']
    return packs, probes


def short(cell):
    return (cell.replace('seedarc solid/lzma2-9e', '9e').replace('/g1-r0/frame-', ' ')
            .replace('/dedup', '').replace('-dict', ' dict'))


def main(before, after):
    bp, bq = load(before)
    ap, aq = load(after)
    trees = list(dict.fromkeys(k[0] for k in ap))
    differ = 0
    for tree in trees:
        print(f'### {tree}\n')
        print('| 配方 | 线程 | 字节相同 | 打包 s 前 → 后 | 解码 s 前 → 后 | 提取 90% s 前 → 后 | 峰值 MiB 前 → 后 |')
        print('| --- | --- | --- | ---: | ---: | ---: | ---: |')
        for key, a in ap.items():
            if key[0] != tree or key not in bp:
                continue
            b = bp[key]
            same = a['archive_sha256'] == b['archive_sha256']
            differ += not same
            auto = a.get('jobs_auto')
            threads = f"auto→{auto['chosen']}{'，75%' if key[2] else ''}" if auto else str(a.get('jobs'))
            pk = (tree, key[1])
            dec = '' if key[2] else f"{bq.get(pk + ('decode',), '')} → {aq.get(pk + ('decode',), '')}"
            x90 = '' if key[2] else f"{bq.get(pk + ('x90',), '')} → {aq.get(pk + ('x90',), '')}"
            print(f"| {short(key[1])} | {threads} | {'是' if same else '**否**'} | {b['wall_s']:.1f} → {a['wall_s']:.1f} | "
                  f"{dec} | {x90} | {(b['peak_bytes'] or 0) / 2**20:,.0f} → {(a['peak_bytes'] or 0) / 2**20:,.0f} |")
        print()
    print(f'归档不同的格子：{differ}')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
