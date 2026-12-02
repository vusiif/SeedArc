# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-068 India task: T1 and T2 of preference-search-r1 (the "faster" tier recipe, and whether a
bigger frame always gives a smaller archive).

The rules, cells and pass criteria are fixed in tier_t1t2.py; this script only builds the tool and
supplies the data, exactly as the E1 task (e1_task.py, DEV-065) did:

1. Fixed-toolchain Release build (task 20261123T123105Z-d5596074's toolchain) from source.zip,
   full CTest, writer cross-check against the MSVC hashes at the same commit.
2. zstd 1.5.7 from the same vcpkg sources, only to unpack the data.
3. Data: the DEV-040 "all" tree (dup-local-dev-r1) from the server copy, read only, SHA-checked
   file by file. Nothing uploaded but the source and scripts.
4. tier_t1t2.py run, then analyse. One archive on disk at a time (2 GiB task budget).

Inputs in TASK_WORK: source.zip, cross-reference.json, bounded_expand_dev.py, tier_t1t2.py,
tier_t1t2_task.py.
"""
import json
import os
import platform
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import time
import zipfile

from bounded_expand_dev import remove_owned, sha, write_json

if sys.argv[1:]:
    raise SystemExit('usage: tier_t1t2_task.py')
work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain task, never clean it
data_dir = Path.home() / 'seedarc-data' / 'dev040'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'

env = os.environ.copy()
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'), LC_ALL='C.UTF-8')
os.environ.update(LD_LIBRARY_PATH=env['LD_LIBRARY_PATH'], LC_ALL=env['LC_ALL'], PATH=env['PATH'])
progress = dict(phase='start')


def note(**kw):
    progress.update(kw, elapsed_s=round(time.monotonic() - started, 1))
    write_json(results / 'progress.json', progress)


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

# 1. SeedArc.
note(phase='build seedarc')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next((p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
            if p.exists()), None)
if gcc is None:
    raise FileNotFoundError('no gcc-14 in the fixed toolchain')
bin_dir = work / 'bin'
tool = bin_dir / 'seedarc_append4_study'
release = work / 'release'
run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_PREFIX_PATH=' + str(prior / 'build/vcpkg_installed/x64-linux'),
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON'], 'release-configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'release-build')
if 'warning:' in (results / 'release-build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see release-build.log')
note(phase='ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1'], 'release-ctest', timeout=3 * 3600)
shutil.copyfile(release / 'CMakeCache.txt', results / 'release-cache.txt')
bin_dir.mkdir()
shutil.copy2(release / 'research/tools/seedarc_append4_study', tool)
run(['cmake', '-DTOOL=' + str(tool), '-DWORK=' + str(work / 'bounded-cross'),
     '-DREPORT=' + str(results / 'linux-cross-hashes.json'), '-P',
     source / 'research/tools/check_bounded_solid.cmake'], 'bounded-cross')
if json.loads((results / 'linux-cross-hashes.json').read_text()) != json.loads((work / 'cross-reference.json').read_text()):
    raise ValueError('writer output differs from MSVC at the same commit')
remove_owned(work / 'bounded-cross', work)
remove_owned(release, work)  # disk budget: only the copied tool is needed from here on

# 2. zstd, to unpack the data.
note(phase='build zstd')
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
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    tool_sha256=sha(tool), zstd_sha256=sha(zstd), zstd_source=zsrc.name,
    source_zip_sha256=sha(work / 'source.zip')))

# 3. Data.
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
prefix = 'dup-local-dev-r1'
note(phase='unpack ' + prefix)
target = work / 'data'
target.mkdir()
with subprocess.Popen([str(zstd), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix],
                          stdin=dec.stdout, env=env)
    dec.stdout.close()
if proc.returncode or dec.returncode:
    raise RuntimeError('unpack failed for ' + prefix)
want = {k: v for k, v in manifest.items() if k.startswith(prefix + '/')}
got = [p for p in (target / prefix).rglob('*') if p.is_file()]
if len(got) != len(want):
    raise ValueError(f'{prefix}: {len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)
tree = target / prefix
if not (tree / 'cargo').is_dir() or not (tree / 'rustup').is_dir():
    raise ValueError('expected cargo/ and rustup/ under ' + prefix)

# 4. T1 and T2.
note(phase='t1t2 run')
run([sys.executable, '-I', '-B', work / 'tier_t1t2.py', 'run', tool, tree, work / 'tier', results / 'raw.jsonl'],
    'tier-run', timeout=8 * 3600)
remove_owned(work / 'tier', work)
note(phase='t1t2 analyse')
run([sys.executable, '-I', '-B', work / 'tier_t1t2.py', 'analyse', results / 'raw.jsonl',
     results / 'summary.json'], 'tier-analyse')
remove_owned(tree, target)
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')