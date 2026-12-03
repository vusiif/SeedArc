#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""T3 of preference-search-r1, the "fast" tier retest and the T2 frame anomaly (DEV-069), on
SeedArc's own recipes. The external half of T3 is codec_scan.py's `t3` cell set.

Rules fixed before any measurement (do not change them after looking at results; a changed rule
is a new run):

Tree: the dev "all" tree (dup-local-dev-r1 files/, 544.7 MB), as E1, DEV-062 and DEV-068.
No holdout. Every pack is `--jobs auto recipe-pack seed RECIPE TREE OUT`; pack time is the wall
clock of the process; peak memory its maxrss (wait4). The tool's stdout (one JSON line with
frame_stored_bytes, frame_first_file and, since DEV-069, "phases") is kept for every pack.

T3-B, where the fastest tier's time goes:
  - Cells: FASTEST below (zstd-3, the fastest tier, and zstd-1, the fastest Zstd level mapping
    revision 3 allows), 32 MiB frames, dedup. 3 packs each (bytes must be identical); phases are
    the mean of the 3.
  - Condition (b): compress share = (compress_ms_sum / workers) / call wall (the tool's
    call_wall_ms, verify included), for the fastest tier. (b) holds when it is >= 0.5.

T3 verdict (needs the external summary): condition (a) from codec_scan's t3 summary: among the
zstd cells without --long whose compressed bytes are <= lz4 -1's, the fastest; (a) holds when its
compress time >= 1.5 x lz4 -1's. LZ4 goes to a B-level evaluation only if (a) and (b) both hold;
otherwise the fastest tier stays zstd-3. Also reported, outside the verdict: the call wall the
fastest tier would have if its compress share shrank by the external lz4 -1 / zstd -3 (no long)
time ratio.

Retest of the "fast" tier (DEV-068 T1 picked zstd-17 32 MiB at 43.2 s, 4% under 45 s):
  - Cells: RETEST below. 3 rounds; each round packs every cell once, in list order (round robin,
    so a slow spell of the machine hits all cells). Bytes must be identical across rounds. After
    the last round's pack of a cell, `verify OUT TREE` once.
  - zstd-17 32 MiB stays the "fast" tier when its mean pack time is <= 45 s. Otherwise this is
    reported and the user decides; nothing is switched automatically.

T2 cause (DEV-068: lzma2-9e-sdk dedup grows from 32 to 64 MiB frames):
  - Cells: T2 below, one pack each.
  - Frames are lined up by file range: frame i of a pack covers entries [first_i, first_(i+1)) of
    the sorted file list (the tool's order: UTF-8 byte order of the relative path). Each 32 MiB
    frame's stored bytes are spread over its range in proportion to file size (aliases included,
    the same way in both packs; an approximation). For every 64 MiB frame, expected = the 32 MiB
    stored bytes spread onto its range; delta = its stored bytes - expected. Frames are listed
    by delta, with the first and last path and the top-level directories of their range. This
    describes; it has no pass mark.

Every archive is deleted after its last step; one archive on disk at a time.

Usage:
  python -I -B t3_fastest.py run TOOL TREE WORK_DIR RAW.jsonl
  python -I -B t3_fastest.py analyse RAW.jsonl CODEC_SUMMARY.json SUMMARY.json
WORK_DIR and RAW.jsonl must not exist yet. CODEC_SUMMARY.json is codec_scan.py's summary of the
t3 set ("-" when there is none: the T3 verdict is then not decided).
"""
import gzip
import hashlib
import json
import os
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

FASTEST = ['solid/zstd-3/g1-r0/frame-32MiB/dedup', 'solid/zstd-1/g1-r0/frame-32MiB/dedup']
FAST_PICK = 'solid/zstd-17/g1-r0/frame-32MiB/dedup'
RETEST = [FAST_PICK, 'solid/zstd-17/g1-r0/frame-128MiB/dedup',
          'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup', 'solid/zstd-9/g1-r0/frame-32MiB/dedup']
T2 = ['solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup', 'solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup']
REPEATS = 3
FAST_LIMIT_S = 45.0
SHARE_MIN = 0.5
LZ4_FACTOR = 1.5
LZ4_CELL = 'lz4 -1'
ZSTD3_EXTERNAL = 'zstd -3'
HARD_LIMIT_S = 3 * 3600  # per process; a stopped step is reported as such
PHASES = ('list_ms', 'layout_ms', 'encode_wall_ms', 'read_ms_sum', 'compress_ms_sum', 'write_ms_sum',
          'finish_ms', 'verify_ms')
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


def sorted_files(tree):
    """(relative path, size) in the tool's order: regular files only, UTF-8 byte order of the path."""
    out = []
    for dirpath, dirs, names in os.walk(tree):
        for name in names:
            p = Path(dirpath) / name
            if p.is_file() and not p.is_symlink():
                out.append((p.relative_to(tree).as_posix(), p.stat().st_size))
    out.sort(key=lambda t: t[0].encode('utf-8'))
    return out


