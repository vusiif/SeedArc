#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""T2 verification (DEV-070): why lzma2-9e-sdk grows from 32 to 64 MiB frames on the dev tree.
Plan: research/experiments/20261202-t2-split-main-001/record.md.

Rules fixed before any measurement (do not change them after looking at results; a changed rule
is a new run):

Tree: the dev "all" tree (dup-local-dev-r1 files/, 544.7 MB), as DEV-068 and DEV-069. No holdout.

How the tool cuts frames (append4_encode.hpp, layout): files in UTF-8 byte order of the relative
path, never split; a new frame starts when the next file does not fit the rest of the limit;
dedup aliases count towards the budget but their bytes live in their first copy's frame. So a
frame's content is the concatenation of the non-alias files of its range, and it can be
compressed on its own.

C(X) for a set of files X = frame_stored_bytes[0] of `--jobs 1 recipe-pack seed WHOLE SUB OUT`,
where SUB holds exactly the non-alias files of X under their relative paths (same order) and
WHOLE is the same codec with frame-whole. A file is an alias when its size > 0 and an earlier file
(tool order) has the same SHA-256. An empty X has C = 0 and is not packed.

Steps:
  1. Full packs of the tree for every frame size in FRAMES (`--jobs auto`), keeping the report.
  2. Frame ranges from the cut rule above (recomputed here, checked against the tool's frame
     count and frame_first_file).
  3. For each pair (P, Q) in PAIRS: P frames, Q frames and pieces P ∧ Q (non-empty intersections
     of a P range and a Q range). C of each distinct file range, packed at most once.
  4. Check: C of every frame with content equals the full pack's stored bytes for that frame.
     A mismatch is reported; the analysis then uses the subset numbers only (self-consistent).

Analysis for a pair: g(f) = sum C(pieces of f) - C(f). Exactly,
  sum C(Q) - sum C(P) = sum g(P) - sum g(Q).
Verdicts for the main pair (32 -> 64 MiB), thresholds only to ignore immaterial differences:
  - A (merging hurts): some Q frame has g < -MERGE_LOSS_MIN.
  - B (a split loses shared context): delta = sum C(Q) - sum C(P) > 0 and the TOP_K largest
    g(P) together are >= B_SHARE of delta.
  - Toolchain hypothesis (only when B holds): for the P frame with the largest g, the toolchain of
    each piece (rustup/<toolchain>/...; anything else is "other"). Supported when its pieces fall
    in different toolchains and no toolchain is in two of them; rejected when every piece is in the
    same single toolchain; otherwise mixed.
The 64 -> 128 MiB pair is described only.

Every archive and subset tree is deleted after use; at most WORKERS subset packs run at once.

Usage:
  python -I -B t2_split.py run TOOL TREE WORK_DIR RAW.jsonl [--smoke]
  python -I -B t2_split.py analyse RAW.jsonl SUMMARY.json
WORK_DIR and RAW.jsonl must not exist yet. --smoke swaps the codec for zstd-1 and the frames for
16/32/64 MiB so a small tree checks the plumbing; its numbers mean nothing.
"""
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

CODEC = 'lzma2-9e-sdk'
FRAMES = ['32MiB', '64MiB', '128MiB']
PAIRS = [('32MiB', '64MiB'), ('64MiB', '128MiB')]
SMOKE_CODEC = 'zstd-1'
SMOKE_FRAMES = ['16MiB', '32MiB', '64MiB']
SMOKE_PAIRS = [('16MiB', '32MiB'), ('32MiB', '64MiB')]
MERGE_LOSS_MIN = 64 << 10
B_SHARE = 2 / 3
TOP_K = 3
WORKERS = 3
HARD_LIMIT_S = 3600  # per process; a stopped step is reported as such
MIB = 1 << 20


def recipe(codec, frame):
    return f'solid/{codec}/g1-r0/frame-{frame}/dedup'


def frame_limit(frame):
    return int(frame.removesuffix('MiB')) * MIB


def file_sha(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def sorted_files(tree):
    """(relative path, size) in the tool's order: regular files only, UTF-8 byte order of the path."""
    out = []
    for dirpath, _, names in os.walk(tree):
        for name in names:
            p = Path(dirpath) / name
            if p.is_file() and not p.is_symlink():
                out.append((p.relative_to(tree).as_posix(), p.stat().st_size))
    out.sort(key=lambda t: t[0].encode('utf-8'))
    return out


