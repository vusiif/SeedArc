# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261214-splice-servers-main-001: splice and split
(ADR-0020) on large real archives.

    splice_task.py         (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (git archive of main 218a6eb), splice_task.py, task.sh.

1. Release build of 218a6eb with the fixed toolchain of task 20261123T123105Z-d5596074 (never
   cleaned): 0 warnings, short CTest (solid.archive, cli.*, golden.*).
2. Data: the dev trees of dup-local-dev-r1, SHA-checked file by file.
3. Pair (cargo, rustup), tiers fastest / medium / smallest: A = cargo, B = rustup, each packed on
   its own. Splice A + B with --jobs 1 and --jobs 4 and with a 256 MiB memory budget (same bytes
   required); split generation 0, generation 1 and both (A, B and the spliced archive back, byte
   for byte); --check of A + A must refuse with conflicts; verify; append B to A as the
   alternative way to get both (time and bytes, for information).
4. Halves of the whole tree (all pools, about 545 MB, split in two by bytes), medium and
   smallest: same splice / split identities; medium also extracts the spliced archive and checks
   every file against the manifest.
5. Generation limit: 1024 one-file archives spliced into one (accepted), every other generation
   split out, and 1025 refused by --check.

Every command records wall time, CPU time and peak RSS (wait4). The pass conditions are the byte
identities, the refusals and a clean build / CTest; the times and memory are measurements.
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
MiB = 1 << 20
data_dir = Path.home() / 'seedarc-data' / 'dev040'
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*)$'
PAIR_TIERS = ['fastest', 'medium', 'smallest']
HALF_TIERS = ['medium', 'smallest']
BUDGET = 256 * MiB
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
           LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))
raw = open(results / 'raw.jsonl', 'a')
failures = []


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


def check(ok, what):
    emit(dict(kind='check', what=what, ok=bool(ok)))
    if not ok:
        failures.append(what)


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