def run(tool, tree, work, raw_path):
    tool = Path(tool).resolve(strict=True)
    tree = Path(tree).resolve(strict=True)
    work = Path(work).resolve()
    raw_path = Path(raw_path).resolve()
    if work.exists() or raw_path.exists():
        raise SystemExit('WORK_DIR and RAW.jsonl must not exist')
    work.mkdir(parents=True)
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    global ERR_DIR
    ERR_DIR = work
    out = work / 'out.sadx'
    stdout_path = work / 'pack.out'
    files = sorted_files(tree)
    files_path = raw_path.parent / 'files.tsv.gz'
    files_path.write_bytes(gzip.compress(''.join(f'{p}\t{s}\n' for p, s in files).encode('utf-8'), 9, mtime=0))
    with raw_path.open('x', encoding='utf-8', newline='\n') as raw:
        def emit(obj):
            raw.write(json.dumps(obj, ensure_ascii=False, sort_keys=True) + '\n')
            raw.flush()
            print(json.dumps(obj, ensure_ascii=False), flush=True)

        emit({'event': 'start', 'fastest': FASTEST, 'retest': RETEST, 't2': T2, 'repeats': REPEATS,
              'tool_sha256': file_sha(tool), 'hard_limit_s': HARD_LIMIT_S, 'files': len(files),
              'file_list': files_path.name, 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})

        def pack(recipe):
            if out.exists():
                out.unlink()
            with open(stdout_path, 'wb') as so:
                code, seconds, rss, err = timed([tool, '--jobs', 'auto', 'recipe-pack', 'seed', recipe, tree, out],
                                                stdout=so)
            rec = {'exit': code, 'seconds': round(seconds, 3), 'maxrss': rss,
                   'jobs_auto': next((l for l in err.splitlines() if 'jobs_auto' in l), None)}
            if code != 0:
                rec['stderr'] = err[-2000:]
            else:
                rec['bytes'] = out.stat().st_size
                rec['sha256'] = file_sha(out)
                rec['report'] = json.loads(stdout_path.read_text(encoding='utf-8').strip().splitlines()[-1])
            stdout_path.unlink()
            return rec

        def verify():
            code, seconds, rss, err = timed([tool, 'verify', out, tree])
            rec = {'exit': code, 'seconds': round(seconds, 3), 'maxrss': rss}
            if code != 0:
                rec['stderr'] = err[-2000:]
            return rec

        for recipe in FASTEST:
            emit({'event': 'fastest', 'recipe': recipe, 'packs': [pack(recipe) for _ in range(REPEATS)]})
        for rnd in range(REPEATS):
            for recipe in RETEST:
                rec = {'event': 'retest', 'round': rnd, 'recipe': recipe, 'pack': pack(recipe)}
                if rnd == REPEATS - 1 and rec['pack']['exit'] == 0:
                    rec['verify'] = verify()
                emit(rec)
        for recipe in T2:
            emit({'event': 't2', 'recipe': recipe, 'pack': pack(recipe)})
        if out.exists():
            out.unlink()
        emit({'event': 'end', 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})


def same_bytes(packs):
    return all(p['exit'] == 0 for p in packs) and len({p['sha256'] for p in packs}) == 1


def mean(xs):
    return round(statistics.fmean(xs), 3)


