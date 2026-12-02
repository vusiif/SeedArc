#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""E1 of preference-search-r0 (DEV-065): does a sample rank recipes the way the full tree does?

Rules fixed before any measurement (do not change them after looking at results; a changed rule
is a new run):

Trees (dev only, dup-local-dev-r1; no holdout): "all" = files/, "cargo" = files/cargo,
"rustup" = files/rustup. npm (19 MB) is smaller than the smallest sample and is not a tree of
its own.

Candidates: CANDIDATES below, 13 recipes of mapping revision 3, fixed in this order. The order
is also the tie-break when two candidates give the same bytes.

Samples, two rules, each with a byte budget (MiB): "all" 64 / 128 / 256, "cargo" and "rustup"
64 / 128. A file is taken whole or not at all; files that would overflow the budget are skipped
and filling continues.
  - file: files ordered by sha256("e1-r0:file:" + relative path), filled greedily.
  - run:  files ordered by relative path (UTF-8 bytes), cut into contiguous runs that close as
          soon as they reach 8 MiB; runs ordered by sha256("e1-r0:run:" + first path in the
          run), taken whole, filled greedily. Keeps neighbours (versions of one crate) together.
Samples are copies (not links) under the work directory, with the same relative paths.

Measure: complete archive bytes from `recipe-pack seed RECIPE DIR OUT` with `--jobs auto`
(bytes do not depend on the worker count). Each archive is hashed and then deleted; wall time is
recorded as an observation only (E1 is about size).

Analysis (`--analyse RAW.jsonl`), per tree and sample (rule, size):
  - regret: full bytes of the candidate the sample ranks first, over the smallest full bytes,
    minus 1;
  - pairs: among candidate pairs whose full sizes differ by at least 2%, the share the sample
    orders the same way;
  - Spearman rho of the two rankings (ties get the candidate-order tie-break);
  - top-3 overlap.
A (rule, size) passes when, on every tree it was run on, regret <= 0.5% and every pair with a
full difference >= 2% is ordered correctly. E1 passes if some (rule, size) with size <= 128 MiB
passes.

Usage:
  python -I -B e1_sample_rank.py run TOOL DATA_ROOT WORK_DIR RAW.jsonl
  python -I -B e1_sample_rank.py analyse RAW.jsonl SUMMARY.json
WORK_DIR and RAW.jsonl must not exist yet.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

CANDIDATES = [
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup',                 # fast tier
    'solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup',
    'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-128MiB/dedup',
    'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup',     # middle tier
    'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-256MiB/dedup',
    'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup',      # small tier
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB',                       # no dedup
    'solid/lzma2-9e/g1-r0/frame-32MiB/dedup',                     # liblzma
    'solid/lzma2-6-sdk/g1-r0/frame-32MiB/dedup',
    'solid/zstd-19/g1-r0/frame-128MiB/dedup',
    'solid/zstd-19/g1-r0/frame-32MiB/dedup',
    'solid/zstd-9/g1-r0/frame-32MiB/dedup',
    'solid/zstd-3/g1-r0/frame-32MiB/dedup',
]
TREES = {'all': ('', [64, 128, 256]), 'cargo': ('cargo', [64, 128]), 'rustup': ('rustup', [64, 128])}
RULES = ['file', 'run']
RUN_BYTES = 8 << 20
MIB = 1 << 20


def list_files(root):
    out = []
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames.sort()
        for name in filenames:
            p = Path(dirpath) / name
            if p.is_symlink() or not p.is_file():
                raise SystemExit(f'not a regular file: {p}')
            rel = p.relative_to(root).as_posix()
            out.append((rel, p.stat().st_size))
    out.sort(key=lambda e: e[0].encode('utf-8'))
    return out


def h(text):
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def fill(groups, budget):
    taken, total = [], 0
    for group in groups:
        size = sum(s for _, s in group)
        if total + size <= budget:
            taken.extend(group)
            total += size
    return sorted(taken, key=lambda e: e[0].encode('utf-8')), total


def sample(files, rule, budget):
    if rule == 'file':
        return fill([[e] for e in sorted(files, key=lambda e: h('e1-r0:file:' + e[0]))], budget)
    runs, cur, cur_bytes = [], [], 0
    for e in files:  # already in path order
        cur.append(e)
        cur_bytes += e[1]
        if cur_bytes >= RUN_BYTES:
            runs.append(cur)
            cur, cur_bytes = [], 0
    if cur:
        runs.append(cur)
    return fill(sorted(runs, key=lambda r: h('e1-r0:run:' + r[0][0])), budget)


def copy_sample(src_root, entries, dest):
    dest.mkdir(parents=True, exist_ok=False)
    for rel, size in entries:
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src_root / rel, target)
        if target.stat().st_size != size:
            raise SystemExit(f'copy size mismatch: {rel}')


def manifest_hash(entries):
    return h('\n'.join(f'{rel}\t{size}' for rel, size in entries))


def pack(tool, recipe, src, out):
    t0 = time.perf_counter()
    proc = subprocess.run([str(tool), '--jobs', 'auto', 'recipe-pack', 'seed', recipe, str(src), str(out)],
                          capture_output=True, text=True, encoding='utf-8', errors='replace')
    seconds = time.perf_counter() - t0
    rec = {'exit': proc.returncode, 'seconds': round(seconds, 3)}
    if proc.returncode != 0:
        rec['stderr'] = proc.stderr[-2000:]
        return rec
    data = out.read_bytes()
    rec['bytes'] = len(data)
    rec['sha256'] = hashlib.sha256(data).hexdigest()
    out.unlink()
    return rec


