#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""T1 and T2 of preference-search-r1 (DEV-068), on SeedArc's own recipes.

Rules fixed before any measurement (do not change them after looking at results; a changed rule
is a new run):

Tree: the dev "all" tree (dup-local-dev-r1 files/, 544.7 MB), the same one as E1 and DEV-062.
No holdout.

T1, which recipe fills the gap between the normal tier and zstd-9 (the "faster" tier):
  - Cells: T1_CELLS below (zstd-12 / 15 / 17 x frame 32 MiB / 128 MiB / whole, all g1-r0 and
    dedup), plus four anchors: the normal tier, zstd-19 at 128 MiB, zstd-9 and zstd-3 at 32 MiB.
  - Each cell: `--jobs auto recipe-pack seed RECIPE TREE OUT` twice (bytes must be identical;
    pack time = the mean of the two), then `verify OUT TREE` once (decode every file and compare
    byte for byte; its wall time is the decode time). Peak memory = maxrss of the pack process
    (wait4), the larger of the two. The `jobs_auto` line from stderr is kept.
  - A T1 cell passes when: pack time 15-45 s; bytes strictly between the normal tier's and
    zstd-9's (32 MiB frame); verify time at most 2x zstd-9's verify time. T1 passes when some cell
    passes; the cell recommended for the "faster" tier is the passing cell with the fewest bytes
    (ties: the order of T1_CELLS). Time limits are for this machine (India, 4 vCPU) only.

T2, does a bigger frame always give a smaller archive?
  - Cells: T2_CELLS below, lzma2-9e-sdk (default 64 MiB dictionary) with frame 16 / 32 / 64 /
    128 / 256 MiB, with and without dedup. Once each (the question is bytes; time is observed).
    `describe` of each archive is kept (gzip, in describe/ next to RAW.jsonl) so a non-monotone step can be traced to frames.
  - T2 reports, per dedup setting, whether bytes never increase as the frame grows. A step that
    increases is listed with its size. T2 has no pass mark of its own: the r1 rule "largest frame
    within the extraction limit" is used only if both curves are monotone; otherwise the rule
    becomes a lookup of measured sizes (r1 section 6), and the cause is analysed from the
    describe output afterwards.

Every archive is deleted after its last step; one archive on disk at a time.

Usage:
  python -I -B tier_t1t2.py run TOOL TREE WORK_DIR RAW.jsonl
  python -I -B tier_t1t2.py analyse RAW.jsonl SUMMARY.json