def cut(sizes, limit):
    """Frame ranges [first, end) by the tool's rule."""
    ranges, start, budget = [], None, 0
    for i, size in enumerate(sizes):
        if size > limit:
            raise ValueError('file exceeds the frame limit')
        if start is None or size > limit - budget:
            if start is not None:
                ranges.append((start, i))
            start, budget = i, 0
        budget += size
    if start is not None:
        ranges.append((start, len(sizes)))
    return ranges


def timed(argv, work, stdout_path):
    """Run argv; return (exit, wall seconds, maxrss bytes, stderr tail). Killed at the hard limit."""
    err_path = stdout_path.with_suffix('.err')
    with open(stdout_path, 'wb') as so, open(err_path, 'w+b') as err:
        t0 = time.perf_counter()
        p = subprocess.Popen([str(a) for a in argv], stdout=so, stderr=err, cwd=work)
        stopped = []
        timer = threading.Timer(HARD_LIMIT_S, lambda: (stopped.append(1), p.kill()))
        timer.start()
        _, status, usage = os.wait4(p.pid, 0)
        timer.cancel()
        seconds = time.perf_counter() - t0
        err.seek(0)
        text = err.read().decode('utf-8', errors='replace')
    err_path.unlink()
    code = 'stopped by the hard limit' if stopped else os.waitstatus_to_exitcode(status)
    return code, seconds, usage.ru_maxrss * 1024, text[-2000:]


def report_of(stdout_path):
    return json.loads(stdout_path.read_text(encoding='utf-8').strip().splitlines()[-1])