def t3b(rows):
    out = {}
    for r in rows:
        if r.get('event') != 'fastest':
            continue
        packs = r['packs']
        if not same_bytes(packs):
            out[r['recipe']] = dict(failed=[p.get('stderr') or p['exit'] for p in packs] or 'bytes differ')
            continue
        reps = [p['report'] for p in packs]
        phases = {k: round(statistics.fmean(rep['phases'][k] for rep in reps), 1) for k in PHASES}
        workers = reps[0]['phases']['workers']
        call_ms = statistics.fmean(rep['call_wall_ms'] for rep in reps)
        out[r['recipe']] = dict(bytes=packs[0]['bytes'], process_s=mean([p['seconds'] for p in packs]),
                                process_runs=[p['seconds'] for p in packs], call_wall_ms=round(call_ms, 1),
                                workers=workers, phases=phases,
                                compress_share=round(phases['compress_ms_sum'] / workers / call_ms, 3),
                                maxrss_mib=max(p['maxrss'] for p in packs) >> 20)
    return out


def t3a(codec_summary):
    if codec_summary == '-':
        return None
    table = {t['cell']: t for t in json.loads(Path(codec_summary).read_text(encoding='utf-8'))['table']}
    lz4 = table.get(LZ4_CELL)
    if lz4 is None:
        return dict(verdict='not decided: lz4 -1 missing', cells=table)
    candidates = [t for c, t in table.items()
                  if t['tool'] == 'zstd' and '--long' not in c and t['bytes'] <= lz4['bytes']]
    if not candidates:
        return dict(verdict='not decided: no zstd cell without long is as small as lz4 -1', lz4=lz4)
    best = min(candidates, key=lambda t: t['compress_s'])
    factor = best['compress_s'] / lz4['compress_s']
    return dict(holds=factor >= LZ4_FACTOR, factor=round(factor, 3), fastest_zstd=best['cell'],
                fastest_zstd_s=best['compress_s'], lz4_s=lz4['compress_s'], lz4_bytes=lz4['bytes'],
                fastest_zstd_bytes=best['bytes'],
                zstd3_s=table.get(ZSTD3_EXTERNAL, {}).get('compress_s'),
                cells={c: dict(bytes=t['bytes'], compress_s=t['compress_s'], decompress_s=t['decompress_s'])
                       for c, t in table.items()})


def retest(rows):
    by = {}
    for r in rows:
        if r.get('event') == 'retest':
            by.setdefault(r['recipe'], []).append(r)
    out = {}
    for recipe in RETEST:
        rs = sorted(by.get(recipe, []), key=lambda r: r['round'])
        packs = [r['pack'] for r in rs]
        v = next((r['verify'] for r in rs if 'verify' in r), None)
        if len(packs) != REPEATS or not same_bytes(packs) or not v or v['exit'] != 0:
            out[recipe] = dict(failed=True, packs=[p['exit'] for p in packs], verify=v and v['exit'])
            continue
        out[recipe] = dict(bytes=packs[0]['bytes'], pack_s=mean([p['seconds'] for p in packs]),
                           pack_runs=[p['seconds'] for p in packs], verify_s=v['seconds'],
                           maxrss_mib=max(p['maxrss'] for p in packs) >> 20)
    pick = out.get(FAST_PICK, {})
    verdict = ('not decided: failed' if 'pack_s' not in pick else
               'keep' if pick['pack_s'] <= FAST_LIMIT_S else 'over the limit: the user decides')
    return dict(verdict=verdict, limit_s=FAST_LIMIT_S, cells=out)


