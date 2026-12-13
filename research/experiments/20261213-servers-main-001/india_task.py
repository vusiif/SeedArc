# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261213-servers-main-001 (made from the REV-002 enc_task.py
and the asm-stages stages_task.py).

    india_task.py         (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source-new.zip (main c56790b), source-old.zip (main 0739678, before the
encoder-release fix 9884579), sdk.tar (as the lzma2-mt task: sdk-enc/, sdk-dec/), enc_run.py
(REV-002 driver, unchanged), india_task.py, task.sh.

1. Release builds with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned): new
   in full, 0 warnings, short CTest; old only the CLI, 0 warnings. lzma2_bench (SDK C decoder),
   0 warnings.
2. Data: dev trees SHA-checked file by file; the `hard` pool as tier-fix-r1; the cargo / rustup
   blobs (SHA must equal the lzma2-mt run).
3. Encoder-release fix: enc_run.py, 3 repetitions, old and new alternating, cargo and rustup with
   medium, smaller and smallest (peak RSS, wall, SHA-256 of every archive; same bytes required).
4. Block split before the decision (research/ideas/lzma2-block-split-r0.md, section 2 item 1):
   lzma2_bench encode on two concatenated inputs, `mid` = cargo blob + rustup blob (474 MB) and
   `big` = mid + the hard pool files in name order (994 MB); every stream is decoded once with
   liblzma and compared. Threads only where two encoders fit in memory (bytes never depend on
   the thread count).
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
SDK_TAR_SHA = '4edeb187744e423e28edf7f255828c63b96e69b9211db054fbabfdb1a2b3c3f1'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
BLOB_SHA = {'cargo': '2223fcd5b082c1dfd525c2d334d985b24a9c18fdabb7aa74b97a2f0fe1935733',
            'rustup': 'd81dfc52d5a1a1f26735e45a311de2dd649002146bfd2739bbe5b3715e55d669'}
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*|codec\..*|crc32c)$'
TIERS = 'medium,smaller,smallest'
REPS = 3
# (input, dict MiB, block MiB (0 = one solid block), block threads)
BLOCKS = [('mid', 256, 0, 1), ('mid', 256, 256, 1), ('mid', 128, 0, 1), ('mid', 128, 128, 2), ('mid', 128, 256, 2),
          ('big', 256, 0, 1), ('big', 256, 512, 1), ('big', 256, 256, 1), ('big', 128, 0, 1), ('big', 128, 256, 1),
          ('big', 128, 128, 1)]
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))
raw = open(results / 'blocks.jsonl', 'a')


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