def run(tool, tree, work, raw_path, smoke=False):
    tool = Path(tool).resolve(strict=True)
    tree = Path(tree).resolve(strict=True)
    work = Path(work).resolve()
    raw_path = Path(raw_path).resolve()
    if work.exists() or raw_path.exists():
        raise SystemExit('WORK_DIR and RAW.jsonl must not exist')
    work.mkdir(parents=True)
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    codec, frames, pairs = (SMOKE_CODEC, SMOKE_FRAMES, SMOKE_PAIRS) if smoke else (CODEC, FRAMES, PAIRS)
    files = sorted_files(tree)
    sizes = [s for _, s in files]
    first_seen, alias = {}, []
    for rel, size in files:
        if size == 0:
            alias.append(False)
            continue
        digest = file_sha(tree / rel)
        alias.append(digest in first_seen)
        first_seen.setdefault(digest, rel)
    lock = threading.Lock()
    with raw_path.open('x', encoding='utf-8', newline='\n') as raw:
        def emit(obj):
            line = json.dumps(obj, ensure_ascii=False, sort_keys=True)
            with lock:
                raw.write(line + '\n')
                raw.flush()
                print(line, flush=True)

        emit({'event': 'start', 'smoke': smoke, 'codec': codec, 'frames': frames, 'pairs': pairs,
              'files': files, 'alias': alias, 'tool_sha256': file_sha(tool), 'hard_limit_s': HARD_LIMIT_S,
              'workers': WORKERS, 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})

        # 1. Full packs.
        ranges = {}
        for frame in frames:
            out, so = work / 'full.sadx', work / 'full.out'
            code, seconds, rss, err = timed([tool, '--jobs', 'auto', 'recipe-pack', 'seed', recipe(codec, frame),
                                             tree, out], work, so)
            rec = {'event': 'full', 'frame': frame, 'recipe': recipe(codec, frame), 'exit': code,
                   'seconds': round(seconds, 3), 'maxrss': rss}
            if code == 0:
                rec.update(bytes=out.stat().st_size, sha256=file_sha(out), report=report_of(so))
            else:
                rec['stderr'] = err
            out.unlink(missing_ok=True)
            so.unlink(missing_ok=True)
            # 2. Ranges, checked against the tool.
            mine = cut(sizes, frame_limit(frame))
            if code == 0:
                firsts = rec['report']['frame_first_file']
                # The tool's first file is the first entry stored in the frame, so it may come after
                # leading aliases or empty files; a frame of aliases only has none.
                rec['ranges_match'] = len(firsts) == len(mine) and all(
                    f is None or a <= f < b for f, (a, b) in zip(firsts, mine))
            emit(rec)
            if code != 0 or not rec['ranges_match']:
                raise SystemExit(f'full pack at {frame} failed or its frames differ from the cut rule')
            ranges[frame] = mine

        # 3. Every distinct range: frames of each size used in a pair, and the pieces of each pair.
        wanted = set()
        for p, q in pairs:
            for a, b in ranges[p] + ranges[q]:
                wanted.add((a, b))
            for a, b in ranges[p]:
                for c, d in ranges[q]:
                    lo, hi = max(a, c), min(b, d)
                    if lo < hi:
                        wanted.add((lo, hi))
        wanted = sorted(wanted)
        emit({'event': 'plan', 'ranges': len(wanted),
              'raw_bytes': sum(sizes[k] for a, b in wanted for k in range(a, b) if not alias[k])})
        whole = recipe(codec, 'whole')

        def pack_range(rng):
            a, b = rng
            members = [k for k in range(a, b) if not alias[k]]
            rec = {'event': 'range', 'first': a, 'end': b, 'members': len(members),
                   'raw': sum(sizes[k] for k in members)}
            if not members:
                rec.update(exit=0, stored=0)
                emit(rec)
                return
            label = f'r{a}-{b}'
            sub = work / label
            for k in members:
                dst = sub / files[k][0]
                dst.parent.mkdir(parents=True, exist_ok=True)
                try:
                    os.link(tree / files[k][0], dst)
                except OSError:
                    shutil.copyfile(tree / files[k][0], dst)
            out, so = work / (label + '.sadx'), work / (label + '.out')
            code, seconds, rss, err = timed([tool, '--jobs', '1', 'recipe-pack', 'seed', whole, sub, out], work, so)
            rec.update(exit=code, seconds=round(seconds, 3), maxrss=rss)
            if code == 0:
                rep = report_of(so)
                rec.update(bytes=out.stat().st_size, frames=len(rep['frame_stored_bytes']),
                           stored=rep['frame_stored_bytes'][0])
            else:
                rec['stderr'] = err
            out.unlink(missing_ok=True)
            so.unlink(missing_ok=True)
            shutil.rmtree(sub)
            emit(rec)

        with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
            for f in [pool.submit(pack_range, r) for r in wanted]:
                f.result()
        emit({'event': 'done', 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})


def toolchain(path):
    parts = path.split('/')
    return parts[1] if parts[0] == 'rustup' and len(parts) > 2 else 'other'


