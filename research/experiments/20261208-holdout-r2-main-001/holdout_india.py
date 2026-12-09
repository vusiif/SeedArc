# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r2 India task (20261208-holdout-r2-main-001): the one-time evaluation, one or more pools.

1. Fixed-toolchain Release build of source.zip (as T4: task 20261123T123105Z-d5596074's toolchain
   and vcpkg tree), 0 warnings required, short CTest; zstd 1.5.7 built from that tree's sources.
2. Data: ~/seedarc-data/holdout-r2/ (uploaded separately), read only. Its index.json must equal the
   input copy; the manifest and the tar of every pool this task runs are SHA-checked.
3. The rule picks of cases.json are checked on this machine.
4. Pool by pool, in the order of pools.json: unpack into work, check every file against the manifest,
   run holdout_run.py, delete the pool. raw.jsonl goes to the results. Pools in FROM_DATA are not
   unpacked into work: they are read from DATA/unpacked/<pool>, unpacked there by hand from the same tar
   after the upload (user 2026-12-09: the 7.2 GiB large-file pool, its archive and its extracted copy
   do not fit the 20 GiB task disk cap together). The task only reads that directory; it is checked
   against the manifest like an unpacked pool and is left in place. DATA/unpacked must hold only
   that one pool, so a task runs at most one FROM_DATA pool.

A copy of the r1 task (left unchanged) with these changes: the data directory; the pools come from
pools.json, so the 17 GB set can run as several tasks under the task time limit (the verdicts read the
merged raw.jsonl); no external references (user 2026-12-08), so no 7zz and zstd is built only to unpack.

Inputs in TASK_WORK: source.zip, holdout_india.py, holdout_run.py, cases.json, index.json, pools.json,
task.sh.
"""
import hashlib
import json
import os
import platform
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
data_dir = Path.home() / 'seedarc-data' / 'holdout-r2'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
LONG_TESTS = r'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
ALL_POOLS = ['text', 'binary', 'media', 'redundant', 'large-file', 'large-unpacked', 'large-folder']
POOLS = json.loads((work / 'pools.json').read_text(encoding='utf-8'))
if not POOLS or len(set(POOLS)) != len(POOLS) or not set(POOLS) <= set(ALL_POOLS):
    raise ValueError('pools.json must list distinct holdout-r2 pools')
FROM_DATA = {'large-file'}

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


inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file():
        shutil.copyfile(p, inputs / p.name)
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')

# Data check before any work.
note(phase='data check')
if sha(data_dir / 'index.json') != sha(work / 'index.json'):
    raise ValueError('server index.json differs from the input copy')
index = json.loads((work / 'index.json').read_text(encoding='utf-8'))
if sha(data_dir / 'manifest.tsv') != index['manifest_sha256']:
    raise ValueError('manifest changed')
for pool in POOLS:
    if sha(data_dir / index['pools'][pool]['tar']) != index['pools'][pool]['tar_sha256']:
        raise ValueError('tar changed: ' + pool)
manifest = {}
for line in (data_dir / 'manifest.tsv').read_text(encoding='utf-8').splitlines():
    tree, size, digest = line.split('\t')
    manifest[tree] = (int(size), digest)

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
shutil.copy2(release / 'cli/seedarc', core)
remove_owned(release, work)
remove_owned(source, work)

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

out = subprocess.run([str(zstd), '--version'], capture_output=True, text=True, env=env).stdout
versions = dict(zstd=out.strip().splitlines()[0] if out.strip() else None)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    core_sha256=sha(core), source_zip_sha256=sha(work / 'source.zip'), tools=versions, pools=POOLS,
    data_index_sha256=sha(work / 'index.json')))

# 3. The rules are pure functions of the tier and the constraints: here they must pick what cases.json says.
note(phase='picks')
cases = json.loads((work / 'cases.json').read_text(encoding='utf-8'))
one = work / 'one'
one.mkdir()
(one / 'a.txt').write_text('holdout plan\n')
picks = []
for n, case in enumerate(cases['cases']):
    out = subprocess.run([str(core), 'compress', str(one), '-o', str(work / f'pick{n}.sarc'), '--tier',
                          case['tier'], *case['args']], capture_output=True, text=True, env=env, check=True)
    got = next(l.split()[1] for l in out.stdout.splitlines() if l.startswith('recipe: '))
    picks.append(dict(case=case['case'], plan=case['rule'], linux=got))
    (work / f'pick{n}.sarc').unlink()
remove_owned(one, work)
write_json(results / 'picks.json', picks)
if any(p['plan'] != p['linux'] for p in picks):
    raise ValueError('the rules pick differently here; see picks.json')

# 4. Pool by pool.
for pool in POOLS:
    if pool in FROM_DATA:
        target = data_dir / 'unpacked'  # read only; holds only this pool's directory
    else:
        note(phase='unpack ' + pool)
        target = work / 'data'
        target.mkdir()
        with subprocess.Popen([str(zstd), '-dc', str(data_dir / index['pools'][pool]['tar'])],
                              stdout=subprocess.PIPE, env=env) as dec:
            proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--no-same-permissions'],
                                  stdin=dec.stdout, env=env)
            dec.stdout.close()
        if proc.returncode or dec.returncode:
            raise RuntimeError('unpack failed for ' + pool)
    note(phase='check ' + pool)
    want = {k: v for k, v in manifest.items() if k.startswith(pool + '/')}
    got = [p for p in target.rglob('*') if p.is_file() or p.is_symlink()]
    if len(got) != len(want) or [d.name for d in target.iterdir()] != [pool]:
        raise ValueError(f'{pool}: {len(got)} files, manifest {len(want)}')
    for p in got:
        rel = p.relative_to(target).as_posix()
        if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
            raise ValueError('unpacked file differs in ' + pool)
    note(phase='measure ' + pool)
    run([sys.executable, '-I', '-B', work / 'holdout_run.py', '--seedarc', core, '--cases', work / 'cases.json',
         '--manifest', data_dir / 'manifest.tsv', '--work', work / 'out', '--out', results / 'raw.jsonl',
         f'{pool}={target / pool}'],
        'measure-' + pool, timeout=20 * 3600)
    if pool not in FROM_DATA:
        remove_owned(target, work)
    remove_owned(work / 'out', work)
note(phase='done')
