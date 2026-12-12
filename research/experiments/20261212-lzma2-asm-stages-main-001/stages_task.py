# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261212-lzma2-asm-stages-main-001.

    stages_task.py        (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (the tree to measure, research tools included), 7zz (26.06,
SHA-checked), sdk.tar (as the lzma2-mt task: sdk-enc/, sdk-dec/), LzmaDecOpt-linux-x64.o (the SDK
x64 assembler decoder, assembled with ml64 /DABI_LINUX and converted to ELF; SHA-checked),
stages_task.py, task.sh.

1. Release build of source.zip with research tools (fixed toolchain of task
   20261123T123105Z-d5596074, never cleaned), 0 warnings, a short CTest. lzma2_bench twice: `c`
   (SDK C decoder) and `asm` (Z7_LZMA_DEC_OPT + the assembler object); 0 warnings.
2. Data as the lzma2-mt and 7-Zip tasks: dev trees SHA-checked file by file, the `hard` pool as
   tier-fix-r1, the cargo / rustup blobs (SHA must equal the lzma2-mt run).
3. Decoders: per blob, streams 0/1 and 64 MiB x 4 at dict 256 MiB; 5 repetitions of liblzma,
   SDK C and SDK asm, block streams also Lzma2DecMt at 4 threads with C and asm.
4. Stages: per tree cargo, rustup, hard and pair medium/5, smaller/7, smallest/9:
   SeedArc compress, then seedarc_extract_stages --jobs 1 and auto (3 repetitions each);
   7-Zip a -mx=N, then 3 repetitions of `t`, `t -mmt=1` and `x`. Plus 3 plain copies of each tree
   (cp -r) as the file-system baseline for writing it.
Every process is timed with wait4 (wall, CPU, peak RSS); one JSON line each in raw.jsonl.
Archives and outputs are deleted as soon as they are measured (disk budget).
"""
import hashlib
import json
import os
import platform
import random
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import tarfile
import time
import zipfile

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
MiB = 1 << 20
data_dir = Path.home() / 'seedarc-data' / 'dev040'
SEVENZIP_SHA = 'f94066e93f9a807547a3bff1021b3ec79d5ea4f57dfead018e9698182ad283b5'
SDK_TAR_SHA = '4edeb187744e423e28edf7f255828c63b96e69b9211db054fbabfdb1a2b3c3f1'
ASM_OBJ_SHA = '1ad4453c2a36f6e1c485e6043d9557c4c8a3be28fb41f5c0356173829a8766e1'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
BLOB_SHA = {'cargo': '2223fcd5b082c1dfd525c2d334d985b24a9c18fdabb7aa74b97a2f0fe1935733',
            'rustup': 'd81dfc52d5a1a1f26735e45a311de2dd649002146bfd2739bbe5b3715e55d669'}
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*|codec\..*|crc32c)$'
PAIRS = [('medium', 5), ('smaller', 7), ('smallest', 9)]
STREAMS = [(0, 1), (64, 4)]
DECODE_REPS = 5
STAGE_REPS = 3
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean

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


def remove_owned(path):
    path = Path(path).resolve()
    if path == work or work not in path.parents:
        raise ValueError('refusing to remove ' + str(path))
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def run(argv, label, timeout=3600, cwd=None):
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout, cwd=cwd)
    if proc.returncode:
        raise RuntimeError(label + ' failed; see ' + label + '.log')


def timed(argv, cwd=None):
    """One process: its stdout JSON lines, wall, CPU and peak RSS (wait4)."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, cwd=cwd)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    lines = []
    for line in out.decode(errors='replace').splitlines():
        if line.startswith('{'):
            try:
                lines.append(json.loads(line))
            except ValueError:
                pass
    return dict(lines=lines, wall_s=round(time.monotonic() - t0, 4), user_s=round(usage.ru_utime, 3),
                sys_s=round(usage.ru_stime, 3), maxrss_bytes=usage.ru_maxrss * 1024,
                exit=os.waitstatus_to_exitcode(status), tail=out.decode(errors='replace')[-300:])


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and p.name not in ('source.zip', '7zz'):
        shutil.copyfile(p, inputs / p.name)
checks = {'7zz': SEVENZIP_SHA, 'sdk.tar': SDK_TAR_SHA, 'LzmaDecOpt-linux-x64.o': ASM_OBJ_SHA}
for name, want in checks.items():
    if sha(work / name) != want:
        raise ValueError(name + ' differs from the expected file')
os.chmod(work / '7zz', 0o755)
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')
source = work / 'source'
source.mkdir()
with zipfile.ZipFile(work / 'source.zip') as z:
    for entry in z.infolist():
        p = PurePosixPath(entry.filename)
        if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
            raise ValueError('unsafe source entry')
        z.extract(entry, source)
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
release = work / 'release'
run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON', '-DCMAKE_CXX_COMPILER=' + str(gxx),
     '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(deps)], 'release-configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'release-build')
