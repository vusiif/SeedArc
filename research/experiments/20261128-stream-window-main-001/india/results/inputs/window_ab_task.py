# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-052 India task: is the streamed recipe-pack's delivery window behind DEV-049's slowdown?

DEV-049 (streamed, 634c7a3) packed the multi-frame cells whose worker count did not change up to
40% slower than DEV-047 (in memory, 813679f). Suspect: the streamed path keeps at most one frame
per worker in flight past the first undelivered one, so a slow early frame idles the others.

On the same machine, alternating, with a fixed --jobs (no auto), per cell and round:
  mem      813679f, in-memory input, no window
  w-jobs   new tool, --stream-window jobs (the DEV-048 rule; reports the window wait)
  w-2x     new tool, --stream-window 2*jobs
  w-all    new tool, --stream-window all (no window)
Rounds rotate the variant order. Every archive must have the same SHA-256 as the others of its cell.

Inputs in TASK_WORK: source-old.zip (813679f), source-new.zip (this change), cross-reference.json
(MSVC writer hashes; the writer bytes are unchanged since DEV-046), bounded_expand_dev.py.
Data: the DEV-040 copy already on the server (read only, SHA-checked file by file).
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

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
prior = Path('/home/sc/long-tasks/20261123T123105Z-d5596074/work')
data_dir = Path('/home/sc/seedarc-data/dev040')
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
ROUNDS = 3
VARIANTS = ['mem', 'w-jobs', 'w-2x', 'w-all']
# (tree, recipe, jobs): the DEV-049 cells that slowed down with an unchanged worker count, plus
# "all" 64 MiB at the same jobs as DEV-049 picked (3).
CELLS = [('all', 'solid/lzma2-9e/g1-r0/frame-32MiB/dedup', 4),
         ('cargo', 'solid/lzma2-9e/g1-r0/frame-32MiB/dedup', 4),
         ('all', 'solid/lzma2-9e/g1-r0/frame-64MiB/dedup', 3),
         ('append-r1-dev', 'solid/lzma2-9e/g1-r0/frame-64MiB/dedup', 3)]

env = os.environ.copy()
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'), LC_ALL='C.UTF-8')
os.environ.update(LD_LIBRARY_PATH=env['LD_LIBRARY_PATH'], LC_ALL=env['LC_ALL'], PATH=env['PATH'])
progress = dict(phase='start')


def note(**kw):
    progress.update(kw, elapsed_s=round(time.monotonic() - started, 1))
    write_json(results / 'progress.json', progress)


def run(argv, label, timeout=3600):
    print(json.dumps(dict(step=label, argv=list(map(str, argv)))), flush=True)
    with (results / (label + '.log')).open('w') as stream:
        proc = subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout)
    if proc.returncode:
        raise RuntimeError(label + ' failed; preserve evidence')


def unzip(name):
    target = work / name.removesuffix('.zip')
    target.mkdir()
    with zipfile.ZipFile(work / name) as z:
        for entry in z.infolist():
            p = PurePosixPath(entry.filename)
            if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
                raise ValueError('unsafe source entry')
            z.extract(entry, target)
    return target


def build(source, label, ctest):
    note(phase='build ' + label)
    out = work / ('build-' + label)
    run(['cmake', '-S', source, '-B', out, '-DCMAKE_BUILD_TYPE=Release', '-G', 'Ninja',
         '-DCMAKE_CXX_COMPILER=' + str(prior / 'toolchain/usr/bin/g++-14'),
         '-DCMAKE_PREFIX_PATH=' + str(prior / 'build/vcpkg_installed/x64-linux'),
         '-DSEEDARC_BUILD_RESEARCH_TOOLS=ON', '-DBUILD_TESTING=' + ('ON' if ctest else 'OFF')], label + '-configure')
    run(['cmake', '--build', out, '--parallel', str(os.cpu_count() or 4)], label + '-build')
    if ctest:
        note(phase='ctest ' + label)
        run(['ctest', '--test-dir', out, '--output-on-failure', '--parallel', '1'], label + '-ctest', timeout=3 * 3600)
    tool = work / 'bin' / ('seedarc_append4_study-' + label)
    tool.parent.mkdir(exist_ok=True)
    shutil.copy2(out / 'research/tools/seedarc_append4_study', tool)
    remove_owned(out, work)
    return tool


inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file():
        shutil.copyfile(p, inputs / p.name)
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('uploaded data changed')

new_source = unzip('source-new.zip')
new_tool = build(new_source, 'new', ctest=True)
run(['cmake', '-DTOOL=' + str(new_tool), '-DWORK=' + str(work / 'bounded-cross'),
     '-DREPORT=' + str(results / 'linux-cross-hashes.json'), '-P',
     new_source / 'research/tools/check_bounded_solid.cmake'], 'bounded-cross')
if json.loads((results / 'linux-cross-hashes.json').read_text()) != json.loads((work / 'cross-reference.json').read_text()):
    raise ValueError('writer output differs from the MSVC reference')
remove_owned(work / 'bounded-cross', work)
old_tool = build(unzip('source-old.zip'), 'old', ctest=False)
gcc = next((p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
            if p.exists()), None)
if gcc is None:
    raise FileNotFoundError('no gcc-14 in the fixed toolchain')
