# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261218-slim-lto-timing-main-001 (SLIM-004): does GCC LTO
change the Linux CLI's speed or memory? Adapted from 20261214-review-followup-main-001's
timing_task.py; only the two builds differ.

    lto_task.py            (run by lto_task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (git archive of 918dcd6), lto_task.py, lto_task.sh.

1. Builds the same source twice with the fixed toolchain of task 20261123T123105Z-d5596074
   (never cleaned), Release, research tools and tests off: 'old' = the default Release flags,
   'new' = the same plus -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON (GCC -flto; the vcpkg
   zstd / liblzma libraries are prebuilt and not LTO). Both must build with 0 warnings.
2. Data: the cargo (A) and rustup (B) pools of dup-local-dev-r1, SHA-checked file by file.
3. For REPS rounds, old and new alternate (old-new, new-old, old-new: ABBA), and each runs, for
   each tier smallest, smaller, medium, faster, fastest and each pool: compress --jobs 4, then
   extract --jobs 4 (output compared with the pool) and verify --jobs 4 of the archive it just
   made. Wall, CPU and peak RSS per command; sizes of every archive and of both binaries.

Pass conditions: both builds, every command's exit code, every extract equal to its pool, and
old's archive equal to new's byte for byte for each tier and pool (LTO must not change output).
Times and memory are measurements without thresholds: one machine, three rounds.
"""
import hashlib
import json
import os
import platform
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
TIERS = ('smallest', 'smaller', 'medium', 'faster', 'fastest')
REPS = int(os.environ.get('TIMING_REPS', '3'))
J4 = ['--jobs', '4']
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


def run(argv, label, timeout=3600):
    with (results / (label + '.log')).open('w') as stream:
        return subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout).returncode


def capture(argv):
    proc = subprocess.run(list(map(str, argv)), env=env, capture_output=True, text=True, errors='replace')
    return proc.stdout + proc.stderr


def timed(argv, label, **info):
    """One process: wall, CPU, peak RSS (wait4), exit code, the tail of its output."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    row = dict(kind='run', label=label, wall_s=round(time.monotonic() - t0, 3), user_s=round(usage.ru_utime, 3),
               sys_s=round(usage.ru_stime, 3), maxrss_bytes=usage.ru_maxrss * 1024,
               exit=os.waitstatus_to_exitcode(status), tail=out.decode(errors='replace')[-600:], **info)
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


def tree_hashes(root):
    return {p.relative_to(root).as_posix(): sha(p) for p in root.rglob('*') if p.is_file()}


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
emit(dict(kind='inputs', reps=REPS, **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()}))
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')

# 1. Builds.
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
deps = prior / 'build/vcpkg_installed/x64-linux'
bins = {}
source = unzip('source.zip')
for name, extra in (('old', []), ('new', ['-DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON'])):
    note('build ' + name)
    build = work / ('build-' + name)
    code = run(['cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=OFF',
                '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
                '-DCMAKE_PREFIX_PATH=' + str(deps), *extra], 'configure-' + name)
    if code == 0:
        code = run(['cmake', '--build', build, '--parallel', str(os.cpu_count() or 4)], 'build-' + name)
    # lto-wrapper's "using serial compilation of N LTRANS jobs" (plain -flto without =auto or a
    # jobserver) is a note about how the link step runs, not about the code; it is counted
    # apart (first run 20261218T143526Z-68750d7f stopped on it).
    lines = (results / ('build-' + name + '.log')).read_text(errors='replace').splitlines() if code == 0 else []
    serial = [l for l in lines if 'lto-wrapper: warning: using serial compilation' in l]
    warnings = sum(l.count('warning:') for l in lines if l not in serial) if code == 0 else None
    emit(dict(kind='build', name=name, exit=code, warnings=warnings, lto_serial_notes=len(serial)))
    if code or warnings:
        raise ValueError(f'{name} build failed or has warnings; see build-{name}.log')
    cli = work / ('seedarc-' + name)
    shutil.copy2(build / 'cli/seedarc', cli)
    bins[name] = cli
    stripped = work / ('seedarc-' + name + '-stripped')
    shutil.copy2(cli, stripped)
    strip_code = run(['strip', stripped], 'strip-' + name)
    emit(dict(kind='binary', name=name, sha256=sha(cli), bytes=cli.stat().st_size,
              stripped_bytes=stripped.stat().st_size if strip_code == 0 else None,
              flags=capture(['grep', '-E', '^CMAKE_(CXX_FLAGS_RELEASE|INTERPROCEDURAL_OPTIMIZATION_RELEASE|CXX_COMPILER_AR)',
                             build / 'CMakeCache.txt'])))
    remove_owned(stripped)
    remove_owned(build)
remove_owned(source)
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=capture([gxx, '--version']).splitlines()[0], tiers=TIERS))

# 2. Data.
note('unpack')
manifest = {}
for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
    name, size, digest = line.split('\t')
    manifest[name] = (int(size), digest)
target = work / 'data'
target.mkdir()
with subprocess.Popen([shutil.which('zstd'), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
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
pools = {'a': pools_root / 'cargo', 'b': pools_root / 'rustup'}
if not all(p.is_dir() for p in pools.values()):
    raise ValueError('cargo / rustup pools missing')
expected = {tag: tree_hashes(p) for tag, p in pools.items()}
emit(dict(kind='pools', **{f'{tag}_files': len(h) for tag, h in expected.items()},
          **{f'{tag}_bytes': sum(f.stat().st_size for f in p.rglob('*') if f.is_file()) for tag, p in pools.items()}))

# 3. ABBA rounds.
arch = work / 'arch'
arch.mkdir()
out = work / 'out'
digests = {}  # (tier, pool) -> {binary: sha}
order = [n for r in range(REPS) for n in (('old', 'new') if r % 2 == 0 else ('new', 'old'))]
for step, name in enumerate(order):
    cli, rep = bins[name], step // 2
    for tier in TIERS:
        note(f'round {rep} {name} {tier}')
        for tag, pool in pools.items():
            info = dict(binary=name, tier=tier, pool=tag, rep=rep, step=step)
            a = arch / f'{name}-{tier}-{tag}.sarc'
            if a.exists():
                remove_owned(a)
            r = timed([cli, 'compress', pool, '-o', a, '--tier', tier, *J4], 'compress', **info)
            check(r['exit'] == 0, f'{name} {tier} {tag} compress round {rep}')
            if r['exit'] != 0:
                continue
            emit(dict(kind='size', archive_bytes=a.stat().st_size, **info))
            digest = sha(a)
            seen = digests.setdefault((tier, tag), {})
            if name in seen:
                check(seen[name] == digest, f'{name} {tier} {tag} same bytes every round')
            seen[name] = digest
            if out.exists():
                remove_owned(out)
            r = timed([cli, 'extract', a, '-o', out, *J4], 'extract', **info)
            root = out / pool.name if (out / pool.name).is_dir() else out
            check(r['exit'] == 0 and tree_hashes(root) == expected[tag], f'{name} {tier} {tag} extract round {rep}')
            remove_owned(out)
            r = timed([cli, 'verify', a, *J4], 'verify', **info)
            check(r['exit'] == 0, f'{name} {tier} {tag} verify round {rep}')
for (tier, tag), by in sorted(digests.items()):
    check(len(by) == 2 and by['old'] == by['new'], f'old and new {tier} {tag} archives equal')

note('done')
emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
(results / 'summary.json').write_text(json.dumps(dict(failures=failures), indent=1))
raise SystemExit(1 if failures else 0)
