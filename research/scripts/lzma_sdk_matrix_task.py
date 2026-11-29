# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-057 India task: LZMA SDK encoder against liblzma on whole SeedArc archives (DEV-054 wrap-up).

Historical: kept as run (task 20261129T110130Z-396a0a17, source tree 7632c265). It needs that
tree: later sources vendor the SDK in third_party/lzma-sdk (ADR-0012), drop SEEDARC_LZMA_SDK_DIR
and the tool's --lzma2-encoder knob, and select the encoder with the recipe's "-sdk" field.

DEV-054 compared the two encoders on one 491 MB frame stand-in. Here the real recipes of the speed
matrix (speed_matrix.py, LZMA2 9e with dedup at 32 / 64 / 128 / 256 MiB frames and whole) write
complete archives with each encoder, on the DEV-040 trees, in the same task:

  liblzma                    the reference, as DEV-053
  sdk-mf2                    LZMA SDK, match finder in its own thread, every recipe
  sdk-mf2-block128MiB-x2     LZMA SDK block mode on the whole dict128 recipe only: LZMA2 restarts
                             every 128 MiB inside one frame, two blocks at once (does block mode
                             beat SeedArc's own 128 MiB frames with two workers?)

Order per tree: liblzma, sdk-mf2, block cell (one run per cell, as the speed matrix). Every SDK
archive is read back by `verify` (liblzma decoder) and three single-file extractions.

1. Fixed-toolchain Release build from source.zip (base commit plus the uncommitted change, see
   source-manifest.json) with SEEDARC_LZMA_SDK_DIR: the LZMA SDK 26.06 C sources (sdk-c.tgz, the
   DEV-054 upload) patched by sdk-patch/apply_stopwriting_atomic.py from the source tree. Full
   CTest (includes research.lzma_sdk) and the writer cross-check against the MSVC hashes (the
   default writer is unchanged).
2. zstd 1.5.7 from the fixed vcpkg sources, for unpacking the data only.
3. Data: the DEV-040 copy on the server (read only, SHA-checked file by file); nothing uploaded.

Inputs in TASK_WORK: source.zip, sdk-c.tgz, cross-reference.json, bounded_expand_dev.py,
external_baseline.py, speed_matrix.py.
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
    raise SystemExit('usage: lzma_sdk_matrix_task.py')
work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path('/home/sc/long-tasks/20261123T123105Z-d5596074/work')
data_dir = Path('/home/sc/seedarc-data/dev040')
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
SDK_TGZ_SHA = '6df8a2f9c9410f35e58044aa1100c145e29f4478ebb48c92a57646b08bbb5b8c'  # DEV-054's sdk-c.tgz
BLOCK_RECIPE = 'solid/lzma2-9e-dict128MiB/g1-r0/frame-whole/dedup'
ENCODERS = [('liblzma', []), ('sdk-mf2', []), ('sdk-mf2-block128MiB-x2', [BLOCK_RECIPE])]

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
    if p.is_file() and p.name != 'sdk-c.tgz':
        shutil.copyfile(p, inputs / p.name)
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('uploaded data changed')
source = work / 'source'
source.mkdir()
safe_extract_zip(work / 'source.zip', source)

# 1. LZMA SDK (patched) and SeedArc.
note(phase='build seedarc')
if sha(work / 'sdk-c.tgz') != SDK_TGZ_SHA:
    raise ValueError('sdk-c.tgz is not the DEV-054 SDK upload')
sdk = work / 'sdk'
sdk.mkdir()
listing = subprocess.run(['tar', '-tzf', str(work / 'sdk-c.tgz')], capture_output=True, text=True, check=True).stdout
for name in listing.splitlines():
    p = PurePosixPath(name)
    if p.is_absolute() or '..' in p.parts or p.parts[0] != 'C':
        raise ValueError('unsafe SDK entry: ' + name)
run(['tar', '-xzf', work / 'sdk-c.tgz', '-C', sdk, '--no-same-owner', '--no-same-permissions'], 'sdk-unpack')
run(['chmod', '-R', 'u+w', sdk], 'sdk-writable')
run([sys.executable, '-I', source / 'research/experiments/20261129-lzma-sdk-spike-main-001/sdk-patch/'
     'apply_stopwriting_atomic.py', sdk], 'sdk-patch')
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
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON', '-DSEEDARC_LZMA_SDK_DIR=' + str(sdk)],
    'release-configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'release-build')
build_log = (results / 'release-build.log').read_text(errors='replace')
if 'warning:' in build_log:
    raise ValueError('the build has warnings; see release-build.log')
note(phase='ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1'], 'release-ctest', timeout=3 * 3600)
if 'research.lzma_sdk ' not in (results / 'release-ctest.log').read_text(errors='replace'):
    raise ValueError('research.lzma_sdk did not run')
shutil.copyfile(release / 'CMakeCache.txt', results / 'release-cache.txt')
bin_dir.mkdir()
shutil.copy2(release / 'research/tools/seedarc_append4_study', tool)
run(['cmake', '-DTOOL=' + str(tool), '-DWORK=' + str(work / 'bounded-cross'),
     '-DREPORT=' + str(results / 'linux-cross-hashes.json'), '-P',
     source / 'research/tools/check_bounded_solid.cmake'], 'bounded-cross')
if json.loads((results / 'linux-cross-hashes.json').read_text()) != json.loads((work / 'cross-reference.json').read_text()):
    raise ValueError('writer output differs from MSVC at the same commit')
remove_owned(work / 'bounded-cross', work)
remove_owned(release, work)

# 2. zstd, for unpacking only.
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
    tool_sha256=sha(tool), zstd_sha256=sha(zstd), zstd_source=zsrc.name,
    source_zip_sha256=sha(work / 'source.zip'), sdk_tgz_sha256=sha(work / 'sdk-c.tgz'),
    patched_lzfindmt_sha256=sha(sdk / 'C/LzFindMt.c')))

# 3. Data and measurement.
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)


def unpack(prefix):
    target = work / 'data'
    target.mkdir(exist_ok=True)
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
    return target / prefix


def measure(trees, round_name):
    for encoder, recipes in ENCODERS:
        label = f'{round_name}-{encoder}'
        note(phase='measure ' + label)
        run([sys.executable, '-I', work / 'speed_matrix.py', '--tool', tool, '--work', work / ('sw-' + label),
             '--out', results / 'speed', '--pin-cpu', '0', '--seedarc-only', '--lzma2-encoder', encoder,
             *[x for r in recipes for x in ('--recipe', r)], *[f'{n}={p}' for n, p in trees]],
            'speed-' + label, timeout=6 * 3600)
        remove_owned(work / ('sw-' + label), work)


note(phase='unpack append-r1-dev')
dev = unpack('append-r1-dev')
measure([('append-r1-dev', dev)], 'append-r1-dev')
remove_owned(dev, work / 'data')
note(phase='unpack dup-local-dev-r1')
dup = unpack('dup-local-dev-r1')
measure([('all', dup)], 'dup-local')
remove_owned(dup, work / 'data')
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')