def analyse(raw_path, summary_path):
    rows = [json.loads(l) for l in Path(raw_path).read_text(encoding='utf-8').splitlines() if l.strip()]
    start = next(r for r in rows if r['event'] == 'start')
    files, alias = start['files'], start['alias']
    full = {r['frame']: r for r in rows if r['event'] == 'full'}
    C, failed = {}, []
    for r in rows:
        if r['event'] == 'range':
            if r['exit'] == 0 and r.get('frames', 1) == 1:
                C[(r['first'], r['end'])] = r['stored']
            else:
                failed.append(r)
    sizes = [s for _, s in files]
    out = {'smoke': start['smoke'], 'codec': start['codec'], 'failed_ranges': failed,
           'full_bytes': {f: r.get('bytes') for f, r in full.items()}, 'pairs': []}
    # 4. Check subset packs against the full packs.
    checks = []
    for frame, r in full.items():
        rngs = cut(sizes, frame_limit(frame))
        for i, rng in enumerate(rngs):
            if rng in C and any(not alias[k] for k in range(*rng)):
                checks.append(dict(frame=frame, index=i, full=r['report']['frame_stored_bytes'][i], subset=C[rng]))
    out['check'] = dict(frames=len(checks), mismatches=[c for c in checks if c['full'] != c['subset']])

    def describe(rng):
        a, b = rng
        tcs = sorted({toolchain(files[k][0]) for k in range(a, b) if not alias[k]})
        return dict(first=a, end=b, first_path=files[a][0], last_path=files[b - 1][0], toolchains=tcs,
                    raw=sum(sizes[k] for k in range(a, b) if not alias[k]))

    for i, (p, q) in enumerate(start['pairs']):
        P, Q = cut(sizes, frame_limit(p)), cut(sizes, frame_limit(q))
        if any(r not in C for r in P + Q):
            out['pairs'].append(dict(pair=[p, q], verdict='not decided: a pack failed'))
            continue

        def pieces(rng, other):
            a, b = rng
            return [(max(a, c), min(b, d)) for c, d in other if max(a, c) < min(b, d)]

        def gains(frames_, other):
            res = []
            for idx, rng in enumerate(frames_):
                ps = pieces(rng, other)
                res.append(dict(index=idx, stored=C[rng], g=sum(C[x] for x in ps) - C[rng],
                                pieces=[dict(describe(x), stored=C[x]) for x in ps], **describe(rng)))
            return res

        gp, gq = gains(P, Q), gains(Q, P)
        delta = sum(C[r] for r in Q) - sum(C[r] for r in P)
        sum_gp, sum_gq = sum(x['g'] for x in gp), sum(x['g'] for x in gq)
        pair = dict(pair=[p, q], sum_p=sum(C[r] for r in P), sum_q=sum(C[r] for r in Q), delta=delta,
                    sum_g_p=sum_gp, sum_g_q=sum_gq, identity_holds=delta == sum_gp - sum_gq,
                    p_by_g=sorted(gp, key=lambda x: -x['g']), q_by_g=sorted(gq, key=lambda x: x['g']))
        if i == 0:
            merge_losses = [x for x in gq if x['g'] < -MERGE_LOSS_MIN]
            top = pair['p_by_g'][:TOP_K]
            top_sum = sum(x['g'] for x in top)
            a_holds = bool(merge_losses)
            b_holds = delta > 0 and top_sum >= B_SHARE * delta
            v = dict(a_holds=a_holds, a_frames=[x['index'] for x in merge_losses],
                     a_loss=-sum(x['g'] for x in merge_losses), b_holds=b_holds,
                     b_top=[x['index'] for x in top], b_top_sum=top_sum,
                     b_share=round(top_sum / delta, 4) if delta > 0 else None)
            if b_holds:
                best = top[0]['pieces']
                sets = [set(x['toolchains']) for x in best]
                union = set().union(*sets)
                disjoint = sum(len(s) for s in sets) == len(union)
                if len(union) == 1 and 'other' not in union:
                    v['toolchain'] = 'rejected: every piece is in one toolchain'
                elif disjoint and len(union - {'other'}) >= 2:
                    v['toolchain'] = 'supported: the pieces fall in different toolchains'
                else:
                    v['toolchain'] = 'mixed'
                v['toolchain_pieces'] = [sorted(s) for s in sets]
            pair['verdict'] = v
        out['pairs'].append(pair)
    Path(summary_path).write_text(json.dumps(out, ensure_ascii=False, indent=1, sort_keys=True) + '\n',
                                  encoding='utf-8', newline='\n')
    for pr in out['pairs']:
        print(json.dumps({k: pr.get(k) for k in ('pair', 'delta', 'sum_g_p', 'sum_g_q', 'identity_holds', 'verdict')},
                         ensure_ascii=False))
    print(json.dumps(dict(check=dict(frames=out['check']['frames'], mismatches=len(out['check']['mismatches'])),
                          failed=len(failed))))


if __name__ == '__main__':
    args = sys.argv[1:]
    if len(args) in (5, 6) and args[0] == 'run' and (len(args) == 5 or args[5] == '--smoke'):
        run(*args[1:5], smoke=len(args) == 6)
    elif len(args) == 3 and args[0] == 'analyse':
        analyse(*args[1:])
    else:
        raise SystemExit(__doc__)