if 'warning:' in (results / 'release-build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see release-build.log')
note('ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-R', SHORT_TESTS], 'release-ctest')
bin_dir = work / 'bin'
bin_dir.mkdir()
core = bin_dir / 'seedarc'
stages = bin_dir / 'seedarc_extract_stages'
shutil.copy2(release / 'cli/seedarc', core)
shutil.copy2(release / 'research/tools/seedarc_extract_stages', stages)
remove_owned(release)

benchdir = work / 'bench'
benchdir.mkdir()
sdk, dec = work / 'sdk-enc', work / 'sdk-dec'
cflags = ['-O3', '-DNDEBUG', '-D_REENTRANT', '-D_FILE_OFFSET_BITS=64', '-D_LARGEFILE_SOURCE', '-fno-strict-aliasing',
          '-I' + str(dec), '-I' + str(sdk)]
log = []
common = []
for f in ['7zStream', 'Alloc', 'CpuArch', 'LzFind', 'LzFindMt', 'LzFindOpt', 'Lzma2Enc', 'LzmaEnc', 'MtCoder', 'MtDec',
          'Threads']:
    o = benchdir / f'{f}.o'
    log.append(subprocess.run([str(gcc), *cflags, '-c', str(sdk / f'{f}.c'), '-o', str(o)], env=env,
                              capture_output=True, text=True, check=True).stderr)
    common.append(str(o))
for variant, extra, objs in (('c', [], []), ('asm', ['-DZ7_LZMA_DEC_OPT'], [str(work / 'LzmaDecOpt-linux-x64.o')])):
    mine = []
    for f in ['LzmaDec', 'Lzma2Dec', 'Lzma2DecMt']:
        o = benchdir / f'{variant}_{f}.o'
        log.append(subprocess.run([str(gcc), *cflags, *extra, '-c', str(dec / f'{f}.c'), '-o', str(o)], env=env,
                                  capture_output=True, text=True, check=True).stderr)
        mine.append(str(o))
    log.append(subprocess.run([str(gxx), '-O3', '-DNDEBUG', '-std=c++23', '-Wall', '-Wextra', '-I' + str(dec),
                               '-I' + str(sdk), '-I' + str(deps / 'include'),
                               str(source / 'research/experiments/20261212-lzma2-mt-india-main-001/lzma2_bench.cpp'),
                               *common, *mine, *objs, str(deps / 'lib/liblzma.a'), '-lpthread', '-o',
                               str(benchdir / f'lzma2_bench_{variant}')],
                              env=env, capture_output=True, text=True, check=True).stderr)
(results / 'bench-build.log').write_text('\n'.join(log))
if 'warning' in '\n'.join(log):
    raise ValueError('the bench build has warnings; see bench-build.log')
