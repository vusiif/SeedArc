# SPDX-License-Identifier: GPL-3.0-or-later
"""Windows local run (exploratory) of research/experiments/20261212-lzma2-asm-stages-main-001.

    python -I -B local_run.py --data DEV_TREES_TAR_ZST --manifest MANIFEST_TSV --bench DIR
        --seedarc SEEDARC_EXE --stages STAGES_EXE --work DIR --out RAW_JSONL [--skip-stages]

1. Unpacks the dup-local-dev-r1 pools `cargo` and `rustup` (each file checked against the
   manifest) and builds the same blobs as the India lzma2-mt task (byte order of relative path,
   each distinct content once); their SHA-256 must equal India's.
2. Encodes with lzma2_bench_c: per tree 0/1 at dict 256 MiB (smallest) and 128 MiB (smaller),
   and blocks 64/4 and 32/4 at dict 256 MiB.
3. Decodes every stream 5 times (order reversed on even repetitions): liblzma, SDK C, SDK asm;
   block streams also Lzma2DecMt at 4 threads with the C and the asm decoder.
4. Unless --skip-stages: packs each pool with the CLI at medium, smaller and smallest and runs
   seedarc_extract_stages with --jobs 1 and auto, 3 repetitions each.
One JSON line per measurement in RAW_JSONL.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import tarfile
import time
from compression import zstd
from pathlib import Path, PurePosixPath

MiB = 1 << 20
PREFIX = 'dup-local-dev-r1'
INDIA_BLOBS = {'cargo': '2223fcd5b082c1dfd525c2d334d985b24a9c18fdabb7aa74b97a2f0fe1935733',
               'rustup': 'd81dfc52d5a1a1f26735e45a311de2dd649002146bfd2739bbe5b3715e55d669'}
STREAMS = [('smallest', 256, 0, 1), ('smaller', 128, 0, 1), ('smallest', 256, 64, 4), ('smallest', 256, 32, 4)]
DECODE_REPS = 5
STAGE_TIERS = ['medium', 'smaller', 'smallest']

ap = argparse.ArgumentParser()
for name in ('--data', '--manifest', '--bench', '--seedarc', '--stages', '--work', '--out'):
    ap.add_argument(name, required=True, type=Path)
ap.add_argument('--skip-stages', action='store_true')
args = ap.parse_args()
work = args.work.resolve()
work.mkdir(parents=True, exist_ok=True)
raw = open(args.out, 'a', encoding='utf-8')
started = time.monotonic()


def emit(row):
    raw.write(json.dumps(row, sort_keys=True) + '\n')
    raw.flush()


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def run_json(argv):
    t0 = time.monotonic()
    p = subprocess.run([str(a) for a in argv], capture_output=True, text=True, errors='replace')
    lines = [json.loads(l) for l in p.stdout.splitlines() if l.startswith('{')]
    return lines, p.returncode, round(time.monotonic() - t0, 4), p.stderr[-500:]


cpu = subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-CimInstance Win32_Processor).Name'],
                     capture_output=True, text=True).stdout.strip()
emit(dict(kind='start', host='windows-local', platform=platform.platform(), cpu_model=cpu,
          cpu_count=os.cpu_count(), bench_c=sha(args.bench / 'lzma2_bench_c.exe'),
          bench_asm=sha(args.bench / 'lzma2_bench_asm.exe'), seedarc=sha(args.seedarc), stages=sha(args.stages)))

# 1. Data and blobs.
manifest = {}
for line in args.manifest.read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
data = work / 'data'
if not data.exists():
    tmp = work / 'data.tmp'
    if tmp.exists():
        shutil.rmtree(tmp)
    tmp.mkdir()
    options = {zstd.DecompressionParameter.window_log_max: 27}
    with zstd.ZstdFile(args.data, options=options) as z, tarfile.open(fileobj=z, mode='r|') as t:
        for m in t:
            p = PurePosixPath(m.name)
            if not m.name.startswith(PREFIX + '/') or p.is_absolute() or '..' in p.parts:
                continue
            if not (m.isfile() or m.isdir()):
                raise ValueError('unexpected entry ' + m.name)
            t.extract(m, tmp, filter='data')
    tmp.rename(data)
want = {k: v for k, v in manifest.items() if k.startswith(PREFIX + '/')}
got = [p for p in (data / PREFIX).rglob('*') if p.is_file()]
if len(got) != len(want):
    raise ValueError(f'{len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(data).as_posix()
    if rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('file differs: ' + rel)


def pool(name):
    for base in (data / PREFIX / 'files', data / PREFIX):
        if (base / name).is_dir():
            return base / name
    raise FileNotFoundError(name)


blobs = {}
for tree in ('cargo', 'rustup'):
    root = pool(tree)
    blob = work / f'{tree}.blob'
    if not blob.exists() or sha(blob) != INDIA_BLOBS[tree]:
        files = sorted((p for p in root.rglob('*') if p.is_file()), key=lambda p: p.relative_to(root).as_posix().encode())
        seen = set()
        with open(blob, 'wb') as out:
            for p in files:
                d = sha(p)
                if d not in seen:
                    seen.add(d)
                    with open(p, 'rb') as f:
                        shutil.copyfileobj(f, out, MiB)
    digest = sha(blob)
    emit(dict(kind='blob', tree=tree, bytes=blob.stat().st_size, sha256=digest, same_as_india=digest == INDIA_BLOBS[tree]))
    if digest != INDIA_BLOBS[tree]:
        raise ValueError(tree + ' blob differs from India')
    blobs[tree] = blob

# 2. Encode.
streams = work / 'streams'
streams.mkdir(exist_ok=True)
kept = []
for tree in blobs:
    for tier, dict_mib, block, threads in STREAMS:
        path = streams / f'{tree}-{tier}-{block}x{threads}.lz2'
        lines, code, wall, err = run_json([args.bench / 'lzma2_bench_c.exe', 'encode', blobs[tree], path,
                                           '--dict-mib', dict_mib, '--block-mib', block, '--threads', threads])
        emit(dict(kind='encode', tree=tree, tier=tier, block_mib=block, threads=threads, exit=code,
                  process_wall_s=wall, bench=lines[-1] if lines else None, stderr=err,
                  file_sha256=sha(path) if code == 0 else None))
        if code:
            raise RuntimeError('encode failed')
        kept.append((tree, tier, block, threads, path))

# 3. Decode.
for rep in range(1, DECODE_REPS + 1):
    for tree, tier, block, threads, path in kept:
        impls = [('c', 'liblzma', 1), ('c', 'sdk', 1), ('asm', 'sdk', 1)]
        if block:
            impls += [('c', 'sdkmt', 4), ('asm', 'sdkmt', 4)]
        if rep % 2 == 0:
            impls.reverse()
        for build, impl, t in impls:
            lines, code, wall, err = run_json([args.bench / f'lzma2_bench_{build}.exe', 'decode', path, blobs[tree],
                                               '--impl', impl, '--threads', t])
            emit(dict(kind='decode', rep=rep, tree=tree, tier=tier, block_mib=block, enc_threads=threads,
                      stream_bytes=path.stat().st_size - 1, build=build, impl=impl, threads=t, exit=code,
                      process_wall_s=wall, bench=lines[-1] if lines else None, stderr=err))
            if code:
                raise RuntimeError('decode failed')

# 4. Extract stages.
if not args.skip_stages:
    archives = work / 'archives'
    archives.mkdir(exist_ok=True)
    for tree in blobs:
        for tier in STAGE_TIERS:
            arc = archives / f'{tree}-{tier}.sarc'
            if not arc.exists():
                t0 = time.monotonic()
                p = subprocess.run([str(args.seedarc), 'compress', str(pool(tree)), '-o', str(arc), '--tier', tier],
                                   capture_output=True, text=True, errors='replace')
                emit(dict(kind='pack', tree=tree, tier=tier, exit=p.returncode, wall_s=round(time.monotonic() - t0, 2),
                          archive_bytes=arc.stat().st_size if p.returncode == 0 else None, stderr=p.stderr[-500:]))
                if p.returncode:
                    raise RuntimeError('pack failed')
            for jobs in ('1', 'auto'):
                stage_dir = work / 'stage-out'
                if stage_dir.exists():
                    shutil.rmtree(stage_dir)
                stage_dir.mkdir()
                lines, code, wall, err = run_json([args.stages, arc, stage_dir, '--jobs', jobs, '--reps', 3])
                for line in lines:
                    emit(dict(kind='stages', tree=tree, tier=tier, jobs_arg=jobs, **line))
                if code:
                    emit(dict(kind='stages-failed', tree=tree, tier=tier, jobs_arg=jobs, exit=code, stderr=err))
                    raise RuntimeError('stages failed')
                shutil.rmtree(stage_dir)

shutil.rmtree(streams)
emit(dict(kind='end', elapsed_s=round(time.monotonic() - started, 1)))
