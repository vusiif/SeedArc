# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-054 India task: LZMA SDK cross-machine bytes on real data, and the formal timing.

On the DEV-040 data copy already on the server (read only, SHA-checked file by file):
1. Build the probe (research/experiments/20261129-lzma-sdk-spike-main-001/probe) with the fixed
   g++-14 toolchain against the LZMA SDK 26.06 C sources and the pinned liblzma 5.8.4.
2. The 491 MB single-frame stand-in of the WSL run: dup-local-dev-r1, byte order of relative
   paths, each distinct content once. Its SHA-256 must equal the WSL input (1d6acc90...).
3. Alternating twice: liblzma 9e, SDK 9e mf1, SDK 9e mf2 (dictionary 256 MiB); every output must
   equal the WSL output of the same mode. Then SDK mf2 once more while three busy loops keep all
   cores loaded, and the synthetic 96 MiB input (16 MiB dictionary, mf2) three copies at once.
Inputs in TASK_WORK: sdk-c.tgz, lzma_sdk_probe.cpp, gen_input.py, bounded_expand_dev.py.
"""
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import time

from bounded_expand_dev import remove_owned, sha, write_json

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path('/home/sc/long-tasks/20261123T123105Z-d5596074/work')
data_dir = Path('/home/sc/seedarc-data/dev040')
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
REAL_INPUT_SHA = '1d6acc90869e02d1da91544202a280be70487590f4cbcf3407b7d896d94742b7'
SYNTH_INPUT_SHA = '05548cec4d8df2c813e00e48e1a6b8af4a304fdd817dc80191bf222d3c13f193'
D256 = 256 << 20
# WSL reference outputs (record.md), first 8 hex digits of the SHA-256.
MODES = {'xz-9e': (['xz', '9', '1', str(D256)], 'c317d4bc'),
         'sdk-9e-mf1': (['sdk', '9', '273', '512', str(D256), '1', '0', '1'], 'ba8b9d79'),
         'sdk-9e-mf2': (['sdk', '9', '273', '512', str(D256), '2', '0', '1'], 'a473664c')}
SYNTH = (['sdk', '9', '273', '512', str(16 << 20), '2', '0', '1'], '5b64bffe')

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

# 1. Build: the probe, and zstd for unpacking the data.
note(phase='build')
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
gxx = prior / 'toolchain/usr/bin/g++-14'
lib = prior / 'build/vcpkg_installed/x64-linux'
sdk = work / 'sdk'
sdk.mkdir()
run(['tar', '-xzf', work / 'sdk-c.tgz', '-C', sdk], 'sdk-unpack')
obj = work / 'obj'
obj.mkdir()
for name in ['Alloc', 'CpuArch', 'LzFind', 'LzFindMt', 'LzFindOpt', 'LzmaEnc', 'Lzma2Enc', 'MtCoder', 'MtDec',
             '7zStream', 'Threads', 'Sha256', 'Sha256Opt']:
    run([gcc, '-O2', '-DNDEBUG', '-D_REENTRANT', '-pthread', '-c', sdk / 'C' / f'{name}.c', '-o', obj / f'{name}.o'],
        'cc-' + name)
run([gxx, '-std=c++23', '-O2', '-DNDEBUG', '-Wall', '-Wextra', '-pthread', '-I', sdk / 'C', '-I', lib / 'include',
     '-c', work / 'lzma_sdk_probe.cpp', '-o', obj / 'probe.o'], 'cxx-probe')
probe = work / 'lzma_sdk_probe'
run([gxx, '-pthread', *sorted(obj.glob('*.o')), lib / 'lib/liblzma.a', '-o', probe], 'link-probe')
zsrc = next((prior / 'vcpkg/buildtrees/zstd/src').glob('v1.5.7-*'))
run(['cmake', '-S', zsrc / 'build/cmake', '-B', work / 'zstd-build', '-G', 'Ninja', '-DCMAKE_C_COMPILER=' + str(gcc),
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_BUILD_TYPE=Release', '-DZSTD_BUILD_PROGRAMS=ON',
     '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON', '-DZSTD_BUILD_TESTS=OFF', '-DZSTD_PROGRAMS_LINK_SHARED=OFF',
     '-DZSTD_ZLIB_SUPPORT=OFF', '-DZSTD_LZMA_SUPPORT=OFF', '-DZSTD_LZ4_SUPPORT=OFF'], 'zstd-configure')
run(['cmake', '--build', work / 'zstd-build', '--target', 'zstd', '--parallel', str(os.cpu_count() or 4)], 'zstd-build')
zstd = work / 'zstd'
shutil.copy2(next(p for p in (work / 'zstd-build').rglob('zstd') if p.is_file() and os.access(p, os.X_OK)), zstd)
remove_owned(work / 'zstd-build', work)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), cpu_info=Path('/proc/cpuinfo').read_text(), memory_info=Path('/proc/meminfo').read_text(),
    probe_sha256=sha(probe), sdk_sha256=sha(work / 'sdk-c.tgz')))

# 2. Data and the single-frame stand-in.
note(phase='unpack')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen([str(zstd), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')], stdout=subprocess.PIPE) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', 'dup-local-dev-r1'],
                          stdin=dec.stdout, env=env)
    dec.stdout.close()
if proc.returncode or dec.returncode:
    raise RuntimeError('unpack failed')
tree = target / 'dup-local-dev-r1'
got = [p for p in tree.rglob('*') if p.is_file()]
want = {k: v for k, v in manifest.items() if k.startswith('dup-local-dev-r1/')}
if len(got) != len(want):
    raise ValueError(f'{len(got)} files, manifest {len(want)}')
seen, names = set(), []
for p in sorted(got, key=lambda p: p.relative_to(tree).as_posix().encode()):
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)
    digest = bytes.fromhex(want[rel][1])
    if digest not in seen:
        seen.add(digest)
        names.append(str(p))
real_list = work / 'real.txt'
real_list.write_text('\n'.join(names) + '\n')
synth = work / 'synth96.bin'
if subprocess.run([sys.executable, '-I', work / 'gen_input.py', '96', synth], capture_output=True, text=True,
                  check=True).stdout.strip() != SYNTH_INPUT_SHA:
    raise ValueError('synthetic input differs from WSL')
synth_list = work / 'synth.txt'
synth_list.write_text(str(synth) + '\n')

# 3. Measurements. Each run in a fresh Python child that reports its own RUSAGE_CHILDREN peak.
ONE = r'''
import json, resource, subprocess, sys, time
argv = json.loads(sys.argv[1]); begin = time.monotonic()
proc = subprocess.run(argv, capture_output=True)
print(json.dumps(dict(code=proc.returncode, wall_s=round(time.monotonic() - begin, 3),
    peak_bytes=resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024,
    stdout=proc.stdout.decode(errors='replace'), stderr=proc.stderr.decode(errors='replace'))))
'''
raw = results / 'raw.jsonl'
mismatches = 0


def start(label, lst, args):
    argv = [str(probe), str(lst), *args]
    return label, subprocess.Popen([sys.executable, '-I', '-c', ONE, json.dumps(argv)], env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def finish(item, reference, **extra):
    global mismatches
    label, child = item
    out, err = child.communicate(timeout=7200)
    if child.returncode:
        raise RuntimeError(f'{label}: wrapper failed\n{err}')
    r = json.loads(out)
    if r['code']:
        raise RuntimeError(f"{label}: probe exit {r['code']}\n{r['stderr']}")
    report = json.loads(r['stdout'])
    same = report['output_sha256'].startswith(reference)
    mismatches += not same
    row = dict(label=label, reference=reference, same_as_wsl=same, wall_s=r['wall_s'], peak_bytes=r['peak_bytes'],
               **report, **extra)
    with raw.open('a', encoding='utf-8') as stream:
        stream.write(json.dumps(row) + '\n')
    return row


for rnd in range(2):
    for name, (args, reference) in MODES.items():
        note(phase='measure', round=rnd, mode=name)
        row = finish(start(name, real_list, args), reference, round=rnd)
        if row['input_sha256'] != REAL_INPUT_SHA:
            raise ValueError('real input differs from WSL')

note(phase='measure', mode='mf2 under load')
burners = [subprocess.Popen([sys.executable, '-I', '-c', 'while True: pass']) for _ in range(os.cpu_count() or 4)]
try:
    finish(start('sdk-9e-mf2-loaded', real_list, MODES['sdk-9e-mf2'][0]), MODES['sdk-9e-mf2'][1], load='cpu burners')
finally:
    for b in burners:
        b.kill()
        b.wait()
note(phase='measure', mode='synthetic x3')
running = [start(f'synth-mf2-copy{i}', synth_list, SYNTH[0]) for i in range(3)]
for item in running:
    finish(item, SYNTH[1], load='three copies')
remove_owned(target, work)
synth.unlink()
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1), mismatches=mismatches))
note(phase='complete', mismatches=mismatches)
