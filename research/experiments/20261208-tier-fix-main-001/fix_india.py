# SPDX-License-Identifier: GPL-3.0-or-later
"""tier-fix-r1 India task (20261208-tier-fix-main-001): H3 faster-tier candidates, H5 pack memory.

1. Fixed-toolchain Release build from source.zip (task 20261123T123105Z-d5596074's toolchain and
   vcpkg tree, never cleaned), 0 warnings, short CTest. Keeps the CLI and the research tool.
2. H3 data: the dup-local-dev-r1 trees all and rustup (server copy, SHA-checked file by file) and
   `hard`, made here: 384 MiB of random.Random(20261208).randbytes in 4 MiB files plus the `all`
   tree as a name-sorted tar compressed by zstd 1.5.7 -3, cut into 4 MiB files.
3. H3: t4_run.py over plan.json on all, rustup, hard; the whole set twice (raw-h3-1/2.jsonl).
4. H5: gen_mixed.py big.bin 2150 7 and its first 600 MiB, then each case of MEM_CASES once; peak
   RSS from wait4, the recipe the CLI printed and the research tool's estimate (mem-india.jsonl).

Inputs in TASK_WORK: source.zip, fix_india.py, t4_run.py, plan.json, gen_mixed.py, task.sh.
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
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain task, never clean it
data_dir = Path.home() / 'seedarc-data' / 'dev040'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
LONG_TESTS = r'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
MiB = 1 << 20
# (label, tree, args): `large` is the 2150 MiB file, `small` its first 600 MiB. The --jobs 1 cases
# give one worker's peak against the per-worker estimate; the others are what users run.
MEM_CASES = [
    ('m4g-smallest', 'large', ['--tier', 'smallest', '--max-pack-memory', str(4 << 30)]),
    ('m2g-smallest', 'large', ['--tier', 'smallest', '--max-pack-memory', str(2 << 30)]),
    ('m1g-smaller', 'large', ['--tier', 'smaller', '--max-pack-memory', str(1 << 30)]),
    ('smallest', 'large', ['--tier', 'smallest']),
    ('9e-whole-j1', 'large', ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup', '--jobs', '1']),
    ('9e-d256-whole-j1', 'large', ['--recipe', 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup', '--jobs', '1']),
    ('9e-d128-256-j1', 'small', ['--recipe', 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup', '--jobs', '1']),
    ('9e-256-j1', 'small', ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-256MiB/dedup', '--jobs', '1']),
    ('9e-64-j1', 'small', ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup', '--jobs', '1']),
    ('9e-32-j1', 'small', ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup', '--jobs', '1']),
    ('z17-32-j1', 'small', ['--recipe', 'solid/zstd-17/g1-r0/frame-32MiB/dedup', '--jobs', '1']),
    ('z19-128-j1', 'small', ['--recipe', 'solid/zstd-19/g1-r0/frame-128MiB/dedup', '--jobs', '1']),
]

env = os.environ.copy()
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'), LC_ALL='C.UTF-8')
progress = dict(phase='start')


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def write_json(path, value):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(value, indent=1, sort_keys=True) + '\n')
    tmp.replace(path)


def note(**kw):
    progress.update(kw, elapsed_s=round(time.monotonic() - started, 1))
    write_json(results / 'progress.json', progress)


def remove_owned(path, root):
    path = Path(path).resolve()
    if path == root or root not in path.parents:
        raise ValueError('refusing to remove ' + str(path))
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def run(argv, label, timeout=3600, cwd=None):
    print(json.dumps(dict(step=label, argv=list(map(str, argv)))), flush=True)
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout, cwd=cwd)
    if proc.returncode:
        raise RuntimeError(label + ' failed; preserve evidence')


def timed(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen(list(map(str, argv)), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.monotonic() - t0
    out = proc.stdout.read().decode(errors='replace')
    return dict(wall_s=round(wall, 3), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status), output=out[-3000:])


inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and p.name != 'source.zip':
        shutil.copyfile(p, inputs / p.name)
(inputs / 'source.zip.sha256').write_text(sha(work / 'source.zip') + '\n')
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('uploaded data changed')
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
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next((p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
            if p.exists()), None)
if gcc is None:
    raise FileNotFoundError('no gcc-14 in the fixed toolchain')
release = work / 'release'
run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_PREFIX_PATH=' + str(prior / 'build/vcpkg_installed/x64-linux'),
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON'], 'release-configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'release-build')
if 'warning:' in (results / 'release-build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see release-build.log')
note(phase='ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-E', LONG_TESTS], 'release-ctest')
shutil.copyfile(release / 'CMakeCache.txt', results / 'release-cache.txt')
bin_dir = work / 'bin'
bin_dir.mkdir()
core = bin_dir / 'seedarc'
tool = bin_dir / 'seedarc_append4_study'
shutil.copy2(release / 'cli/seedarc', core)
shutil.copy2(release / 'research/tools/seedarc_append4_study', tool)
remove_owned(release, work)
remove_owned(source, work)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    core_sha256=sha(core), source_zip_sha256=sha(work / 'source.zip')))

# 2. Data.
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
prefix = 'dup-local-dev-r1'
note(phase='unpack')
target = work / 'data'
target.mkdir()
zsrc = next((prior / 'vcpkg/buildtrees/zstd/src').glob('v1.5.7-*'))
zbuild = work / 'zstd-build'
run(['cmake', '-S', zsrc / 'build/cmake', '-B', zbuild, '-G', 'Ninja', '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_BUILD_TYPE=Release', '-DZSTD_BUILD_PROGRAMS=ON',
     '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON', '-DZSTD_BUILD_TESTS=OFF', '-DZSTD_PROGRAMS_LINK_SHARED=OFF',
     '-DZSTD_ZLIB_SUPPORT=OFF', '-DZSTD_LZMA_SUPPORT=OFF', '-DZSTD_LZ4_SUPPORT=OFF'], 'zstd-configure')
run(['cmake', '--build', zbuild, '--target', 'zstd', '--parallel', str(os.cpu_count() or 4)], 'zstd-build')
zstd = bin_dir / 'zstd'
shutil.copy2(next(p for p in zbuild.rglob('zstd') if p.is_file() and os.access(p, os.X_OK)), zstd)
remove_owned(zbuild, work)
with subprocess.Popen([str(zstd), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE, env=env) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix],
                          stdin=dec.stdout, env=env)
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
packed = hard / 'packed'
packed.mkdir()
with subprocess.Popen(['tar', '-c', '--sort=name', '--mtime=@0', '--owner=0', '--group=0', '--numeric-owner',
                       '-C', str(target), prefix], stdout=subprocess.PIPE, env=env) as t, \
        subprocess.Popen([str(zstd), '-3', '-c'], stdin=t.stdout, stdout=subprocess.PIPE, env=env) as z:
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

# 3. H3.
trees = dict(all=tree, rustup=pool('rustup'), hard=hard)
for rep in (1, 2):
    note(phase=f'h3 rep {rep}')
    run([sys.executable, '-I', '-B', work / 't4_run.py', '--seedarc', core, '--plan', work / 'plan.json',
         '--work', work / 'out', '--out', results / f'raw-h3-{rep}.jsonl', *[f'{k}={v}' for k, v in trees.items()]],
        f'h3-{rep}', timeout=6 * 3600)
for p in (target, hard, work / 'out'):
    remove_owned(p, work)

# 4. H5.
note(phase='h5 data')
big = work / 'large'
big.mkdir()
run([sys.executable, '-I', '-B', work / 'gen_mixed.py', big / 'big.bin', '2150', '7'], 'gen-mixed')
(results / 'big.bin.sha256').write_text(sha(big / 'big.bin') + '\n')
small = work / 'small'
small.mkdir()
with open(big / 'big.bin', 'rb') as src, open(small / 'part.bin', 'wb') as dst:
    dst.write(src.read(600 * MiB))
mem_trees = dict(large=big, small=small)
archive = work / 'mem.sarc'
with (results / 'mem-india.jsonl').open('a') as log:
    for label, tree_name, args in MEM_CASES:
        note(phase='h5 ' + label)
        if archive.exists():
            archive.unlink()
        res = timed([core, 'compress', mem_trees[tree_name], '-o', archive, *args])
        recipe = next((l.split()[1] for l in res['output'].splitlines() if l.startswith('recipe: ')), None)
        if recipe is None and res['exit'] == 0:
            d = json.loads(subprocess.run([str(core), 'describe', str(archive)], capture_output=True, text=True,
                                          env=env, check=True).stdout)
            recipe = d['recipe']
        est = None
        if recipe:
            e = subprocess.run([str(tool), 'recipe-estimate', recipe], capture_output=True, text=True, env=env)
            est = json.loads(e.stdout)['pack_memory'] if e.returncode == 0 else None
        res['output'] = res['output'].replace(str(work), '<work>')
        row = dict(case=label, tree=tree_name, args=args, recipe=recipe, estimate=est, **res)
        if res['exit'] == 0:
            row['archive_bytes'] = archive.stat().st_size
            archive.unlink()
        log.write(json.dumps(row, sort_keys=True) + '\n')
        log.flush()
remove_owned(big, work)
remove_owned(small, work)
note(phase='done')