def run(tool, data_root, work, raw_path):
    tool = Path(tool).resolve(strict=True)
    data_root = Path(data_root).resolve(strict=True)
    work = Path(work).resolve()
    raw_path = Path(raw_path).resolve()
    if work.exists() or raw_path.exists():
        raise SystemExit('WORK_DIR and RAW.jsonl must not exist')
    work.mkdir(parents=True)
    out = work / 'out.sadx'
    with raw_path.open('x', encoding='utf-8', newline='\n') as raw:
        def emit(obj):
            raw.write(json.dumps(obj, ensure_ascii=False, sort_keys=True) + '\n')
            raw.flush()
        emit({'event': 'start', 'candidates': CANDIDATES, 'trees': TREES, 'rules': RULES,
              'run_bytes': RUN_BYTES, 'tool_sha256': hashlib.sha256(tool.read_bytes()).hexdigest(),
              'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})
        def measure(tree, name, src, entries):
            emit({'event': 'input', 'tree': tree, 'input': name, 'files': len(entries),
                  'input_bytes': sum(s for _, s in entries), 'manifest_sha256': manifest_hash(entries)})
            for recipe in CANDIDATES:
                rec = pack(tool, recipe, src, out)
                rec.update({'event': 'pack', 'tree': tree, 'input': name, 'recipe': recipe})
                emit(rec)
                print(f"{tree} {name} {recipe} exit={rec['exit']} {rec.get('bytes')} {rec['seconds']}s",
                      flush=True)

        # One sample copy on disk at a time (the server task has a 2 GiB disk budget).
        for tree, (sub, sizes) in TREES.items():
            root = data_root / sub if sub else data_root
            files = list_files(root)
            measure(tree, 'full', root, files)
            for rule in RULES:
                for mib in sizes:
                    entries, _ = sample(files, rule, mib * MIB)
                    dest = work / 'samples' / tree / f'{rule}-{mib}'
                    copy_sample(root, entries, dest)
                    measure(tree, f'{rule}-{mib}', dest, entries)
                    shutil.rmtree(dest)
        emit({'event': 'end', 'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})


def ranking(sizes):
    order = sorted(range(len(CANDIDATES)), key=lambda i: (sizes[i], i))
    rank = [0] * len(CANDIDATES)
    for r, i in enumerate(order):
        rank[i] = r
    return order, rank


def analyse(raw_path, summary_path):
    packs = {}
    inputs = {}
    for line in Path(raw_path).read_text(encoding='utf-8').splitlines():
        obj = json.loads(line)
        if obj['event'] == 'pack':
            if obj['exit'] != 0:
                raise SystemExit(f'failed pack in raw data: {obj}')
            packs[(obj['tree'], obj['input'], obj['recipe'])] = obj['bytes']
        elif obj['event'] == 'input':
            inputs[(obj['tree'], obj['input'])] = obj
    n = len(CANDIDATES)
    rows, verdict = [], {}
    for tree, (_, sizes) in TREES.items():
        full = [packs[(tree, 'full', r)] for r in CANDIDATES]
        f_order, f_rank = ranking(full)
        best = full[f_order[0]]
        for rule in RULES:
            for mib in sizes:
                name = f'{rule}-{mib}'
                s = [packs[(tree, name, r)] for r in CANDIDATES]
                s_order, s_rank = ranking(s)
                regret = full[s_order[0]] / best - 1
                pairs = ok = 0
                wrong = []
                for i in range(n):
                    for j in range(i + 1, n):
                        if abs(full[i] - full[j]) / min(full[i], full[j]) >= 0.02:
                            pairs += 1
                            if (full[i] < full[j]) == (s[i] < s[j]) and s[i] != s[j]:
                                ok += 1
                            else:
                                wrong.append([CANDIDATES[i], CANDIDATES[j]])
                d2 = sum((f_rank[i] - s_rank[i]) ** 2 for i in range(n))
                rho = 1 - 6 * d2 / (n * (n * n - 1))
                ties = n - len(set(s))
                row = {'tree': tree, 'input': name, 'input_bytes': inputs[(tree, name)]['input_bytes'],
                       'files': inputs[(tree, name)]['files'],
                       'sample_first': CANDIDATES[s_order[0]], 'full_first': CANDIDATES[f_order[0]],
                       'regret': regret, 'pairs_2pct': pairs, 'pairs_ok': ok, 'pairs_wrong': wrong,
                       'spearman': rho, 'top3_overlap': len(set(s_order[:3]) & set(f_order[:3])),
                       'sample_ties': ties}
                rows.append(row)
                passed = regret <= 0.005 and ok == pairs
                verdict.setdefault(name, []).append(passed)
    per_config = {k: all(v) for k, v in verdict.items()}
    e1 = any(ok for k, ok in per_config.items() if int(k.split('-')[1]) <= 128)
    full_table = {tree: {r: packs[(tree, 'full', r)] for r in CANDIDATES} for tree in TREES}
    Path(summary_path).open('x', encoding='utf-8', newline='\n').write(
        json.dumps({'rows': rows, 'per_config_pass': per_config, 'e1_pass': e1, 'full': full_table},
                   ensure_ascii=False, indent=1) + '\n')
    for row in rows:
        print(f"{row['tree']:6} {row['input']:9} regret={row['regret']*100:6.2f}% "
              f"pairs={row['pairs_ok']}/{row['pairs_2pct']} rho={row['spearman']:.3f} "
              f"top3={row['top3_overlap']} ties={row['sample_ties']} first={row['sample_first']}")
    print('per config:', per_config, '| E1 pass:', e1)


if __name__ == '__main__':
    if len(sys.argv) == 6 and sys.argv[1] == 'run':
        run(*sys.argv[2:])
    elif len(sys.argv) == 4 and sys.argv[1] == 'analyse':
        analyse(*sys.argv[2:])
    else:
        raise SystemExit(__doc__)
