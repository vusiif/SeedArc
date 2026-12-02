# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-066 India task: external codec scan (codec_scan.py), outside SeedArc.

1. zstd 1.5.7 and xz 5.8.4 command-line tools from the sources vcpkg built SeedArc's libraries
   from (task 20261123T123105Z-d5596074's buildtrees, as DEV-040).
2. 7zip, lz4, brotli, bzip3, zpaq: Ubuntu's signed packages fetched with `apt-get download` from
   the ordinary archive (not ESM) and unpacked into the task, not installed. Missing shared
   libraries are fetched the same way and put on LD_LIBRARY_PATH for that tool only. A tool that
   cannot be fetched or does not run is recorded and its cells are skipped.
3. Data: the dup-local-dev-r1 tree from the server copy (DEV-040 upload), SHA-checked file by
   file, turned into the deduplicated stream, which must match the SHA256 computed beforehand.
4. Smoke: every cell on the first 16 MiB of the stream (smoke-raw.jsonl). Then the full scan
   (raw.jsonl) and the analysis (summary.json). Cell failures do not stop the task.

Inputs in TASK_WORK: codec_scan.py, codec_scan_task.py, bounded_expand_dev.py, task.sh.

`codec_scan_task.py followup` (DEV-066b) runs the follow-up cell set instead and fetches only the
packages it needs (lz4, bzip3, 7zip). Two fixes from the main run apply to both sets: apt is forced
to IPv4 and retried (the main run's bzip3 download failed on the mirror's IPv6 address), and a
packaged binary is looked for by name anywhere in the unpacked package and must be an ELF file
(the main run looked for 7zz at fixed paths; the content listing of each .deb is now kept).
"""
import json
import os
import platform
from pathlib import Path
import shutil
import subprocess
import sys
import time

from bounded_expand_dev import remove_owned, sha, write_json

if sys.argv[1:] not in ([], ['followup']):
    raise SystemExit('usage: codec_scan_task.py [followup]')
CELL_SET = sys.argv[1] if sys.argv[1:] else 'main'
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
# tool -> (package, binary file name inside the package, version argv)
PACKAGES = {
    '7zz': ('7zip', '7zz', ['i']),
    'lz4': ('lz4', 'lz4', ['--version']),
    'brotli': ('brotli', 'brotli', ['--version']),
    'bzip3': ('bzip3', 'bzip3', ['--version']),
    'zpaq': ('zpaq', 'zpaq', []),
}
if CELL_SET == 'followup':
    PACKAGES = {'7za': ('7zip', ('7za', '7zz'), ['i']), 'lz4': PACKAGES['lz4'], 'bzip3': PACKAGES['bzip3']}
APT_OPTS = ['-o', 'Acquire::ForceIPv4=true', '-o', 'Acquire::Retries=3']

env = os.environ.copy()
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'), LC_ALL='C.UTF-8')
plain_env = dict(os.environ, LC_ALL='C.UTF-8')  # for apt and the fetched tools
plain_env.pop('LD_LIBRARY_PATH', None)
progress = dict(phase='start')


def note(**kw):
    progress.update(kw, elapsed_s=round(time.monotonic() - started, 1))
    write_json(results / 'progress.json', progress)


def run(argv, label, timeout=3600, cwd=None, use_env=None, check=True):
    print(json.dumps(dict(step=label, argv=list(map(str, argv)))), flush=True)
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=use_env or env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout, cwd=cwd)
    if check and proc.returncode:
        raise RuntimeError(label + ' failed; preserve evidence')
    return proc.returncode


inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file():
        shutil.copyfile(p, inputs / p.name)
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('uploaded data changed')

# 1. zstd and xz from the pinned sources.
note(phase='build zstd xz')
gcc = next((p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
            if p.exists()), None)
if gcc is None:
    raise FileNotFoundError('no gcc-14 in the fixed toolchain')
gxx = prior / 'toolchain/usr/bin/g++-14'  # zstd's CMake project also enables C++
bin_dir = work / 'bin'
bin_dir.mkdir()
zsrc = next((prior / 'vcpkg/buildtrees/zstd/src').glob('v1.5.7-*'))
xsrc = next((prior / 'vcpkg/buildtrees/liblzma/src').glob('v5.8.4-*'))
run(['cmake', '-S', zsrc / 'build/cmake', '-B', work / 'zstd-build', '-G', 'Ninja', '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_BUILD_TYPE=Release', '-DZSTD_BUILD_PROGRAMS=ON', '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON',
     '-DZSTD_BUILD_TESTS=OFF', '-DZSTD_PROGRAMS_LINK_SHARED=OFF', '-DZSTD_ZLIB_SUPPORT=OFF',
     '-DZSTD_LZMA_SUPPORT=OFF', '-DZSTD_LZ4_SUPPORT=OFF'], 'zstd-configure')
run(['cmake', '--build', work / 'zstd-build', '--target', 'zstd', '--parallel', str(os.cpu_count() or 4)], 'zstd-build')
run(['cmake', '-S', xsrc, '-B', work / 'xz-build', '-G', 'Ninja', '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_SHARED_LIBS=OFF', '-DBUILD_TOOLS=ON', '-DXZ_TOOL_XZ=ON',
     '-DXZ_NLS=OFF', '-DXZ_DOXYGEN=OFF'], 'xz-configure')
run(['cmake', '--build', work / 'xz-build', '--target', 'xz', '--parallel', str(os.cpu_count() or 4)], 'xz-build')
tools = {}
for name, build in (('zstd', 'zstd-build'), ('xz', 'xz-build')):
    exe = bin_dir / name
    shutil.copy2(next(p for p in (work / build).rglob(name) if p.is_file() and os.access(p, os.X_OK)), exe)
    remove_owned(work / build, work)
    version = subprocess.run([exe, '--version'], capture_output=True, text=True, env=env).stdout.strip()
    tools[name] = dict(path=str(exe), sha256=sha(exe), version=version.replace('\n', '; '),
                       source=(zsrc if name == 'zstd' else xsrc).name, ld_library_path=env['LD_LIBRARY_PATH'])

# 2. Packaged tools, unpacked into the task.
note(phase='fetch packages')
pkg_root = work / 'pkgs'
pkg_root.mkdir()


def installed(pkg):
    q = subprocess.run(['dpkg-query', '-W', '-f=${Status}', pkg], capture_output=True, text=True, env=plain_env)
    return 'install ok installed' in q.stdout


def fetch(pkg, dest, label):
    """apt-get download the highest non-ESM version of pkg into dest and unpack it into dest/root."""
    madison = subprocess.run(['apt-cache', 'madison', pkg], capture_output=True, text=True, env=plain_env).stdout
    (results / f'apt-madison-{label}.txt').write_text(madison)
    versions = [l.split('|')[1].strip() for l in madison.splitlines() if l.count('|') >= 2 and 'esm.ubuntu.com' not in l]
    if not versions:
        raise RuntimeError(f'no non-ESM version of {pkg}')
    run(['apt-get', *APT_OPTS, 'download', f'{pkg}={versions[0]}'], f'apt-download-{label}', cwd=dest,
        use_env=plain_env)
    deb = next(dest.glob(f'{pkg}_*.deb'))
    run(['dpkg-deb', '-c', deb], f'dpkg-contents-{label}', use_env=plain_env)
    run(['dpkg-deb', '-x', deb, dest / 'root'], f'dpkg-extract-{label}', use_env=plain_env)
    return dict(package=pkg, version=versions[0], deb=deb.name, deb_sha256=sha(deb))


def find_elf(root, names):
    """The first regular ELF file with one of names (in that order) in the unpacked package; a wrapper
    script or symlink does not count. 7za and 7zz are both standalone (no 7z.so needed)."""
    for name in (names,) if isinstance(names, str) else names:
        for p in sorted(root.rglob(name)):
            if p.is_file() and not p.is_symlink():
                with p.open('rb') as f:
                    if f.read(4) == b'\x7fELF':
                        return p
    return None


for tool, (pkg, binary, version_argv) in PACKAGES.items():
    dest = pkg_root / tool
    dest.mkdir()
    entry = dict(path=None)
    try:
        entry.update(fetch(pkg, dest, tool))
        exe = find_elf(dest / 'root', binary)
        if exe is None:
            raise RuntimeError('binary not found in ' + pkg)
        deps = subprocess.run(['apt-cache', 'depends', '--no-recommends', '--no-suggests', '--no-enhances', pkg],
                              capture_output=True, text=True, env=plain_env).stdout
        extra = []
        for line in deps.splitlines():
            line = line.strip()
            if line.startswith('Depends:') and '<' not in line:
                dep = line.split(':', 1)[1].strip()
                if not installed(dep):
                    extra.append(fetch(dep, dest, f'{tool}-{dep}'))
        entry['extra_packages'] = extra
        libs = [str(dest / 'root' / d) for d in ('usr/lib/x86_64-linux-gnu', 'lib/x86_64-linux-gnu', 'usr/lib/7zip')
                if (dest / 'root' / d).is_dir()]
        entry['ld_library_path'] = ':'.join(libs) or None
        tenv = dict(plain_env, **({'LD_LIBRARY_PATH': entry['ld_library_path']} if entry['ld_library_path'] else {}))
        ldd = subprocess.run(['ldd', exe], capture_output=True, text=True, env=tenv).stdout
        (results / f'ldd-{tool}.txt').write_text(ldd)
        if 'not found' in ldd:
            raise RuntimeError('missing shared library: ' + ldd)
        v = subprocess.run([exe, *version_argv], capture_output=True, text=True, env=tenv, timeout=60)
        entry['version'] = next((l.strip() for l in (v.stdout + v.stderr).splitlines() if l.strip()), '')
        entry['sha256'] = sha(exe)
        entry['path'] = str(exe)
    except (RuntimeError, OSError, StopIteration, subprocess.TimeoutExpired) as e:
        entry['path'] = None
        entry['error'] = str(e)[-600:]
    tools[tool] = entry
write_json(results / 'tools.json', tools)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None),
    mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal'))))

# 3. Data -> stream.
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
prefix = 'dup-local-dev-r1'
note(phase='unpack ' + prefix)
target = work / 'data'
target.mkdir()
with subprocess.Popen([str(bin_dir / 'zstd'), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix], stdin=dec.stdout, env=env)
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
note(phase='stream')
stream = work / 'stream' / 'stream.bin'
stream.parent.mkdir()
info = json.loads(subprocess.run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'stream', target / prefix, stream],
                                 capture_output=True, text=True, check=True).stdout)
write_json(results / 'stream.json', info)
remove_owned(target, work)
if info['sha256'] != STREAM_SHA or info['bytes'] != STREAM_BYTES:
    raise ValueError('stream differs from the one computed beforehand')

# 4. Smoke, then the scan.
note(phase='smoke')
smoke = work / 'smoke' / 'stream.bin'
smoke.parent.mkdir()
with stream.open('rb') as src, smoke.open('wb') as dst:
    dst.write(src.read(SMOKE_BYTES))
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'run', results / 'tools.json', smoke, work / 'smoke-work',
     results / 'smoke-raw.jsonl', CELL_SET], 'smoke-run', timeout=3600, use_env=plain_env)
remove_owned(smoke.parent, work)
remove_owned(work / 'smoke-work', work)
note(phase='scan')
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'run', results / 'tools.json', stream, work / 'scan-work',
     results / 'raw.jsonl', CELL_SET], 'scan-run', timeout=9 * 3600, use_env=plain_env)
remove_owned(work / 'scan-work', work)
note(phase='analyse')
run([sys.executable, '-I', '-B', work / 'codec_scan.py', 'analyse', results / 'raw.jsonl', results / 'summary.json'],
    'scan-analyse', use_env=plain_env)
remove_owned(stream.parent, work)
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')
