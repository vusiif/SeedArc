# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r3 one-time evaluation (plan and verdicts fixed before: research/ideas/holdout-r3.md §3-4).

For each pool of holdout-r3 (one tree per pool) and each of the five tiers, packs twice with
--recipe and --jobs 1: the tier's recipe (with /x86) and the same recipe without /x86. Every archive
is verified, extracted, and every extracted file is checked against the local manifest by size and
SHA256 (and no extra file may appear). Then:
  H1: every command exits 0 and every extraction matches;
  H2: image pool, every tier: bytes(x86) <= 0.985 * bytes(plain);
  H3: other pools, every tier: equal frame bytes; the x86 GEN body is the plain one with revision 5
      and Seed + 74 472; the raw (decompressed) trailers are equal once the plain one's GEN copy is
      replaced by the x86 GEN body. The archive sizes may differ by a few bytes, because the trailer
      is Zstandard-compressed and holds a copy of the GEN record (amended before any holdout run,
      research/ideas/holdout-r3.md §4).
Archive bytes do not depend on --jobs or the machine; times are recorded, not judged.

  python -I -B research/scripts/holdout_r3_eval.py --seedarc EXE --out RUN_DIR --work WORK_DIR [--workers N]
      [--pools a,b] [--files DIR]   (--files: another tree with the same layout, for a smoke run)