zstd_src = next((prior / 'vcpkg/buildtrees/zstd/src').glob('v1.5.7-*'))
zstd = work / 'bin/zstd'
run(['cmake', '-S', zstd_src / 'build/cmake', '-B', work / 'zstd-build', '-G', 'Ninja',
     '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_CXX_COMPILER=' + str(prior / 'toolchain/usr/bin/g++-14'),
     '-DCMAKE_BUILD_TYPE=Release',
     '-DZSTD_BUILD_PROGRAMS=ON', '-DZSTD_BUILD_SHARED=OFF', '-DZSTD_BUILD_STATIC=ON', '-DZSTD_BUILD_TESTS=OFF',
     '-DZSTD_PROGRAMS_LINK_SHARED=OFF', '-DZSTD_ZLIB_SUPPORT=OFF', '-DZSTD_LZMA_SUPPORT=OFF',
     '-DZSTD_LZ4_SUPPORT=OFF'], 'zstd-configure')
run(['cmake', '--build', work / 'zstd-build', '--target', 'zstd', '--parallel', str(os.cpu_count() or 4)], 'zstd-build')
shutil.copy2(next(p for p in (work / 'zstd-build').rglob('zstd') if p.is_file() and os.access(p, os.X_OK)), zstd)
remove_owned(work / 'zstd-build', work)
write_json(results / 'environment.json', dict(platform=platform.platform(), python=sys.version,
    cpu_count=os.cpu_count(), affinity=sorted(os.sched_getaffinity(0)),
    cpu_info=Path('/proc/cpuinfo').read_text(), memory_info=Path('/proc/meminfo').read_text(),
    old_tool_sha256=sha(old_tool), new_tool_sha256=sha(new_tool),
    source_old_sha256=sha(work / 'source-old.zip'), source_new_sha256=sha(work / 'source-new.zip')))

manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
note(phase='unpack')
target = work / 'data'
target.mkdir()
with subprocess.Popen([str(zstd), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                      stdout=subprocess.PIPE) as dec:
    proc = subprocess.run(['tar', '-x', '-C', str(target), '--no-same-owner', '--', 'append-r1-dev',
                           'dup-local-dev-r1'], stdin=dec.stdout, env=env)
    dec.stdout.close()
if proc.returncode or dec.returncode:
    raise RuntimeError('unpack failed')
got = [p for p in target.rglob('*') if p.is_file()]
want = {k: v for k, v in manifest.items() if k.startswith(('append-r1-dev/', 'dup-local-dev-r1/'))}
if len(got) != len(want):
    raise ValueError(f'{len(got)} files, manifest {len(want)}')
for p in got:
    rel = p.relative_to(target).as_posix()
    if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
        raise ValueError('unpacked file differs: ' + rel)
trees = {'append-r1-dev': target / 'append-r1-dev', 'cargo': target / 'dup-local-dev-r1/cargo',
         'all': target / 'dup-local-dev-r1'}


# Each run goes through a fresh Python child that runs one pack and reports its own RUSAGE_CHILDREN,
# so ru_maxrss is that pack's peak, not the largest of all runs so far.
ONE = r'''
import json, resource, subprocess, sys, time
argv = json.loads(sys.argv[1])
begin = time.monotonic()
proc = subprocess.run(argv, capture_output=True)
wall = time.monotonic() - begin
print(json.dumps(dict(code=proc.returncode, wall_s=round(wall, 3),
                      peak_bytes=resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024,
                      stdout=proc.stdout.decode(errors='replace'), stderr=proc.stderr.decode(errors='replace'))))
'''


def measure(variant, tree, recipe, jobs, out):
    tool = old_tool if variant == 'mem' else new_tool
    window = {'mem': [], 'w-jobs': ['--stream-window', 'jobs'], 'w-2x': ['--stream-window', str(2 * jobs)],
              'w-all': ['--stream-window', 'all']}[variant]
    argv = [str(tool), '--jobs', str(jobs), *window, 'recipe-pack', 'seed', recipe, str(trees[tree]), str(out)]
    proc = subprocess.run([sys.executable, '-I', '-c', ONE, json.dumps(argv)], env=env, capture_output=True,
                          timeout=3600)
    if proc.returncode:
        raise RuntimeError('measure wrapper failed: ' + proc.stderr.decode())
    r = json.loads(proc.stdout)
    if r['code']:
        raise RuntimeError(f"{variant} {tree} {recipe}: exit {r['code']}\n{r['stderr']}")
    lines = [json.loads(line) for line in r['stderr'].splitlines() if line.startswith('{')]
    report = json.loads(r['stdout'].strip().splitlines()[-1])
    return dict(wall_s=r['wall_s'], peak_bytes=r['peak_bytes'], pack_wall_ms=report.get('pack_wall_ms'),
                input_mode=report.get('input_mode'), archive_bytes=out.stat().st_size, archive_sha256=sha(out),
                stream_window=next((x['stream_window'] for x in lines if 'stream_window' in x), None))


raw = results / 'raw.jsonl'
shas = {}
for rnd in range(ROUNDS):
    order = VARIANTS[rnd:] + VARIANTS[:rnd]
    for tree, recipe, jobs in CELLS:
        for variant in order:
            note(phase='measure', round=rnd, tree=tree, recipe=recipe, variant=variant)
            out = work / 'out.sadx'
            row = dict(round=rnd, tree=tree, recipe=recipe, jobs=jobs, variant=variant,
                       **measure(variant, tree, recipe, jobs, out))
            out.unlink()
            key = (tree, recipe)
            if shas.setdefault(key, row['archive_sha256']) != row['archive_sha256']:
                raise ValueError(f'{variant} {tree} {recipe}: archive differs from the other variants')
            with raw.open('a', encoding='utf-8') as stream:
                stream.write(json.dumps(row) + '\n')
remove_owned(target, work)
write_json(results / 'task-complete.json', dict(elapsed_s=round(time.monotonic() - started, 1)))
note(phase='complete')
