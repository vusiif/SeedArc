# SPDX-License-Identifier: GPL-3.0-or-later
"""sevenzip-levels-r1 server task (research/ideas/sevenzip-levels-r1.md), India or us2.
India round of 2026-12-12: as 20261208-sevenzip-levels-main-001, but run.py gets --decode-jobs auto.

    sz_task.py india|us2      (run by task.sh with TASK_WORK / TASK_RESULTS set)

1. Release build of source.zip, 0 warnings, short CTest (as tier-fix-r1). India: the fixed
   toolchain of task 20261123T123105Z-d5596074 (never cleaned). us2: g++-14 and ~/seedarc-env.
2. Data: ~/seedarc-data/dev040/dev-trees.tar.zst (SHA-checked, then file by file against its
   manifest): the dup-local-dev-r1 tree `all` and its pools `cargo`, `rustup`; `hard` generated
   exactly as tier-fix-r1 (random.Random(20261208) 96 x 4 MiB, plus `all` as a name-sorted tar,
   zstd -3, cut into 4 MiB files); its list hash is recorded and compared across machines.
3. run.py with the uploaded 7zz (SHA-checked) on all, cargo, rustup, hard; groups A (3 reps), B, C.

Inputs in TASK_WORK: source.zip, 7zz, sz_task.py, run.py, task.sh.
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
import time
import zipfile

HOST = sys.argv[1]
if HOST not in ('india', 'us2'):
    raise SystemExit('usage: sz_task.py india|us2')
work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
data_dir = Path.home() / 'seedarc-data' / 'dev040'
SEVENZIP_SHA = 'f94066e93f9a807547a3bff1021b3ec79d5ea4f57dfead018e9698182ad283b5'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
LONG_TESTS = r'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
MiB = 1 << 20
prefix = 'dup-local-dev-r1'

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
if HOST == 'india':
    prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean
    env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
               LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def write_json(path, value):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(value, indent=1, sort_keys=True) + '\n')
    tmp.replace(path)


def note(**kw):
    write_json(results / 'progress.json', dict(kw, elapsed_s=round(time.monotonic() - started, 1)))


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


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and p.name not in ('source.zip', '7zz'):
        shutil.copyfile(p, inputs / p.name)
if sha(work / '7zz') != SEVENZIP_SHA:
    raise ValueError('7zz differs from the 26.06 binary of holdout-r1')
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

# 1. Build.
note(phase='build')
release = work / 'release'
common = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON']
if HOST == 'india':
    if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
        raise ValueError('fixed dependency status changed')
    gxx = prior / 'toolchain/usr/bin/g++-14'
    gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
               if p.exists())
    deps = prior / 'build/vcpkg_installed/x64-linux'
else:
    gxx, gcc = Path(shutil.which('g++-14')), Path(shutil.which('gcc-14'))
    deps = Path('/home/sc/seedarc-env/installed/x64-linux')
run(['cmake', '-S', source, '-B', release, *common, '-DCMAKE_CXX_COMPILER=' + str(gxx),
     '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(deps)], 'release-configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'release-build')
if 'warning:' in (results / 'release-build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see release-build.log')
note(phase='ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-E', LONG_TESTS], 'release-ctest')
bin_dir = work / 'bin'
bin_dir.mkdir()
core = bin_dir / 'seedarc'
shutil.copy2(release / 'cli/seedarc', core)

# zstd 1.5.7 for unpacking and for the hard pool: a system zstd if there is one, else build it from
# the vcpkg source tree next to the dependencies.
zstd = shutil.which('zstd')
zstd_note = 'system'
if zstd is None:
    roots = [prior / 'vcpkg/buildtrees/zstd/src'] if HOST == 'india' else \
        [Path('/home/sc/seedarc-env/buildtrees/zstd/src'), Path('/home/sc/seedarc-env/vcpkg/buildtrees/zstd/src')]
    zsrc = next((s for r in roots if r.is_dir() for s in r.glob('v1.5.7-*')), None)
    if zsrc is None:
        raise FileNotFoundError('no zstd program and no zstd 1.5.7 source tree')
    zbuild = work / 'zstd-build'
    run(['cmake', '-S', zsrc / 'build/cmake', '-B', zbuild, '-G', 'Ninja', '-DCMAKE_C_COMPILER=' + str(gcc),
         '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_BUILD_TYPE=Release', '-DZSTD_BUILD_PROGRAMS=ON',
         '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON', '-DZSTD_BUILD_TESTS=OFF',
         '-DZSTD_PROGRAMS_LINK_SHARED=OFF', '-DZSTD_ZLIB_SUPPORT=OFF', '-DZSTD_LZMA_SUPPORT=OFF',
         '-DZSTD_LZ4_SUPPORT=OFF'], 'zstd-configure')
    run(['cmake', '--build', zbuild, '--target', 'zstd', '--parallel', str(os.cpu_count() or 4)], 'zstd-build')
    zstd = str(bin_dir / 'zstd')
    shutil.copy2(next(p for p in zbuild.rglob('zstd') if p.is_file() and os.access(p, os.X_OK)), zstd)
    remove_owned(zbuild)
    zstd_note = 'built from ' + zsrc.name
zstd_version = subprocess.run([zstd, '--version'], capture_output=True, text=True, env=env).stdout.strip()
remove_owned(release)
remove_owned(source)
write_json(results / 'environment.json', dict(
    host=HOST, platform=platform.platform(), python=sys.version, cpu_count=os.cpu_count(),
    affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
    core_sha256=sha(core), source_zip_sha256=sha(work / 'source.zip'), zstd=zstd_note, zstd_version=zstd_version))

# 2. Data.
note(phase='unpack')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen([zstd, '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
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
tree = target / prefix


def pool(name):
    for base in (tree / 'files', tree):
        if (base / name).is_dir():
            return base / name
    raise FileNotFoundError(name)


note(phase='hard pool')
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
write_json(results / 'hard-pool.json', dict(files=len(hashes), bytes=sum(h[1] for h in hashes),
                                            sha256_of_list=hashlib.sha256(json.dumps(hashes).encode()).hexdigest()))

# 3. Measure. A fresh interpreter, so this one's peak RSS (the random pool) is not inherited.
note(phase='measure')
trees = dict(all=tree, cargo=pool('cargo'), rustup=pool('rustup'), hard=hard)
run([sys.executable, '-I', '-B', work / 'run.py', '--seedarc', core, '--sevenzip', work / '7zz',
     '--work', work / 'out', '--out', results / 'raw.jsonl', '--reps', '3', '--groups', 'A,B,C', '--decode-jobs', 'auto',
     '--progress', results / 'run-progress.json', *[f'{k}={v}' for k, v in trees.items()]],
    'run', timeout=9 * 3600)
for p in (target, hard, work / 'out'):
    remove_owned(p)
note(phase='done')