def t2(rows, file_list):
    files = [line.split('\t') for line in gzip.decompress(Path(file_list).read_bytes()).decode('utf-8').splitlines()]
    sizes = [int(s) for _, s in files]
    packs = {r['recipe']: r['pack'] for r in rows if r.get('event') == 't2' and r['pack']['exit'] == 0}
    if len(packs) != len(T2):
        return dict(verdict='not decided: a pack failed')
    prefix = [0]
    for s in sizes:
        prefix.append(prefix[-1] + s)

    def ranges(rep):
        firsts = list(rep['frame_first_file'])
        # A frame holding only aliases has no first file of its own: it gets an empty range.
        for i in range(len(firsts) - 1, -1, -1):
            if firsts[i] is None:
                firsts[i] = firsts[i + 1] if i + 1 < len(firsts) else len(files)
        if firsts != sorted(firsts) or firsts[0] != 0:
            raise ValueError('frames are not in file order')
        ends = firsts[1:] + [len(files)]
        return [(a, b, prefix[b] - prefix[a], stored) for a, b, stored in zip(firsts, ends, rep['frame_stored_bytes'])]

    small, big = (ranges(packs[r]['report']) for r in T2)
    rows_out = []
    for i, (a, b, span, stored) in enumerate(big):
        expected = 0.0
        for c, d, span32, stored32 in small:
            overlap = prefix[min(b, d)] - prefix[max(a, c)]
            if overlap > 0 and span32 > 0:
                expected += stored32 * overlap / span32
        tops = sorted({files[k][0].split('/')[0] + '/' + files[k][0].split('/')[1]
                       if '/' in files[k][0] else files[k][0] for k in range(a, b)})
        rows_out.append(dict(frame=i, first_file=a, end_file=b, range_bytes=span, stored=stored,
                             expected_from_32=round(expected), delta=round(stored - expected),
                             first_path=files[a][0], last_path=files[b - 1][0],
                             top_dirs=tops[:12], top_dir_count=len(tops)))
    total = {r: packs[r]['bytes'] for r in T2}
    return dict(bytes=total, frames_32=len(small), frames_64=len(big),
                by_delta=sorted(rows_out, key=lambda r: -r['delta']))


def analyse(raw_path, codec_summary, summary_path):
    raw_path = Path(raw_path)
    rows = [json.loads(l) for l in raw_path.read_text(encoding='utf-8').splitlines() if l.strip()]
    start = next(r for r in rows if r.get('event') == 'start')
    b = t3b(rows)
    a = t3a(codec_summary)
    verdict = 'not decided'
    estimate = None
    fastest = b.get(FASTEST[0], {})
    if a and 'holds' in a and 'compress_share' in fastest:
        cond_b = fastest['compress_share'] >= SHARE_MIN
        verdict = ('LZ4 goes to a B-level evaluation' if a['holds'] and cond_b
                   else 'the fastest tier stays zstd-3; LZ4 is not added')
        a['b_holds'] = cond_b
        if a.get('zstd3_s'):
            ratio = a['lz4_s'] / a['zstd3_s']
            compress_wall = fastest['phases']['compress_ms_sum'] / fastest['workers']
            estimate = dict(ratio_lz4_to_zstd3=round(ratio, 3), call_wall_ms=fastest['call_wall_ms'],
                            estimated_call_wall_ms=round(fastest['call_wall_ms'] - compress_wall * (1 - ratio), 1))
    summary = dict(t3=dict(verdict=verdict, a=a, b=b, lz4_estimate=estimate), retest=retest(rows),
                   t2=t2(rows, raw_path.parent / start['file_list']))
    Path(summary_path).write_text(json.dumps(summary, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
    print('T3:', verdict)
    if a and 'holds' in a:
        print(f"  (a) {a['fastest_zstd']} {a['fastest_zstd_s']} s vs lz4 -1 {a['lz4_s']} s: x{a['factor']}"
              f" -> {'holds' if a['holds'] else 'does not hold'}")
    for recipe, c in b.items():
        if 'phases' in c:
            print(f"  {recipe}: {c['bytes']} B, call {c['call_wall_ms']} ms, workers {c['workers']}, "
                  f"compress share {c['compress_share']}")
            print('    ' + ', '.join(f'{k} {v}' for k, v in c['phases'].items()))
    if estimate:
        print(f"  estimate with lz4: {estimate}")
    rt = summary['retest']
    print('retest:', rt['verdict'])
    for recipe, c in rt['cells'].items():
        print(f"  {recipe:48} " + (f"{c['bytes']:>11} pack {c['pack_s']:>8} {c['pack_runs']} verify {c['verify_s']}"
                                   if 'pack_s' in c else 'failed'))
    t = summary['t2']
    print('T2:', t.get('bytes') or t.get('verdict'))
    for r in t.get('by_delta', [])[:5]:
        print(f"  64 MiB frame {r['frame']}: delta {r['delta']:+} ({r['first_path']} .. {r['last_path']})")


def main():
    a = sys.argv[1:]
    if a[:1] == ['run'] and len(a) == 5:
        run(*a[1:])
    elif a[:1] == ['analyse'] and len(a) == 4:
        analyse(*a[1:])
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main()