def timed(argv, label, **info):
    """One process: wall, CPU, peak RSS (wait4), exit code, the tail of its output."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    row = dict(kind='run', label=label, argv=[Path(a).name if isinstance(a, Path) else str(a) for a in argv],
               wall_s=round(time.monotonic() - t0, 3), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
               maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status),
               tail=out.decode(errors='replace')[-600:], **info)
    emit(row)
    return row


def unzip(name):
    dest = work / name.removesuffix('.zip')
    dest.mkdir()
    with zipfile.ZipFile(work / name) as z:
        for entry in z.infolist():
            p = PurePosixPath(entry.filename)
            if p.is_absolute() or '..' in p.parts or '\\' in entry.filename:
                raise ValueError('unsafe source entry')
            z.extract(entry, dest)
    return dest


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
source = unzip('source.zip')
release = work / 'release'
run(['cmake', '-S', source, '-B', release, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
     '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=ON',
     '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(deps)],
    'configure')
run(['cmake', '--build', release, '--parallel', str(os.cpu_count() or 4)], 'build')
if 'warning:' in (results / 'build.log').read_text(errors='replace'):
    raise ValueError('the build has warnings; see build.log')
note('ctest')
run(['ctest', '--test-dir', release, '--output-on-failure', '--parallel', '1', '-R', SHORT_TESTS], 'ctest',
    timeout=4 * 3600)
cli = work / 'seedarc'
shutil.copy2(release / 'cli/seedarc', cli)
remove_owned(release)
remove_owned(source)
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
          cli_sha256=sha(cli), source_zip_sha256=sha(work / 'source.zip'), pair_tiers=PAIR_TIERS,
          half_tiers=HALF_TIERS, budget=BUDGET))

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
pools_root = tree / 'files' if (tree / 'files').is_dir() else tree
pools = sorted(p for p in pools_root.iterdir() if p.is_dir())
loose = [p.name for p in pools_root.iterdir() if not p.is_dir()]
pool_bytes = {p.name: sum(f.stat().st_size for f in p.rglob('*') if f.is_file()) for p in pools}
emit(dict(kind='pools', pools=pool_bytes, loose_files=loose))


def wrap(name, members):
    """A new directory holding the given pools (moved, not copied), so they keep their own names."""
    w = work / name
    w.mkdir()
    for m in members:
        m.rename(w / m.name)
    return w


def unwrap(w):
    for m in list(w.iterdir()):
        m.rename(pools_root / m.name)
    w.rmdir()


arch = work / 'arch'
arch.mkdir()
J4 = ['--jobs', '4']


def same(a, b):
    return sha(a) == sha(b)


def splice_case(case, tier, left, right, extract_check=False):
    """Pack left and right on their own, splice, split back, compare bytes."""
    note(f'{case} {tier}')
    a, b = arch / f'{case}-{tier}-a.sarc', arch / f'{case}-{tier}-b.sarc'
    for out, src, tag in ((a, left, 'a'), (b, right, 'b')):
        r = timed([cli, 'compress', src, '-o', out, '--tier', tier, *J4], f'{case}.{tier}.compress-{tag}',
                  case=case, tier=tier)
        check(r['exit'] == 0, f'{case} {tier} compress {tag}')
        if r['exit']:
            return
    emit(dict(kind='sizes', case=case, tier=tier, a_bytes=a.stat().st_size, b_bytes=b.stat().st_size))
    r = timed([cli, 'splice', a, b, '-o', arch / 'unused.sarc', '--check', '--json'], f'{case}.{tier}.check',
              case=case, tier=tier)
    check(r['exit'] == 0 and not (arch / 'unused.sarc').exists(), f'{case} {tier} check passes, writes nothing')
    r = timed([cli, 'splice', a, a, '-o', arch / 'unused.sarc', '--check', '--json'], f'{case}.{tier}.check-self',
              case=case, tier=tier)
    check(r['exit'] != 0 and not (arch / 'unused.sarc').exists(), f'{case} {tier} A + A refused')
    s = {}
    for tag, extra in (('j1', ['--jobs', '1']), ('j4', J4), ('budget', [*J4, '--memory-budget', str(BUDGET)])):
        s[tag] = arch / f'{case}-{tier}-s-{tag}.sarc'
        r = timed([cli, 'splice', a, b, '-o', s[tag], '--json', *extra], f'{case}.{tier}.splice-{tag}',
                  case=case, tier=tier)
        check(r['exit'] == 0, f'{case} {tier} splice {tag}')
        if r['exit']:
            return
    ref = s['j4']
    emit(dict(kind='sizes', case=case, tier=tier, spliced_bytes=ref.stat().st_size,
              spliced_sha256=sha(ref)))
    check(same(s['j1'], ref) and same(s['budget'], ref), f'{case} {tier} splice bytes independent of jobs / budget')
    for tag, gens, expect in (('g0', '0', a), ('g1', '1', b), ('g01', '0,1', ref)):
        out = arch / f'{case}-{tier}-split-{tag}.sarc'
        r = timed([cli, 'split', ref, '--generations', gens, '-o', out, '--json', *J4], f'{case}.{tier}.split-{tag}',
                  case=case, tier=tier)
        check(r['exit'] == 0 and same(out, expect), f'{case} {tier} split {gens} gives the input back')
        remove_owned(out)
    out = arch / f'{case}-{tier}-split-g1-j1.sarc'
    r = timed([cli, 'split', ref, '--generations', '1', '-o', out, '--jobs', '1'], f'{case}.{tier}.split-g1-j1',
              case=case, tier=tier)
    check(r['exit'] == 0 and same(out, b), f'{case} {tier} split 1 with one job')
    remove_owned(out)
    r = timed([cli, 'verify', ref, *J4], f'{case}.{tier}.verify', case=case, tier=tier)
    check(r['exit'] == 0, f'{case} {tier} verify spliced')
    g = arch / f'{case}-{tier}-appended.sarc'
    r = timed([cli, 'append', a, right, '-o', g, '--tier', tier, *J4], f'{case}.{tier}.append', case=case, tier=tier)
    check(r['exit'] == 0, f'{case} {tier} append')
    emit(dict(kind='sizes', case=case, tier=tier, appended_bytes=g.stat().st_size,
              appended_equals_spliced=same(g, ref)))
    if extract_check:
        note(f'{case} {tier} extract')
        dest = work / 'extracted'
        r = timed([cli, 'extract', ref, '-o', dest, *J4], f'{case}.{tier}.extract', case=case, tier=tier)
        ok = r['exit'] == 0
        files = [p for p in dest.rglob('*') if p.is_file()] if ok else []
        bad = 0
        for p in files:
            key = (pools_root.relative_to(target) / p.relative_to(dest)).as_posix()
            if key not in want or p.stat().st_size != want[key][0] or sha(p) != want[key][1]:
                bad += 1
        expected = sum(1 for k in want if k.startswith((pools_root.relative_to(target)).as_posix() + '/')
                       and k.split('/')[len(pools_root.relative_to(target).parts)] in pool_bytes)
        emit(dict(kind='extract', case=case, tier=tier, files=len(files), expected=expected, bad=bad))
        check(ok and bad == 0 and len(files) == expected, f'{case} {tier} extract matches the manifest')
        if dest.exists():
            remove_owned(dest)
    for p in [a, b, g, *s.values()]:
        remove_owned(p)


# 3. Pair.
by_name = {p.name: p for p in pools}
left = wrap('pair-a', [by_name['cargo']])
right = wrap('pair-b', [by_name['rustup']])
for tier in PAIR_TIERS:
    splice_case('pair', tier, left, right)
unwrap(left)
unwrap(right)

# 4. Halves of the whole tree, balanced by bytes (largest first, into the lighter half).
halves = ([], [])
weight = [0, 0]
for p in sorted(pools, key=lambda p: (-pool_bytes[p.name], p.name)):
    i = 0 if weight[0] <= weight[1] else 1
    halves[i].append(p)
    weight[i] += pool_bytes[p.name]
emit(dict(kind='halves', x=[p.name for p in halves[0]], y=[p.name for p in halves[1]], bytes=weight))
left = wrap('half-x', halves[0])
right = wrap('half-y', halves[1])
for tier in HALF_TIERS:
    splice_case('halves', tier, left, right, extract_check=(tier == 'medium'))
unwrap(left)
unwrap(right)

# 5. Generation limit.
note('limit')
tiny = work / 'tiny'
tiny.mkdir()
parts = []
for i in range(1025):
    d = tiny / f'in{i:04d}'
    d.mkdir()
    (d / f'f{i:04d}.txt').write_text(f'generation {i}\n')
    out = tiny / f'p{i:04d}.sarc'
    r = subprocess.run([str(cli), 'compress', str(d), '-o', str(out), '--tier', 'fastest'], env=env,
                       capture_output=True)
    if r.returncode:
        raise RuntimeError('tiny compress failed: ' + r.stdout.decode(errors='replace')[-300:])
    parts.append(out)
big = tiny / 'spliced-1024.sarc'
r = timed([cli, 'splice', *parts[:1024], '-o', big, '--json'], 'limit.splice-1024')
check(r['exit'] == 0, 'limit: 1024 generations spliced')
if r['exit'] == 0:
    r = timed([cli, 'verify', big], 'limit.verify-1024')
    check(r['exit'] == 0, 'limit: 1024 generations verify')
    odd = ','.join(str(i) for i in range(1, 1024, 2))
    r = timed([cli, 'split', big, '--generations', odd, '-o', tiny / 'odd.sarc'], 'limit.split-odd')
    check(r['exit'] == 0, 'limit: split 512 odd generations')
    r = timed([cli, 'split', tiny / 'odd.sarc', '--generations', '0', '-o', tiny / 'one.sarc'], 'limit.split-one')
    check(r['exit'] == 0 and same(tiny / 'one.sarc', parts[1]), 'limit: generation 1 of 1024 comes back byte for byte')
r = timed([cli, 'splice', *parts, '-o', tiny / 'unused.sarc', '--check', '--json'], 'limit.check-1025')
check(r['exit'] != 0 and not (tiny / 'unused.sarc').exists(), 'limit: 1025 generations refused')
remove_owned(tiny)
remove_owned(arch)
remove_owned(target)

emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
note('done')
print(json.dumps(dict(failures=failures, elapsed_s=round(time.monotonic() - started))))
sys.exit(1 if failures else 0)