remove_owned(source)
sevenzip_version = subprocess.run([str(work / '7zz')], capture_output=True, text=True, env=env).stdout
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
          seedarc_sha256=sha(core), stages_sha256=sha(stages), source_zip_sha256=sha(work / 'source.zip'),
          bench_c_sha256=sha(benchdir / 'lzma2_bench_c'), bench_asm_sha256=sha(benchdir / 'lzma2_bench_asm'),
          sevenzip_version=next((l for l in sevenzip_version.splitlines() if '7-Zip' in l), None),
          pairs=PAIRS, streams=STREAMS, decode_reps=DECODE_REPS, stage_reps=STAGE_REPS))

# 2. Data.
note('unpack')
zstd = shutil.which('zstd')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen([zstd, '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE, env=env) as dz:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix], stdin=dz.stdout, env=env)
    dz.stdout.close()
if proc.returncode or dz.returncode:
    raise RuntimeError('unpack failed')
want = {k: v for k, v in manifest.items() if k.startswith(prefix + '/')}
got = [p for p in (target / prefix).rglob('*') if p.is_file()]
if len(got) != len(want):
    raise ValueError(f'{prefix}: {len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)
tree = target / prefix


def pool(name):
    for base in (tree / 'files', tree):
        if (base / name).is_dir():
            return base / name
    raise FileNotFoundError(name)


note('hard pool')
hard = work / 'hard'
(hard / 'random').mkdir(parents=True)
rng = random.Random(20261208)
for i in range(96):
    (hard / 'random' / f'r{i:03d}.bin').write_bytes(rng.randbytes(4 * MiB))
del rng
packed = hard / 'packed'
packed.mkdir()
with subprocess.Popen(['tar', '-c', '--sort=name', '--mtime=@0', '--owner=0', '--group=0', '--numeric-owner',
                       '-C', str(target), prefix], stdout=subprocess.PIPE, env=env) as t, \
        subprocess.Popen([zstd, '-3', '-c'], stdin=t.stdout, stdout=subprocess.PIPE, env=env) as z:
    t.stdout.close()
    n = 0
    while chunk := z.stdout.read(4 * MiB):
        (packed / f'p{n:03d}.zst').write_bytes(chunk)
        n += 1
if t.returncode or z.returncode:
    raise RuntimeError('packed pool failed')
hashes = sorted((p.relative_to(hard).as_posix(), p.stat().st_size, sha(p)) for p in hard.rglob('*') if p.is_file())
emit(dict(kind='hard-pool', files=len(hashes), bytes=sum(h[1] for h in hashes),
          sha256_of_list=hashlib.sha256(json.dumps(hashes).encode()).hexdigest()))

# 3. Decoders.
note('blobs')
blobs = {}
for name in ('cargo', 'rustup'):
    root = pool(name)
    files = sorted((p for p in root.rglob('*') if p.is_file()), key=lambda p: p.relative_to(root).as_posix().encode())
    seen = set()
    blob = work / f'{name}.blob'
    with open(blob, 'wb') as out:
        for p in files:
            d = sha(p)
            if d not in seen:
                seen.add(d)
                with open(p, 'rb') as f:
                    shutil.copyfileobj(f, out, MiB)
    if sha(blob) != BLOB_SHA[name]:
        raise ValueError(name + ' blob differs from the lzma2-mt run')
    blobs[name] = blob
streams = work / 'streams'
streams.mkdir()
kept = []
for name in blobs:
    for block, threads in STREAMS:
        note(f'encode {name} {block}/{threads}')
        path = streams / f'{name}-{block}x{threads}.lz2'
        r = timed([benchdir / 'lzma2_bench_c', 'encode', blobs[name], path, '--dict-mib', 256, '--block-mib', block,
                   '--threads', threads])
        emit(dict(kind='encode', tree=name, block_mib=block, threads=threads, **r))
        if r['exit']:
            raise RuntimeError('encode failed')
        kept.append((name, block, threads, path))
for rep in range(1, DECODE_REPS + 1):
    for name, block, threads, path in kept:
        impls = [('c', 'liblzma', 1), ('c', 'sdk', 1), ('asm', 'sdk', 1)]
        if block:
            impls += [('c', 'sdkmt', 4), ('asm', 'sdkmt', 4)]
        if rep % 2 == 0:
            impls.reverse()
        for build, impl, t in impls:
            note(f'decode {rep} {name} {block} {build} {impl}')
            r = timed([benchdir / f'lzma2_bench_{build}', 'decode', path, blobs[name], '--impl', impl, '--threads', t])
            emit(dict(kind='decode', rep=rep, tree=name, block_mib=block, enc_threads=threads,
                      stream_bytes=path.stat().st_size - 1, build=build, impl=impl, threads=t, **r))
            if r['exit']:
                raise RuntimeError('decode failed')
remove_owned(streams)
for b in blobs.values():
    remove_owned(b)

# 4. Stages.
trees = dict(cargo=pool('cargo'), rustup=pool('rustup'), hard=hard)
scratch = work / 'scratch'
scratch.mkdir()
for name, root in trees.items():
    for rep in range(1, STAGE_REPS + 1):
        note(f'copy {name} {rep}')
        dest = scratch / 'copy'
        r = timed(['cp', '-r', root, dest])
        emit(dict(kind='copy', tree=name, rep=rep, **r))
        remove_owned(dest)
    for tier, level in PAIRS:
        note(f'seedarc {name} {tier}')
        arc = scratch / f'{name}-{tier}.sarc'
        r = timed([core, 'compress', root, '-o', arc, '--tier', tier])
        emit(dict(kind='pack', tool='seedarc', tree=name, tier=tier, archive_bytes=arc.stat().st_size if arc.exists() else None, **r))
        if r['exit']:
            raise RuntimeError('seedarc compress failed')
        for jobs in ('1', 'auto'):
            note(f'stages {name} {tier} {jobs}')
            out_dir = scratch / 'stages'
            out_dir.mkdir()
            r = timed([stages, arc, out_dir, '--jobs', jobs, '--reps', STAGE_REPS])
            for line in r.pop('lines'):
                emit(dict(kind='stages', tree=name, tier=tier, jobs_arg=jobs, **line))
            emit(dict(kind='stages-process', tree=name, tier=tier, jobs_arg=jobs, **r))
            if r['exit']:
                raise RuntimeError('stages failed')
            remove_owned(out_dir)
        remove_owned(arc)

        note(f'7z {name} {level}')
        arc = scratch / f'{name}-mx{level}.7z'
        r = timed([work / '7zz', 'a', '-t7z', '-bd', '-y', f'-mx={level}', arc, '.'], cwd=root)
        emit(dict(kind='pack', tool='7z', tree=name, level=level, archive_bytes=arc.stat().st_size if arc.exists() else None,
                  **{k: v for k, v in r.items() if k != 'lines'}))
        if r['exit']:
            raise RuntimeError('7z a failed')
        for rep in range(1, STAGE_REPS + 1):
            for op, argv in (('t', ['t', '-bd', arc]), ('t1', ['t', '-bd', '-mmt=1', arc]),
                             ('x', ['x', '-bd', '-y', '-o' + str(scratch / 'x'), arc])):
                note(f'7z {name} {level} {op} {rep}')
                r = timed([work / '7zz', *argv])
                emit(dict(kind='7z', tree=name, level=level, op=op, rep=rep,
                          **{k: v for k, v in r.items() if k != 'lines'}))
                if r['exit']:
                    raise RuntimeError('7z ' + op + ' failed')
                if op == 'x':
                    remove_owned(scratch / 'x')
        remove_owned(arc)
for p in (target, hard, scratch):
    remove_owned(p)
emit(dict(kind='end', elapsed_s=round(time.monotonic() - started, 1)))
note('done')
