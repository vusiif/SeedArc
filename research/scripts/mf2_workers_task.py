# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-060 India task: frame workers for the LZMA SDK mf2 encoder, and -fno-strict-aliasing.

Two questions from DEV-057 / DEV-054, measured in one exclusive task on India (4 vCPU):

  1. `--jobs auto` assumes one CPU per frame worker, but an SDK mf2 worker runs its match finder
     in a second thread (about 1.4 CPUs per worker in DEV-057, where 3-4 auto workers on 4 vCPU
     gave only 1.09-1.45x). What do 1 / 2 / 3 / 4 explicit workers actually take on 4 vCPU?
     Recorded per run: wall clock, user + system CPU and max RSS (wait4).
  2. GCC builds the vendored SDK with -fno-strict-aliasing (ADR-0012 patch 2); that changed the
     machine code of five SDK files. Build A is the source as committed; build B is the same
     source with only that compile option removed from core/CMakeLists.txt. Same bytes required;
     what is the speed difference?

Rules (fixed before the run):
  * Data: the DEV-040 "all" tree (dup-local-dev-r1) of the server's DEV-040 copy, read only,
    SHA-checked file by file. Nothing uploaded but source.zip and this script's helpers.
  * Recipes: solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup and .../frame-64MiB/dedup (the framed
    speed-matrix cells with the SDK encoder).
  * Cells: recipe x jobs {1,2,3,4} x build {A,B}; two rounds. Within a cell pair A and B run
    back to back, A first in round 1 and B first in round 2. One run per cell per round.
  * Every archive's SHA256 must be equal across jobs, builds and rounds per recipe; the first
    archive of each recipe is read back with `verify` (liblzma decoder) against the tree.
  * Fixed toolchain of task 20261123T123105Z-d5596074 (GCC 14.2, vcpkg liblzma 5.8.4, zstd 1.5.7;
    zstd built only to unpack the data). Build A runs the full CTest and the writer cross-check
    against the MSVC hashes; build B builds only the research tool (zero warnings required).

