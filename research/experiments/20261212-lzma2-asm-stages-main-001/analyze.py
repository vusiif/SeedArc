# SPDX-License-Identifier: GPL-3.0-or-later
"""Summaries for research/experiments/20261212-lzma2-asm-stages-main-001.

    python -I -B analyze.py RAW_JSONL OUT_JSON [--lzma2-mt RAW_JSONL_OF_LZMA2_MT]

Reads the local (local_run.py) and the India (stages_task.py) formats. Decoders: median wall of
the codec call per stream and implementation, the ratios to liblzma, and the pre-registered rule
(asm / liblzma <= 0.85 on every 0/1 stream). Stages: medians per tree, tier and jobs. 7-Zip and
copies (India): medians per tree, level and operation. With --lzma2-mt, the encoded stream SHA-256
are compared with that run's.
"""
import json
import statistics
import sys
from collections import defaultdict

RULE = 0.85


def bench_of(row):
    if 'bench' in row and row['bench']:
        return row['bench']
    return (row.get('lines') or [{}])[-1]


def med(values):
    values = [v for v in values if v is not None]
    return round(statistics.median(values), 4) if values else None


def main(raw_path, out_path, mt_path=None):
    rows = [json.loads(l) for l in open(raw_path, encoding='utf-8')]
    out = {'failures': sum(1 for r in rows if r.get('exit'))}
    start = next((r for r in rows if r['kind'] == 'start'), {})
    out['host'] = start.get('host')

    dec = defaultdict(list)
    for r in rows:
        if r['kind'] == 'decode':
            b = bench_of(r)
            if not b.get('ok'):
                out['failures'] += 1
            dec[(r['tree'], r.get('tier', 'smallest'), r['block_mib'], r['build'], r['impl'], r['threads'])].append(b['wall_s'])
    decoders = {}
    for key, walls in sorted(dec.items()):
        tree, tier, block, build, impl, threads = key
        decoders.setdefault(f'{tree}/{tier}/{block}', {})[f'{impl}-{build}-t{threads}'] = med(walls)
    for stream, d in decoders.items():
        base = d.get('liblzma-c-t1')
        d['ratios_to_liblzma'] = {k: round(v / base, 4) for k, v in d.items() if k != 'ratios_to_liblzma' and base}
    solid = {s: d for s, d in decoders.items() if s.endswith('/0')}
    out['decoders'] = decoders
    out['asm_rule'] = {'streams': {s: d['ratios_to_liblzma'].get('sdk-asm-t1') for s, d in solid.items()},
                       'pass': all(d['ratios_to_liblzma'].get('sdk-asm-t1', 9) <= RULE for d in solid.values())}

    if mt_path:
        india = {}
        for line in open(mt_path, encoding='utf-8'):
            r = json.loads(line)
            if r['kind'] == 'encode' and r['rep'] == 1 and 'file_sha256' in r:
                india[(r['tree'], r['tier'], r['block_mib'], r['threads'])] = r['file_sha256']
        same = {}
        for r in rows:
            if r['kind'] == 'encode':
                tier = r.get('tier', 'smallest')
                sha = r.get('file_sha256')
                key = (r['tree'], tier, r['block_mib'], r['threads'])
                if key in india and sha:
                    same['/'.join(map(str, key))] = sha == india[key]
        out['streams_same_as_lzma2_mt'] = same

    stages = defaultdict(list)
    for r in rows:
        if r['kind'] == 'stages':
            stages[(r['tree'], r['tier'], r['jobs'])].append(r)
    keys = ['read_s', 'decode_s', 'crc_s', 'verify_s', 'extract_s', 'extract_pre_s', 'extract_decode_write_s',
            'extract_gap_s', 'extract_check_s', 'extract_publish_s']
    out['stages'] = {f'{t}/{tier}/j{j}': dict({k: med(x[k] for x in rs) for k in keys}, files=rs[0]['files'],
                                               raw_bytes=rs[0]['raw_bytes'], archive_bytes=rs[0]['archive_bytes'],
                                               frames=rs[0]['frames'], reps=len(rs))
                     for (t, tier, j), rs in sorted(stages.items())}

    sz = defaultdict(list)
    for r in rows:
        if r['kind'] == '7z':
            sz[(r['tree'], r['level'], r['op'])].append(r['wall_s'])
        elif r['kind'] == 'copy':
            sz[(r['tree'], 'copy', 'cp')].append(r['wall_s'])
    out['sevenzip_and_copy'] = {f'{t}/{lvl}/{op}': med(w) for (t, lvl, op), w in sorted(sz.items(), key=str)}
    out['packs'] = [{k: r.get(k) for k in ('tool', 'tree', 'tier', 'level', 'archive_bytes', 'wall_s')}
                    for r in rows if r['kind'] == 'pack']
    with open(out_path, 'w', encoding='utf-8') as f:
        json.dump(out, f, indent=1, sort_keys=True)
        f.write('\n')
    print(json.dumps({'failures': out['failures'], 'asm_rule': out['asm_rule']}))


if __name__ == '__main__':
    a = sys.argv[1:]
    mt = a[a.index('--lzma2-mt') + 1] if '--lzma2-mt' in a else None
    main(a[0], a[1], mt)
