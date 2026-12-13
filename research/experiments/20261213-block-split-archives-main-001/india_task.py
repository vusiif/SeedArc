# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261213-block-split-archives-main-001: wall time, CPU and
peak RSS of LZMA2 block split on whole archives (research/ideas/lzma2-block-split-r0.md).

    india_task.py         (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (main c56790b plus the uncommitted block-split research hook and
seedarc_block_pack), india_task.py, task.sh.

1. Release build with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned),
   research tools on, 0 warnings, short CTest.
2. Data: dev trees SHA-checked file by file; the `hard` pool as tier-fix-r1 (96 x 4 MiB random,
   seed 20261208, plus the dev tree as tar | zstd -3 in 4 MiB pieces).
3. Inputs `all` (the three dev pools as one directory) and `big` (all + hard as two inputs).
   Configurations, REPS repetitions, the order rotated each repetition:
     smallest           the tier (product recipe, one block, automatic workers)
     smaller            the tier
     smallest-b256-t2   smallest recipe, 256 MiB blocks, 2 block threads
     d128-whole         dict 128 MiB whole frame, one block
     d128-whole-b256-t2 the same with 256 MiB blocks, 2 block threads
   Each pack: wall, user + sys CPU and peak RSS (wait4), archive bytes and SHA-256; then
   `seedarc verify` (exit and wall). A failed pack (for example out of memory) is recorded and
   the run goes on.
"""
import hashlib
import json
import os
import platform
import random
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import time
import zipfile

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
MiB = 1 << 20
data_dir = Path.home() / 'seedarc-data' / 'dev040'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*|codec\..*|crc32c)$'
REPS = 2
D128 = 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup'
SMALLEST = 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup'
CONFIGS = [('smallest', ['--tier', 'smallest']),
           ('smaller', ['--tier', 'smaller']),
           ('smallest-b256-t2', ['--recipe', SMALLEST, '--block-mib', '256', '--block-threads', '2']),
           ('d128-whole', ['--recipe', D128]),
           ('d128-whole-b256-t2', ['--recipe', D128, '--block-mib', '256', '--block-threads', '2'])]
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))
raw = open(results / 'raw.jsonl', 'a')


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def note(phase):
    (results / 'progress.json').write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))


def emit(row):
    raw.write(json.dumps(row, sort_keys=True) + '\n')
    raw.flush()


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


def timed(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    text = out.decode(errors='replace')
    last = next((l for l in reversed(text.splitlines()) if l.startswith('{')), None)
    return dict(summary=json.loads(last) if last else None, wall_s=round(time.monotonic() - t0, 3),
                user_s=round(usage.ru_utime, 2), sys_s=round(usage.ru_stime, 2),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status), tail=text[-300:])


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')

# 1. Build.
note('build')
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
deps = prior / 'build/vcpkg_installed/x64-linux'
source = work / 'source'
source.mkdir()
with zipfile.ZipFile(work / 'source.zip') as z:
    for entry in z.infolist():
        p = PurePosixPath(entry.filename)
        if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
            raise ValueError('unsafe source entry')
        z.extract(entry, source)
release = work / 'release'
run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=ON', '-DCMAKE_CXX_COMPILER=' + str(gxx),
     '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(deps)], 'configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'build')
if 'warning:' in (results / 'build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see build.log')
note('ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-R', SHORT_TESTS], 'ctest')
bin_dir = work / 'bin'
bin_dir.mkdir()
pack = bin_dir / 'seedarc_block_pack'
cli = bin_dir / 'seedarc'
shutil.copy2(release / 'research/tools/seedarc_block_pack', pack)
shutil.copy2(release / 'cli/seedarc', cli)
remove_owned(release)
remove_owned(source)
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          pack_sha256=sha(pack), cli_sha256=sha(cli), source_zip_sha256=sha(work / 'source.zip'),
          reps=REPS, configs=CONFIGS))

# 2. Data.
note('unpack')
zstd = shutil.which('zstd')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen([zstd, '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE, env=env) as dz:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', prefix], stdin=dz.stdout, env=env)
    dz.stdout.close()
if proc.returncode or dz.returncode:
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
all_dir = tree / 'files' if (tree / 'files').is_dir() else tree

note('hard pool')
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
hard_files = sorted((p for p in hard.rglob('*') if p.is_file()), key=lambda p: p.relative_to(hard).as_posix().encode())
hashes = [(p.relative_to(hard).as_posix(), p.stat().st_size, sha(p)) for p in hard_files]
emit(dict(kind='hard-pool', files=len(hashes), bytes=sum(h[1] for h in hashes),
          sha256_of_list=hashlib.sha256(json.dumps(hashes).encode()).hexdigest()))

# 3. Measure.
trees = {'all': [all_dir], 'big': [all_dir, hard]}
archive = work / 'out.sarc'
for rep in range(REPS):
    order = CONFIGS[rep % len(CONFIGS):] + CONFIGS[:rep % len(CONFIGS)]
    for name, inputs_ in trees.items():
        for label, args in order:
            note(f'rep {rep} {name} {label}')
            archive.unlink(missing_ok=True)
            r = timed([pack, *inputs_, '-o', archive, *args])
            row = dict(kind='pack', rep=rep, tree=name, label=label, args=args, **r)
            if r['exit'] == 0:
                row['archive_sha256'] = sha(archive)
                t0 = time.monotonic()
                v = subprocess.run([str(cli), 'verify', str(archive)], capture_output=True, text=True, env=env)
                row.update(verify_exit=v.returncode, verify_wall_s=round(time.monotonic() - t0, 3),
                           verify=(v.stdout or v.stderr).strip()[-200:])
            emit(row)
            archive.unlink(missing_ok=True)
remove_owned(target)
remove_owned(hard)
emit(dict(kind='end', elapsed_s=round(time.monotonic() - started, 1)))
note('done')
