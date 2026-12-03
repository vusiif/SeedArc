# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-069 India task: T3 of preference-search-r1 (does the fastest tier need LZ4), the "fast" tier
retest and the T2 frame anomaly.

The rules are fixed in codec_scan.py (the `t3` cell set, external half) and t3_fastest.py (SeedArc
half and verdicts); this script builds and fetches the tools and supplies the data, as the DEV-068
task (tier_t1t2_task.py) and the DEV-066 task (codec_scan_task.py) did:

1. Fixed-toolchain Release build (task 20261123T123105Z-d5596074's toolchain) from source.zip,
   full CTest, writer cross-check against the MSVC hashes (archive bytes are unchanged since
   29bea3d; DEV-069 only adds report fields).
2. zstd 1.5.7 from the same vcpkg sources: unpacks the data and is the external zstd. lz4: Ubuntu's
   signed package, `apt-get download` of the highest non-ESM version, unpacked into the task (not
   installed), apt forced to IPv4 and retried; the binary must be an ELF file.
3. Data: the DEV-040 "all" tree (dup-local-dev-r1) from the server copy, read only, SHA-checked
   file by file; the deduplicated stream must match the SHA256 computed before DEV-066.
4. External: every t3 cell on the first 16 MiB of the stream (smoke), then on the whole stream,
   then codec_scan's analysis. The stream is deleted afterwards.
5. SeedArc: t3_fastest.py run, then analyse with the external summary. One archive on disk at a
   time (2 GiB task budget).

Inputs in TASK_WORK: source.zip, cross-reference.json, bounded_expand_dev.py, codec_scan.py,
t3_fastest.py, t3_task.py, task.sh.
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
    raise SystemExit('usage: t3_task.py')
work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain task, never clean it
data_dir = Path.home() / 'seedarc-data' / 'dev040'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
STREAM_SHA = '1d6acc90869e02d1da91544202a280be70487590f4cbcf3407b7d896d94742b7'
STREAM_BYTES = 491439783
SMOKE_BYTES = 16 << 20
APT_OPTS = ['-o', 'Acquire::ForceIPv4=true', '-o', 'Acquire::Retries=3']

env = os.environ.copy()
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'), LC_ALL='C.UTF-8')
plain_env = dict(os.environ, LC_ALL='C.UTF-8')  # for apt, the fetched tools and the scans
plain_env.pop('LD_LIBRARY_PATH', None)
os.environ.update(LD_LIBRARY_PATH=env['LD_LIBRARY_PATH'], LC_ALL=env['LC_ALL'], PATH=env['PATH'])
progress = dict(phase='start')


def note(**kw):
    progress.update(kw, elapsed_s=round(time.monotonic() - started, 1))
    write_json(results / 'progress.json', progress)


def run(argv, label, timeout=3600, cwd=None, use_env=None):
    print(json.dumps(dict(step=label, argv=list(map(str, argv)))), flush=True)
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=use_env or env, stdout=stream, stderr=subprocess.STDOUT,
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
    raise ValueError('writer output differs from MSVC')
remove_owned(work / 'bounded-cross', work)
remove_owned(release, work)  # disk budget: only the copied tool is needed from here on

# 2. zstd (data and external scan) and lz4.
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
tools = {'zstd': dict(path=str(zstd), sha256=sha(zstd), source=zsrc.name, ld_library_path=env['LD_LIBRARY_PATH'],
                      version=subprocess.run([zstd, '--version'], capture_output=True, text=True,
                                             env=env).stdout.strip())}

note(phase='fetch lz4')
dest = work / 'pkgs' / 'lz4'
dest.mkdir(parents=True)
entry = dict(path=None)
try:
    madison = subprocess.run(['apt-cache', 'madison', 'lz4'], capture_output=True, text=True, env=plain_env).stdout
    (results / 'apt-madison-lz4.txt').write_text(madison)
    versions = [l.split('|')[1].strip() for l in madison.splitlines() if l.count('|') >= 2 and 'esm.ubuntu.com' not in l]
    if not versions:
        raise RuntimeError('no non-ESM version of lz4')
    run(['apt-get', *APT_OPTS, 'download', f'lz4={versions[0]}'], 'apt-download-lz4', cwd=dest, use_env=plain_env)
    deb = next(dest.glob('lz4_*.deb'))
    run(['dpkg-deb', '-c', deb], 'dpkg-contents-lz4', use_env=plain_env)
    run(['dpkg-deb', '-x', deb, dest / 'root'], 'dpkg-extract-lz4', use_env=plain_env)
    exe = next((p for p in sorted((dest / 'root').rglob('lz4')) if p.is_file() and not p.is_symlink()
                and p.open('rb').read(4) == b'\x7fELF'), None)
    if exe is None:
        raise RuntimeError('lz4 ELF not found in the package')
    ldd = subprocess.run(['ldd', exe], capture_output=True, text=True, env=plain_env).stdout
    (results / 'ldd-lz4.txt').write_text(ldd)
    if 'not found' in ldd:
        raise RuntimeError('missing shared library: ' + ldd)
    v = subprocess.run([exe, '--version'], capture_output=True, text=True, env=plain_env, timeout=60)
    entry.update(package='lz4', version=versions[0], deb=deb.name, deb_sha256=sha(deb), ld_library_path=None,
                 tool_version=next((l.strip() for l in (v.stdout + v.stderr).splitlines() if l.strip()), ''),
                 sha256=sha(exe), path=str(exe))
except (RuntimeError, OSError, StopIteration, subprocess.TimeoutExpired) as e:
    entry = dict(path=None, error=str(e)[-600:])
tools['lz4'] = entry
write_json(results / 'tools.json', tools)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
    tool_sha256=sha(tool), zstd_sha256=sha(zstd), zstd_source=zsrc.name, source_zip_sha256=sha(work / 'source.zip')))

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

