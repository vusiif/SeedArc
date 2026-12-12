# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261212-lzma2-mt-india-main-001 (7-Zip gap items 1 and 2).

    lzma2_task.py         (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: lzma2_task.py, lzma2_bench.cpp, build_bench.sh, sdk.tar (sdk-enc/ = the
vendored third_party/lzma-sdk/C with its patches, sdk-dec/ = LzmaDec, Lzma2Dec, Lzma2DecMt .c/.h
from the same SDK 26.06 archive).

1. Build lzma2_bench with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned)
   and its pinned liblzma 5.8.4; 0 warnings.
2. Data: the P5 / rev002-servers dev trees `cargo` and `rustup` (SHA-checked archive, then file
   by file against its manifest). One blob per tree: the files in byte order of their relative
   path, each distinct content once (SHA-256), concatenated.
3. Encode (item 1), 3 repetitions, configurations in a rotating order: for each tree and each of
   smallest (dict 256 MiB, whole blob) and smaller (dict 128 MiB, first 256 MiB), block size /
   block threads 0/1 (production), 128/2, 64/2, 64/4, 32/4.
4. Decode (item 2), 5 repetitions: every stream from repetition 1 with liblzma and the SDK
   single-thread decoder; the block streams also with Lzma2DecMt at 1, 2 and 4 threads. Every
   decode is compared with the blob.
Each measurement is its own process (wall, CPU and peak RSS via wait4); one JSON line each in
raw.jsonl.
"""
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import shutil
import subprocess
import sys
import tarfile
import time

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
MiB = 1 << 20
data_dir = Path.home() / 'seedarc-data' / 'dev040'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean
TIERS = {'smallest': dict(dict_mib=256, limit=0), 'smaller': dict(dict_mib=128, limit=256 * MiB)}
CONFIGS = [(0, 1), (128, 2), (64, 2), (64, 4), (32, 4)]
ENCODE_REPS = 3
DECODE_REPS = 5

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))
raw = open(results / 'raw.jsonl', 'a')


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def note(phase):
    (results / 'progress.json').write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))


def emit(row):
    raw.write(json.dumps(row, sort_keys=True) + '\n')
    raw.flush()


def run(argv, label, timeout=3600):
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=timeout)
    if proc.returncode:
        raise RuntimeError(label + ' failed; see ' + label + '.log')


def measured(argv):
    """One bench process: its JSON line, wall, CPU and peak RSS (wait4)."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    out = proc.stdout.read()
    err = proc.stderr.read()
    _, status, usage = os.wait4(proc.pid, 0)
    line = out.decode(errors='replace').strip().splitlines()
    try:
        bench = json.loads(line[-1]) if line else {}
    except ValueError:
        bench = dict(unparsed=line[-1][:500])
    return dict(bench=bench, process_wall_s=round(time.monotonic() - t0, 4), user_s=round(usage.ru_utime, 3),
                sys_s=round(usage.ru_stime, 3), maxrss_bytes=usage.ru_maxrss * 1024,
                exit=os.waitstatus_to_exitcode(status), stderr=err.decode(errors='replace')[-500:])


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file():
        shutil.copyfile(p, inputs / p.name)
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')
with tarfile.open(work / 'sdk.tar') as t:
    for m in t.getmembers():
        p = PurePosixPath(m.name)
        if p.is_absolute() or '..' in p.parts or not (m.isfile() or m.isdir()):
            raise ValueError('unsafe sdk.tar entry ' + m.name)
    t.extractall(work, filter='data')

# 1. Build.
note('build')
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
deps = prior / 'build/vcpkg_installed/x64-linux'
run(['bash', work / 'build_bench.sh', work / 'sdk-enc', work / 'sdk-dec', deps, work / 'bench', gcc, gxx], 'build')
if 'warning:' in (results / 'build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see build.log')
bench = work / 'bench' / 'lzma2_bench'
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
          bench_sha256=sha(bench), sdk_tar_sha256=sha(work / 'sdk.tar'),
          tiers=TIERS, configs=CONFIGS, encode_reps=ENCODE_REPS, decode_reps=DECODE_REPS))

# 2. Data and blobs.
note('unpack')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen(['zstd', '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE, env=env) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix], stdin=dec.stdout, env=env)
    dec.stdout.close()
if proc.returncode or dec.returncode:
    raise RuntimeError('unpack failed')
want = {k: v for k, v in manifest.items() if k.startswith(prefix + '/')}
got = [p for p in (target / prefix).rglob('*') if p.is_file()]
if len(got) != len(want):
    raise ValueError(f'{prefix}: {len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)


def pool(name):
    for base in (target / prefix / 'files', target / prefix):
        if (base / name).is_dir():
            return base / name
    raise FileNotFoundError(name)


blobs = {}
for tree in ('cargo', 'rustup'):
    root = pool(tree)
    files = sorted((p for p in root.rglob('*') if p.is_file()), key=lambda p: p.relative_to(root).as_posix().encode())
    seen = set()
    blob = work / f'{tree}.blob'
    count = 0
    with open(blob, 'wb') as out:
        for p in files:
            d = sha(p)
            if d in seen:
                continue
            seen.add(d)
            count += 1
            with open(p, 'rb') as f:
                shutil.copyfileobj(f, out, MiB)
    blobs[tree] = blob
    emit(dict(kind='blob', tree=tree, files=len(files), distinct=count, bytes=blob.stat().st_size, sha256=sha(blob)))
shutil.rmtree(target)

# 3. Encode.
streams = work / 'streams'
streams.mkdir()
cases = [(tree, tier, block, threads) for tree in blobs for tier in TIERS for block, threads in CONFIGS]
for rep in range(1, ENCODE_REPS + 1):
    shift = (rep - 1) * 2 % len(cases)
    for tree, tier, block, threads in cases[shift:] + cases[:shift]:
        note(f'encode rep {rep} {tree} {tier} {block}/{threads}')
        s = TIERS[tier]
        path = streams / f'{tree}-{tier}-{block}x{threads}.lz2'
        r = measured([bench, 'encode', blobs[tree], path, '--dict-mib', s['dict_mib'], '--block-mib', block,
                      '--threads', threads, '--limit', s['limit']])
        row = dict(kind='encode', rep=rep, tree=tree, tier=tier, block_mib=block, threads=threads, **r)
        if r['exit'] == 0 and path.exists():
            row['file_sha256'] = sha(path)
        emit(row)
        if rep != 1:
            path.unlink(missing_ok=True)
        else:
            path.rename(path.with_suffix('.keep'))

# 4. Decode.
kept = sorted(streams.glob('*.keep'))
for rep in range(1, DECODE_REPS + 1):
    for path in kept:
        tree, tier, cfg = path.stem.split('-')
        block, threads = map(int, cfg.split('x'))
        limit = TIERS[tier]['limit']
        impls = [('liblzma', 1), ('sdk', 1)] + ([('sdkmt', 1), ('sdkmt', 2), ('sdkmt', 4)] if block else [('sdkmt', 4)])
        if rep % 2 == 0:
            impls.reverse()
        for impl, t in impls:
            note(f'decode rep {rep} {path.stem} {impl} {t}')
            r = measured([bench, 'decode', path, blobs[tree], '--impl', impl, '--threads', t, '--limit', limit])
            emit(dict(kind='decode', rep=rep, tree=tree, tier=tier, block_mib=block, enc_threads=threads,
                      stream_bytes=path.stat().st_size - 1, impl=impl, threads=t, **r))
shutil.rmtree(streams)
for b in blobs.values():
    b.unlink()
emit(dict(kind='end', elapsed_s=round(time.monotonic() - started, 1)))
note('done')