def timed(argv):
    """One process: its stdout JSON lines, wall, CPU and peak RSS (wait4)."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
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


def unzip(name):
    dest = work / name.removesuffix('.zip')
    dest.mkdir()
    with zipfile.ZipFile(work / name) as z:
        for entry in z.infolist():
            p = PurePosixPath(entry.filename)
            if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
                raise ValueError('unsafe source entry')
            z.extract(entry, dest)
    return dest


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
if sha(work / 'sdk.tar') != SDK_TAR_SHA:
    raise ValueError('sdk.tar differs from the expected file')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')
with tarfile.open(work / 'sdk.tar') as t:
    for m in t.getmembers():
        p = PurePosixPath(m.name)
        if p.is_absolute() or '..' in p.parts or not (m.isfile() or m.isdir()):
            raise ValueError('unsafe sdk.tar entry ' + m.name)
    t.extractall(work, filter='data')

# 1. Build.
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
deps = prior / 'build/vcpkg_installed/x64-linux'
bin_dir = work / 'bin'
bin_dir.mkdir()
cores = {}
bench_source = None
for name, full in (('new', True), ('old', False)):
    note('build ' + name)
    source = unzip(f'source-{name}.zip')
    release = work / ('release-' + name)
    run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
         '-DSEEDARC_BUILD_RESEARCH_TOOLS=' + ('ON' if full else 'OFF'), '-DBUILD_TESTING=' + ('ON' if full else 'OFF'),
         '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(deps)],
        name + '-configure')
    run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)]
        + ([] if full else ['--target', 'seedarc_cli']), name + '-build')
    if 'warning:' in (results / (name + '-build.log')).read_text(errors='replace'):
        raise ValueError('the build has warnings; see ' + name + '-build.log')
    if full:
        note('ctest')
        run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-R', SHORT_TESTS],
            name + '-ctest')
        bench_source = work / 'lzma2_bench.cpp'
        shutil.copyfile(source / 'research/experiments/20261212-lzma2-mt-india-main-001/lzma2_bench.cpp', bench_source)
    cores[name] = bin_dir / ('seedarc-' + name)
    shutil.copy2(release / 'cli/seedarc', cores[name])
    remove_owned(release)
    remove_owned(source)

note('build bench')
benchdir = work / 'bench'
benchdir.mkdir()
sdk, dec = work / 'sdk-enc', work / 'sdk-dec'
cflags = ['-O3', '-DNDEBUG', '-D_REENTRANT', '-D_FILE_OFFSET_BITS=64', '-D_LARGEFILE_SOURCE', '-fno-strict-aliasing',
          '-I' + str(dec), '-I' + str(sdk)]
log = []
objs = []
for f in ['7zStream', 'Alloc', 'CpuArch', 'LzFind', 'LzFindMt', 'LzFindOpt', 'Lzma2Enc', 'LzmaEnc', 'MtCoder', 'MtDec',
          'Threads']:
    o = benchdir / f'{f}.o'
    log.append(subprocess.run([str(gcc), *cflags, '-c', str(sdk / f'{f}.c'), '-o', str(o)], env=env,
                              capture_output=True, text=True, check=True).stderr)
    objs.append(str(o))
for f in ['LzmaDec', 'Lzma2Dec', 'Lzma2DecMt']:
    o = benchdir / f'{f}.o'
    log.append(subprocess.run([str(gcc), *cflags, '-c', str(dec / f'{f}.c'), '-o', str(o)], env=env,
                              capture_output=True, text=True, check=True).stderr)
    objs.append(str(o))
bench = benchdir / 'lzma2_bench'
log.append(subprocess.run([str(gxx), '-O3', '-DNDEBUG', '-std=c++23', '-Wall', '-Wextra', '-I' + str(dec),
                           '-I' + str(sdk), '-I' + str(deps / 'include'), str(bench_source), *objs,
                           str(deps / 'lib/liblzma.a'), '-lpthread', '-o', str(bench)],
                          env=env, capture_output=True, text=True, check=True).stderr)
(results / 'bench-build.log').write_text('\n'.join(log))
if 'warning' in '\n'.join(log):
    raise ValueError('the bench build has warnings; see bench-build.log')
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
          core_sha256={k: sha(v) for k, v in cores.items()},
          source_zip_sha256={k: sha(work / f'source-{k}.zip') for k in cores}, bench_sha256=sha(bench),
          tiers=TIERS, reps=REPS, blocks=BLOCKS))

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


# 3. Encoder-release fix: old against new, in a fresh interpreter.
note('measure memory')
run([sys.executable, '-I', '-B', work / 'enc_run.py', '--bin', f'old={cores["old"]}', '--bin', f'new={cores["new"]}',
     '--work', work / 'out', '--out', results / 'raw.jsonl', '--reps', str(REPS),
     '--progress', results / 'run-progress.json',
     '--tree', f'cargo={pool("cargo")}:{TIERS}', '--tree', f'rustup={pool("rustup")}:{TIERS}'],
    'run', timeout=5 * 3600)
remove_owned(work / 'out')

# 4. Block split inputs.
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
hard_files = sorted((p for p in hard.rglob('*') if p.is_file()), key=lambda p: p.relative_to(hard).as_posix().encode())
hashes = [(p.relative_to(hard).as_posix(), p.stat().st_size, sha(p)) for p in hard_files]
emit(dict(kind='hard-pool', files=len(hashes), bytes=sum(h[1] for h in hashes),
          sha256_of_list=hashlib.sha256(json.dumps(hashes).encode()).hexdigest()))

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
remove_owned(target)
inputs_ = {'mid': work / 'mid.blob', 'big': work / 'big.blob'}
with open(inputs_['mid'], 'wb') as out:
    for name in ('cargo', 'rustup'):
        with open(blobs[name], 'rb') as f:
            shutil.copyfileobj(f, out, MiB)
shutil.copyfile(inputs_['mid'], inputs_['big'])
with open(inputs_['big'], 'ab') as out:
    for p in hard_files:
        with open(p, 'rb') as f:
            shutil.copyfileobj(f, out, MiB)
for b in blobs.values():
    remove_owned(b)
remove_owned(hard)
for name, path in inputs_.items():
    emit(dict(kind='input', input=name, bytes=path.stat().st_size, sha256=sha(path)))

stream = work / 'stream.lz2'
for name, dict_mib, block, threads in BLOCKS:
    note(f'encode {name} d{dict_mib} b{block} t{threads}')
    r = timed([bench, 'encode', inputs_[name], stream, '--dict-mib', dict_mib, '--block-mib', block, '--threads', threads])
    row = dict(kind='encode', input=name, dict_mib=dict_mib, block_mib=block, threads=threads,
               stream_sha256=sha(stream) if stream.exists() else None, **r)
    emit(row)
    if r['exit']:
        raise RuntimeError('encode failed')
    note(f'decode {name} d{dict_mib} b{block}')
    r = timed([bench, 'decode', stream, inputs_[name], '--impl', 'liblzma'])
    emit(dict(kind='decode', input=name, dict_mib=dict_mib, block_mib=block, threads=threads, **r))
    if r['exit']:
        raise RuntimeError('decode failed')
    remove_owned(stream)
for p in inputs_.values():
    remove_owned(p)
emit(dict(kind='end', elapsed_s=round(time.monotonic() - started, 1)))
note('done')