Results: RUN_DIR/packs.jsonl (one line per archive) and RUN_DIR/verdict.json.
"""
import argparse
import compression.zstd
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
LOCAL = ROOT / 'research/local/holdout-r3'
TIERS = {
    'smallest': 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86',
    'smaller': 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',
    'medium': 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
    'faster': 'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
    'fastest': 'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',
}
POOLS = ['image', 'text', 'binary', 'media', 'redundant']
R4_COUNT = 74_472
H2_RATIO = 0.985
lock = threading.Lock()


def sha_file(path):
    with open(path, 'rb') as s:
        return hashlib.file_digest(s, 'sha256').hexdigest()


def manifest(files_dir):
    """pool -> {relative path below the pool: (size, sha256)}"""
    out = {p: {} for p in POOLS}
    for line in (LOCAL / 'local-manifest.tsv').read_text(encoding='utf-8').splitlines():
        _fid, tree, size, digest, _src = line.split('\t')
        pool, rel = tree.split('/', 1)
        out[pool][rel] = (int(size), digest)
    return out


def run(cmd, log):
    t = time.perf_counter()
    p = subprocess.run(cmd, capture_output=True)
    dt = time.perf_counter() - t
    log.write(f'$ {" ".join(map(str, cmd))}\nexit {p.returncode} in {dt:.1f} s\n'
              + p.stdout.decode('utf-8', 'replace') + p.stderr.decode('utf-8', 'replace') + '\n')
    return p.returncode, dt, p.stdout.decode('utf-8', 'replace')


def check_tree(out_dir, want):
    got = {}
    for p in out_dir.rglob('*'):
        if p.is_file():
            got[p.relative_to(out_dir).as_posix()] = p
    if set(got) != set(want):
        return f'{len(set(want) - set(got))} missing, {len(set(got) - set(want))} extra'
    for rel, (size, digest) in want.items():
        p = got[rel]
        if p.stat().st_size != size or sha_file(p) != digest:
            return 'differs: ' + rel
    return 'ok'


def one(exe, files_dir, work, logs, want, pool, tier, variant):
    recipe = TIERS[tier] if variant == 'x86' else TIERS[tier].removesuffix('/x86')
    name = f'{pool}-{tier}-{variant}'
    arc = work / f'{name}.sarc'
    ext = work / f'{name}.out'
    for p in (arc, ext):
        if p.exists():
            shutil.rmtree(p) if p.is_dir() else p.unlink()
    row = dict(pool=pool, tier=tier, variant=variant, recipe=recipe)
    with open(logs / f'{name}.log', 'w', encoding='utf-8') as log:
        row['pack_exit'], row['pack_s'], _ = run([exe, 'compress', files_dir / pool, '-o', arc, '--recipe', recipe,
                                                  '--jobs', '1'], log)
        if row['pack_exit'] == 0:
            row['bytes'] = arc.stat().st_size
            row['sha256'] = sha_file(arc)
            code, _, out = run([exe, 'describe', arc], log)
            row['describe_exit'] = code
            try:
                row['describe'] = json.loads(out)
            except ValueError:
                row['describe'] = None
            row['verify_exit'], row['verify_s'], _ = run([exe, 'verify', arc, '--jobs', '1'], log)
            row['extract_exit'], row['extract_s'], _ = run([exe, 'extract', arc, '-o', ext, '--jobs', '1'], log)
            row['tree_check'] = check_tree(ext, want[pool]) if row['extract_exit'] == 0 else 'not extracted'
            if ext.exists():
                shutil.rmtree(ext)
    row['h1'] = (row['pack_exit'] == 0 and row.get('describe_exit') == 0 and row.get('verify_exit') == 0
                 and row.get('extract_exit') == 0 and row.get('tree_check') == 'ok')
    with lock:
        print(json.dumps({k: row.get(k) for k in ('pool', 'tier', 'variant', 'bytes', 'pack_s', 'h1')}),
              flush=True)
    return row


def layout(path):
    with open(path, 'rb') as f:
        head = f.read(44)
        f.seek(0, 2)
        size = f.tell()
        f.seek(size - 24)
        trailer, stored = struct.unpack('<QI', f.read(12))
        body = struct.unpack('<I', head[40:44])[0]
        f.seek(44)
        gen = f.read(body)
        f.seek(trailer)
        raw_len = struct.unpack('<Q', f.read(8))[0]
        raw = compression.zstd.decompress(f.read(stored - 8))
    if len(raw) != raw_len:
        raise SystemExit(f'{path}: trailer length')
    return 32 + 16 + body, trailer, gen, raw


def frames_equal(a, b):
    a0, a1, ga, ta = layout(a)
    b0, b1, gb, tb = layout(b)
    if a1 - a0 != b1 - b0:
        return False, False, False
    seed = struct.unpack('<I', ga[20:24])[0]
    want = ga[:16] + struct.pack('<H', 5) + ga[18:20] + struct.pack('<I', seed + R4_COUNT) + ga[24:]
    gen_ok = struct.unpack('<H', ga[16:18])[0] == 4 and want == gb
    trailer_ok = ta.count(ga) == 1 and ta.replace(ga, gb) == tb
    with open(a, 'rb') as x, open(b, 'rb') as y:
        x.seek(a0)
        y.seek(b0)
        left = a1 - a0
        while left:
            n = min(left, 1 << 22)
            if x.read(n) != y.read(n):
                return False, gen_ok, trailer_ok
            left -= n
    return True, gen_ok, trailer_ok


def main():
    a = argparse.ArgumentParser()
    a.add_argument('--seedarc', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--work', required=True)
    a.add_argument('--workers', type=int, default=3)
    a.add_argument('--pools', default=','.join(POOLS))
    a.add_argument('--files', default=str(LOCAL / 'files'))
    a = a.parse_args()
    exe = str(Path(a.seedarc).resolve(strict=True))
    out, work, files_dir = Path(a.out), Path(a.work), Path(a.files)
    pools = a.pools.split(',')
    if (out / 'packs.jsonl').exists():
        raise SystemExit('refuse to overwrite ' + str(out / 'packs.jsonl'))
    logs = out / 'logs'
    logs.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    if files_dir == LOCAL / 'files':
        want = manifest(files_dir)
    else:  # smoke run: the tree itself is the reference
        want = {p: {q.relative_to(files_dir / p).as_posix(): (q.stat().st_size, sha_file(q))
                    for q in (files_dir / p).rglob('*') if q.is_file()} for p in pools}
    jobs = [(p, t, v) for t in TIERS for p in pools for v in ('x86', 'plain')]  # slow tiers first
    start = time.time()
    with ThreadPoolExecutor(a.workers) as pool_ex:
        rows = list(pool_ex.map(lambda j: one(exe, files_dir, work, logs, want, *j), jobs))
    with open(out / 'packs.jsonl', 'w', encoding='utf-8', newline='\n') as f:
        for r in rows:
            f.write(json.dumps(r, ensure_ascii=False) + '\n')
    by = {(r['pool'], r['tier'], r['variant']): r for r in rows}
    pairs = []
    for p in pools:
        for t in TIERS:
            x, y = by[(p, t, 'x86')], by[(p, t, 'plain')]
            e = dict(pool=p, tier=t, x86=x.get('bytes'), plain=y.get('bytes'))
            if x.get('bytes') and y.get('bytes'):
                e['ratio'] = x['bytes'] / y['bytes']
                e['frames_equal'], e['gen_ok'], e['trailer_ok'] = frames_equal(work / f'{p}-{t}-plain.sarc', work / f'{p}-{t}-x86.sarc')
                if p == 'image':
                    e['h2'] = e['ratio'] <= H2_RATIO
                else:
                    e['h3'] = e['frames_equal'] and e['gen_ok'] and e['trailer_ok']
            pairs.append(e)
    verdict = dict(seedarc=exe, seedarc_sha256=sha_file(exe), pools=pools, wall_s=round(time.time() - start, 1),
                   h1=all(r['h1'] for r in rows),
                   h2=all(e.get('h2', False) for e in pairs if e['pool'] == 'image') if 'image' in pools else None,
                   h3=all(e.get('h3', False) for e in pairs if e['pool'] != 'image'),
                   pairs=pairs)
    (out / 'verdict.json').write_text(json.dumps(verdict, indent=1) + '\n', encoding='utf-8', newline='\n')
    print(json.dumps({k: verdict[k] for k in ('h1', 'h2', 'h3', 'wall_s')}))


if __name__ == '__main__':
    main()