Inputs in TASK_WORK: source.zip, cross-reference.json, bounded_expand_dev.py, mf2_workers_task.py.
"""
import json
import os
from pathlib import Path, PurePosixPath
import platform
import shutil
import subprocess
import sys
import time
import zipfile

from bounded_expand_dev import remove_owned, sha, write_json

if sys.argv[1:]:
    raise SystemExit('usage: mf2_workers_task.py')
work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path('/home/sc/long-tasks/20261123T123105Z-d5596074/work')
data_dir = Path('/home/sc/seedarc-data/dev040')
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
ALIAS_LINE = '        target_compile_options(seedarc_lzma_sdk_c PRIVATE -fno-strict-aliasing)\n'
RECIPES = ['solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup', 'solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup']
JOBS = [1, 2, 3, 4]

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


def safe_extract_zip(archive, target):
    with zipfile.ZipFile(archive) as z:
        for entry in z.infolist():
            p = PurePosixPath(entry.filename)
            if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
                raise ValueError('unsafe source entry')
            z.extract(entry, target)


inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file():
        shutil.copyfile(p, inputs / p.name)
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('uploaded data changed')

gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next((p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
            if p.exists()), None)
if gcc is None:
    raise FileNotFoundError('no gcc-14 in the fixed toolchain')
bin_dir = work / 'bin'
bin_dir.mkdir()


def build(name, alias_option):
    source = work / ('source-' + name)
    source.mkdir()
    safe_extract_zip(work / 'source.zip', source)
    cmake_lists = source / 'core/CMakeLists.txt'
    text = cmake_lists.read_text(encoding='utf-8')
    if text.count(ALIAS_LINE) != 1:
        raise ValueError('expected exactly one -fno-strict-aliasing line')
    if not alias_option:
        cmake_lists.write_text(text.replace(ALIAS_LINE, ''), encoding='utf-8')
    release = work / ('release-' + name)
    note(phase='build ' + name)
    run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
         '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
         '-DCMAKE_PREFIX_PATH=' + str(prior / 'build/vcpkg_installed/x64-linux'),
         '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=' + ('ON' if alias_option else 'OFF')],
        name + '-configure')
    target = [] if alias_option else ['--target', 'seedarc_append4_study']
    run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4), '--verbose', *target], name + '-build')
    log = (results / (name + '-build.log')).read_text(errors='replace')
    if 'warning:' in log:
        raise ValueError(name + ': the build has warnings')
    # Compile commands of the SDK's C files only (lzma_sdk.cpp also names the SDK in -I).
    sdk_lines = [l for l in log.splitlines() if '/third_party/lzma-sdk/C/' in l and ' -c ' in l
                 and l.rstrip().endswith('.c')]
    if not sdk_lines or any(('-fno-strict-aliasing' in l) != alias_option for l in sdk_lines):
        raise ValueError(name + ': SDK compile lines do not match the alias option')
    shutil.copyfile(release / 'CMakeCache.txt', results / (name + '-cache.txt'))
    tool = bin_dir / ('seedarc_append4_study-' + name)
    shutil.copy2(release / 'research/tools/seedarc_append4_study', tool)
    if alias_option:
        note(phase='ctest ' + name)
        run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1'], name + '-ctest',
            timeout=3 * 3600)
        if 'research.lzma_sdk ' not in (results / (name + '-ctest.log')).read_text(errors='replace'):
            raise ValueError('research.lzma_sdk did not run')
        run(['cmake', '-DTOOL=' + str(tool), '-DWORK=' + str(work / 'bounded-cross'),
             '-DREPORT=' + str(results / 'linux-cross-hashes.json'), '-P',
             source / 'research/tools/check_bounded_solid.cmake'], 'bounded-cross')
        if json.loads((results / 'linux-cross-hashes.json').read_text()) != json.loads(
                (work / 'cross-reference.json').read_text()):
            raise ValueError('writer output differs from MSVC at the same commit')
        remove_owned(work / 'bounded-cross', work)
    remove_owned(release, work)
    remove_owned(source, work)
    return tool


tools = dict(A=build('A', True), B=build('B', False))

# zstd, for unpacking only.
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
    cpu_info=Path('/proc/cpuinfo').read_text(), memory_info=Path('/proc/meminfo').read_text(),
    tool_sha256={k: sha(v) for k, v in tools.items()}, zstd_sha256=sha(zstd), zstd_source=zsrc.name,
    source_zip_sha256=sha(work / 'source.zip')))

# Data.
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
    raise RuntimeError('unpack failed')
want = {k: v for k, v in manifest.items() if k.startswith(prefix + '/')}
got = [p for p in (target / prefix).rglob('*') if p.is_file()]
if len(got) != len(want):
    raise ValueError(f'{len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)
tree = target / prefix

# Measurement.
rows = results / 'runs.jsonl'
digests = {}
for round_no in (1, 2):
    order = ['A', 'B'] if round_no == 1 else ['B', 'A']
    for recipe in RECIPES:
        for jobs in JOBS:
            for build_name in order:
                label = f'r{round_no} {recipe} j{jobs} {build_name}'
                note(phase='measure ' + label)
                arc = work / 'cell.sadx'
                argv = [str(tools[build_name]), '--jobs', str(jobs), 'recipe-pack', 'seed', recipe, str(tree), str(arc)]
                t0 = time.monotonic()
                with open(results / 'pack-last.log', 'wb') as err:
                    p = subprocess.Popen(argv, env=env, stdout=subprocess.PIPE, stderr=err)
                    out = p.stdout.read()
                    _, status, usage = os.wait4(p.pid, 0)
                wall = time.monotonic() - t0
                code = os.waitstatus_to_exitcode(status)
                p.returncode = code  # reaped by wait4 above
                p.stdout.close()
                if code:
                    raise RuntimeError(label + f': exit {code}')
                digest = sha(arc)
                row = dict(round=round_no, recipe=recipe, jobs=jobs, build=build_name, wall_s=round(wall, 3),
                           user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                           cpu_per_wall=round((usage.ru_utime + usage.ru_stime) / wall, 3),
                           max_rss_kib=usage.ru_maxrss, size=arc.stat().st_size, sha256=digest,
                           tool_report=out.decode(errors='replace').strip()[-2000:])
                with rows.open('a', encoding='utf-8') as f:
                    f.write(json.dumps(row) + '\n')
                if recipe not in digests:
                    digests[recipe] = digest
                    note(phase='verify ' + recipe)
                    run([tools[build_name], 'verify', arc, tree], 'verify-' + recipe.split('/')[3])
                elif digests[recipe] != digest:
                    raise ValueError(label + ': bytes differ from the first archive of this recipe')
                arc.unlink()
write_json(results / 'recipe-hashes.json', digests)
remove_owned(tree, target)
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')