WORK_DIR and RAW.jsonl must not exist yet.
"""
import gzip
import hashlib
import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

NORMAL = 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup'
ZSTD9 = 'solid/zstd-9/g1-r0/frame-32MiB/dedup'
T1_CELLS = [f'solid/zstd-{level}/g1-r0/frame-{frame}/dedup'
            for level in (12, 15, 17) for frame in ('32MiB', '128MiB', 'whole')]
T1_ANCHORS = [NORMAL, 'solid/zstd-19/g1-r0/frame-128MiB/dedup', ZSTD9, 'solid/zstd-3/g1-r0/frame-32MiB/dedup']
T2_FRAMES = ['16MiB', '32MiB', '64MiB', '128MiB', '256MiB']
T2_CELLS = [f'solid/lzma2-9e-sdk/g1-r0/frame-{frame}{suffix}' for suffix in ('/dedup', '') for frame in T2_FRAMES]
T1_PACK_S = (15.0, 45.0)
T1_VERIFY_FACTOR = 2.0
HARD_LIMIT_S = 3 * 3600  # per process; a stopped step is reported as such
ERR_DIR = Path('.')  # set by run(): the work directory, so nothing is written outside the task


def timed(argv, stdout=None):
    """Run argv; return (exit, wall seconds, maxrss bytes, stderr text). Killed at the hard limit."""
    err_path = ERR_DIR / 'step.err'
    with open(err_path, 'w+b') as err:
        t0 = time.perf_counter()
        p = subprocess.Popen([str(a) for a in argv], stdout=stdout or subprocess.DEVNULL, stderr=err)
        stopped = []
        timer = threading.Timer(HARD_LIMIT_S, lambda: (stopped.append(1), p.kill()))
        timer.start()
        _, status, usage = os.wait4(p.pid, 0)
        timer.cancel()
        p.returncode = os.waitstatus_to_exitcode(status)
        seconds = time.perf_counter() - t0
        err.seek(0)
        text = err.read().decode('utf-8', errors='replace')
    err_path.unlink()
    if stopped:
        return 'stopped by the hard limit', seconds, usage.ru_maxrss * 1024, text
    return p.returncode, seconds, usage.ru_maxrss * 1024, text


def file_sha(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def jobs_line(stderr):
    return next((l for l in stderr.splitlines() if 'jobs_auto' in l), None)


def run(tool, tree, work, raw_path):
    tool = Path(tool).resolve(strict=True)
    tree = Path(tree).resolve(strict=True)
    work = Path(work).resolve()
    raw_path = Path(raw_path).resolve()
    if work.exists() or raw_path.exists():
        raise SystemExit('WORK_DIR and RAW.jsonl must not exist')
    work.mkdir(parents=True)
    global ERR_DIR
    ERR_DIR = work
    describe_dir = raw_path.parent / 'describe'
    describe_dir.mkdir()
    out = work / 'out.sadx'
    with raw_path.open('x', encoding='utf-8', newline='\n') as raw:
        def emit(obj):
            raw.write(json.dumps(obj, ensure_ascii=False, sort_keys=True) + '\n')
            raw.flush()
            print(json.dumps(obj, ensure_ascii=False), flush=True)

        emit({'event': 'start', 't1_cells': T1_CELLS, 't1_anchors': T1_ANCHORS, 't2_cells': T2_CELLS,
              'tool_sha256': file_sha(tool), 'hard_limit_s': HARD_LIMIT_S,
              'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})

        def pack(recipe):
            if out.exists():
                out.unlink()
            code, seconds, rss, err = timed([tool, '--jobs', 'auto', 'recipe-pack', 'seed', recipe, tree, out])
            rec = {'exit': code, 'seconds': round(seconds, 3), 'maxrss': rss, 'jobs_auto': jobs_line(err)}
            if code != 0:
                rec['stderr'] = err[-2000:]
            else:
                rec['bytes'] = out.stat().st_size
                rec['sha256'] = file_sha(out)
            return rec

        for recipe in T1_CELLS + T1_ANCHORS:
            packs = [pack(recipe)]
            if packs[0]['exit'] == 0:
                packs.append(pack(recipe))
            rec = {'event': 't1', 'recipe': recipe, 'packs': packs}
            if all(p['exit'] == 0 for p in packs):
                if packs[0]['sha256'] != packs[1]['sha256']:
                    rec['error'] = 'bytes differ between the two packs'
                else:
                    code, seconds, rss, err = timed([tool, 'verify', out, tree])
                    rec['verify'] = {'exit': code, 'seconds': round(seconds, 3), 'maxrss': rss}
                    if code != 0:
                        rec['verify']['stderr'] = err[-2000:]
            emit(rec)
            if out.exists():
                out.unlink()

        for recipe in T2_CELLS:
            p = pack(recipe)
            rec = {'event': 't2', 'recipe': recipe, 'pack': p}
            if p['exit'] == 0:
                name = recipe.replace('/', '_') + '.describe.txt.gz'
                with open(describe_dir / name, 'wb') as f:
                    code, _, _, err = timed([tool, 'describe', out], stdout=f)
                rec['describe'] = {'exit': code, 'file': name}
                if code != 0:
                    rec['describe']['stderr'] = err[-2000:]
                plain = (describe_dir / name).read_bytes()
                (describe_dir / name).write_bytes(gzip.compress(plain, 9, mtime=0))
            emit(rec)
            if out.exists():
                out.unlink()
        emit({'event': 'end', 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})


def analyse(raw_path, summary_path):
    rows = [json.loads(l) for l in Path(raw_path).read_text(encoding='utf-8').splitlines() if l.strip()]
    t1 = {}
    for r in rows:
        if r.get('event') != 't1':
            continue
        ok = 'error' not in r and all(p['exit'] == 0 for p in r['packs']) and r.get('verify', {}).get('exit') == 0
        if ok:
            t1[r['recipe']] = dict(bytes=r['packs'][0]['bytes'],
                                   pack_s=round(sum(p['seconds'] for p in r['packs']) / 2, 3),
                                   pack_runs=[p['seconds'] for p in r['packs']],
                                   verify_s=r['verify']['seconds'],
                                   pack_maxrss_mib=max(p['maxrss'] for p in r['packs']) >> 20,
                                   jobs_auto=r['packs'][0]['jobs_auto'])
        else:
            t1[r['recipe']] = dict(failed=r.get('error') or [p.get('stderr') or p['exit'] for p in r['packs']]
                                   + [r.get('verify')])
    summary = {'t1': {}, 't2': {}}
    missing = [a for a in (NORMAL, ZSTD9) if 'bytes' not in t1.get(a, {})]
    if missing:
        summary['t1'] = {'verdict': 'not decided: anchor missing', 'missing': missing, 'cells': t1}
    else:
        lo, hi = t1[NORMAL]['bytes'], t1[ZSTD9]['bytes']
        verify_cap = T1_VERIFY_FACTOR * t1[ZSTD9]['verify_s']
        for recipe in T1_CELLS:
            c = t1.get(recipe, {})
            if 'bytes' in c:
                c['checks'] = dict(pack_time=T1_PACK_S[0] <= c['pack_s'] <= T1_PACK_S[1],
                                   between=lo < c['bytes'] < hi, verify=c['verify_s'] <= verify_cap)
                c['passes'] = all(c['checks'].values())
        passing = [r for r in T1_CELLS if t1.get(r, {}).get('passes')]
        best = min(passing, key=lambda r: (t1[r]['bytes'], T1_CELLS.index(r))) if passing else None
        summary['t1'] = {'verdict': 'pass' if best else 'fail', 'recommended': best, 'passing': passing,
                         'normal_bytes': lo, 'zstd9_bytes': hi, 'verify_cap_s': round(verify_cap, 3), 'cells': t1}
    t2 = {r['recipe']: r['pack'] for r in rows if r.get('event') == 't2'}
    curves = {}
    for suffix, label in (('/dedup', 'dedup'), ('', 'no dedup')):
        points = []
        for frame in T2_FRAMES:
            p = t2.get(f'solid/lzma2-9e-sdk/g1-r0/frame-{frame}{suffix}', {})
            points.append(dict(frame=frame, bytes=p.get('bytes'), pack_s=p.get('seconds'),
                               maxrss_mib=(p['maxrss'] >> 20) if 'maxrss' in p else None, exit=p.get('exit')))
        sizes = [pt['bytes'] for pt in points]
        complete = all(s is not None for s in sizes)
        rises = [dict(frm=points[i]['frame'], to=points[i + 1]['frame'], delta=sizes[i + 1] - sizes[i])
                 for i in range(len(points) - 1) if complete and sizes[i + 1] > sizes[i]]
        curves[label] = dict(points=points, complete=complete, monotone=complete and not rises, rises=rises)
    summary['t2'] = dict(curves=curves, rule='largest frame' if all(c['monotone'] for c in curves.values())
                         else 'lookup of measured sizes')
    Path(summary_path).write_text(json.dumps(summary, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
    print('T1', summary['t1'].get('verdict'), summary['t1'].get('recommended'))
    for recipe, c in t1.items():
        if 'bytes' in c:
            mark = ' PASS' if c.get('passes') else ''
            print(f"  {recipe:48} {c['bytes']:>11} pack {c['pack_s']:>8} verify {c['verify_s']:>7} "
                  f"rss {c['pack_maxrss_mib']:>5} MiB{mark}")
        else:
            print(f'  {recipe:48} failed')
    print('T2 rule:', summary['t2']['rule'])
    for label, c in curves.items():
        print(f'  {label}: ' + ', '.join(f"{p['frame']} {p['bytes']}" for p in c['points'])
              + (f"  rises: {c['rises']}" if c['rises'] else ''))


def main():
    a = sys.argv[1:]
    if a[:1] == ['run'] and len(a) == 5:
        run(*a[1:])
    elif a[:1] == ['analyse'] and len(a) == 3:
        analyse(*a[1:])
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main()
