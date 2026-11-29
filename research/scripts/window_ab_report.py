# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-052: table from window_ab_task.py's raw.jsonl.

  python -I research/scripts/window_ab_report.py RAW_JSONL > report.md

Per cell (tree, frame step, jobs) and variant: the process wall clock of every round, the median
and its change versus the in-memory tool (mem), peak RSS, and for the streamed variants the
window in effect and the time workers spent waiting for it (median over rounds). Also checks
that every run of a cell wrote the same archive.
"""
import collections
import json
import statistics
import sys

VARIANTS = ['mem', 'w-jobs', 'w-2x', 'w-all']


def main(path):
    rows = [json.loads(line) for line in open(path, encoding='utf-8')]
    cells = collections.defaultdict(lambda: collections.defaultdict(list))
    for r in rows:
        step = r['recipe'].split('/')[3].removeprefix('frame-')
        cells[(r['tree'], step, r['jobs'])][r['variant']].append(r)
    print(f'{len(rows)} runs\n')
    for (tree, step, jobs), by in cells.items():
        shas = {r['archive_sha256'] for runs in by.values() for r in runs}
        frames = next((r['stream_window']['frames'] for runs in by.values() for r in runs if r['stream_window']), '?')
        print(f'### {tree}, {step} frames ({frames}), {jobs} workers — archives identical: '
              f"{'yes' if len(shas) == 1 else '**NO**'}\n")
        print('| variant | window | wall s per round | median s | vs mem | peak MiB | window wait s (median) |')
        print('| --- | ---: | --- | ---: | ---: | ---: | ---: |')
        base = statistics.median(r['wall_s'] for r in by['mem'])
        for v in VARIANTS:
            runs = sorted(by[v], key=lambda r: r['round'])
            walls = [r['wall_s'] for r in runs]
            med = statistics.median(walls)
            reports = [r['stream_window'] for r in runs if r['stream_window']]
            window = reports[0]['window'] if reports else '—'
            wait = f"{statistics.median(s['wait_ms'] for s in reports) / 1000:.1f}" if reports else '—'
            peak = max(r['peak_bytes'] for r in runs) / 2**20
            print(f"| {v} | {window} | {' / '.join(f'{w:.1f}' for w in walls)} | {med:.1f} | "
                  f'{med / base - 1:+.1%} | {peak:,.0f} | {wait} |')
        print()


if __name__ == '__main__':
    main(sys.argv[1])