# 4. External half of T3.
note(phase='stream')
stream = work / 'stream' / 'stream.bin'
stream.parent.mkdir()
info = json.loads(subprocess.run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'stream', tree, stream],
                                 capture_output=True, text=True, check=True).stdout)
write_json(results / 'stream.json', info)
if info['sha256'] != STREAM_SHA or info['bytes'] != STREAM_BYTES:
    raise ValueError('stream differs from the one computed beforehand')
note(phase='smoke')
smoke = work / 'smoke' / 'stream.bin'
smoke.parent.mkdir()
with stream.open('rb') as src, smoke.open('wb') as dst:
    dst.write(src.read(SMOKE_BYTES))
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'run', results / 'tools.json', smoke, work / 'smoke-work',
     results / 'codec-smoke-raw.jsonl', 't3'], 'codec-smoke-run', use_env=plain_env)
remove_owned(smoke.parent, work)
remove_owned(work / 'smoke-work', work)
note(phase='codec scan')
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'run', results / 'tools.json', stream, work / 'scan-work',
     results / 'codec-raw.jsonl', 't3'], 'codec-scan-run', timeout=4 * 3600, use_env=plain_env)
remove_owned(work / 'scan-work', work)
remove_owned(stream.parent, work)
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'analyse', results / 'codec-raw.jsonl',
     results / 'codec-summary.json'], 'codec-analyse', use_env=plain_env)

# 5. SeedArc half, retest and T2.
note(phase='t3 run')
run([sys.executable, '-I', '-B', work / 't3_fastest.py', 'run', tool, tree, work / 't3', results / 'raw.jsonl'],
    't3-run', timeout=8 * 3600)
remove_owned(work / 't3', work)
note(phase='t3 analyse')
run([sys.executable, '-I', '-B', work / 't3_fastest.py', 'analyse', results / 'raw.jsonl',
     results / 'codec-summary.json', results / 'summary.json'], 't3-analyse')
remove_owned(tree, target)
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')
