# SPDX-License-Identifier: GPL-3.0-or-later
"""REV-002 4.1 server task on India (research/experiments/20261212-rev002-servers-main-001), made
from the DES-003 P5 task p5_task.py: same toolchain, data checks and synthetic trees.

    enc_task.py           (run by task.sh with TASK_WORK / TASK_RESULTS set)

1. Release builds with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned):
   source-new.zip (main 0739678, with the REV-002 4.1 changes) in full, 0 warnings, short CTest;
   source-old.zip (main 81513d2, just before them) only the CLI, 0 warnings.
2. Data: ~/seedarc-data/dev040/dev-trees.tar.zst (SHA-checked, then file by file against its
   manifest): the dup-local-dev-r1 pools `cargo` and `rustup`. Synthetic trees many-10000 and
   many-100000 generated here with P5's rule: random.Random(20261210), text files of 200-2000
   bytes, three directory levels of at most 32 each.
3. enc_run.py, 5 repetitions, old and new alternating: cargo and rustup with the five tiers,
   many-10000 and many-100000 with fastest and medium.

Inputs in TASK_WORK: source-new.zip, source-old.zip, enc_task.py, enc_run.py.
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

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
data_dir = Path.home() / 'seedarc-data' / 'dev040'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
LONG_TESTS = r'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
MANY = (10000, 100000)
MiB = 1 << 20
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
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


def make_many(root, n):
    """Plan §4: deterministic text files, three directory levels of at most 32 each."""
    rng = random.Random(20261210)
    words = ['seed', 'arc', 'frame', 'index', 'recipe', 'tier', 'list', 'preview', 'extract', 'verify',
             'zstd', 'lzma', 'block', 'path', 'time', 'size', 'alpha', 'beta', 'gamma', 'delta']
    for i in range(n):
        d = root / f'd{rng.randrange(32):02d}' / f'e{rng.randrange(32):02d}' / f'f{rng.randrange(32):02d}'
        d.mkdir(parents=True, exist_ok=True)
        size = rng.randint(200, 2000)
        text = []
        length = 0
        while length < size:
            w = rng.choice(words)
            text.append(w)
            length += len(w) + 1
        body = (' '.join(text))[:size - 1] + '\n'
        (d / f'n{i:06d}.txt').write_text(body, encoding='ascii')


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')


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
for name, full in (('new', True), ('old', False)):
    note(phase='build ' + name)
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
        note(phase='ctest')
        run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-E', LONG_TESTS],
            name + '-ctest')
    cores[name] = bin_dir / ('seedarc-' + name)
    shutil.copy2(release / 'cli/seedarc', cores[name])
    remove_owned(release)
    remove_owned(source)
core = cores['new']

# zstd for unpacking: the system one, else built from the vcpkg source tree (as sevenzip-levels-r1).
zstd = shutil.which('zstd')
zstd_note = 'system'
if zstd is None:
    zsrc = next((s for s in (prior / 'vcpkg/buildtrees/zstd/src').glob('v1.5.7-*')), None)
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
write_json(results / 'environment.json', dict(
    host='india', platform=platform.platform(), python=sys.version, cpu_count=os.cpu_count(),
    affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
    core_sha256={k: sha(v) for k, v in cores.items()},
    source_zip_sha256={k: sha(work / f'source-{k}.zip') for k in cores}, zstd=zstd_note))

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


note(phase='many')
many = {}
for n in MANY:
    root = work / 'many' / f'many-{n}'
    make_many(root, n)
    many[f'many-{n}'] = root

# 3. Measure in a fresh interpreter.
note(phase='measure')
tiers = 'fastest,faster,medium,smaller,smallest'
run([sys.executable, '-I', '-B', work / 'enc_run.py', '--bin', f'old={cores["old"]}', '--bin', f'new={cores["new"]}',
     '--work', work / 'out', '--out', results / 'raw.jsonl', '--reps', '5',
     '--progress', results / 'run-progress.json',
     '--tree', f'cargo={pool("cargo")}:{tiers}', '--tree', f'rustup={pool("rustup")}:{tiers}',
     *[x for k, v in many.items() for x in ('--tree', f'{k}={v}:fastest,medium')]],
    'run', timeout=6 * 3600)
for p in (target, work / 'many', work / 'out'):
    remove_owned(p)
note(phase='done')
