# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261214-review-followup-main-001: the two measurements the
2026-12-14 review left open.

    review_task.py         (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source-old.zip (git archive of c49fc69, the review's baseline),
source-new.zip (git archive of efdf2fb, all four review batches), review_task.py, task.sh.

1. Builds with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned), Release:
   old, new, and new with explicit hardening flags (hard). old and new must build with
   0 warnings; hard's warnings are recorded. hard runs the short CTest (solid.archive, cli.*,
   golden.*), since only its flags are new. Each binary's hardening properties are recorded
   (readelf), with the compiler's own defaults (-dM -E, -v).
2. Data: the cargo (A) and rustup (B) pools of dup-local-dev-r1, SHA-checked file by file.
3. R15 (decode memory budget counted without the LZMA2 dictionary): old and new each pack A and B
   at medium and smallest (bytes compared, for information); then, for each binary and tier,
   extract and verify A, and splice A + B, with --jobs 4, --jobs 4 --memory-budget 256 MiB and
   --jobs 1; three repetitions each, wall / CPU / peak RSS.
4. R25 (hardening flags): new and hard alternate (ABBA over four rounds) on compress A fastest and
   medium, extract A medium and verify A smallest, all --jobs 4. hard's archives must equal new's
   byte for byte (flags must not change output).

Pass conditions: the builds, hard's short CTest, every command's exit code, extract outputs equal
to the manifest, and the byte identities of step 4. Times and memory are measurements without
thresholds; each is one machine, a few repetitions.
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
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*)$'
BUDGET = 256 * MiB
REPS = 3
prefix = 'dup-local-dev-r1'
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean
HARD_C = ('-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection '
          '-fcf-protection=full -fPIE')
HARD_LD = '-pie -Wl,-z,relro -Wl,-z,now'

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
    return proc.returncode


def capture(argv):
    proc = subprocess.run(list(map(str, argv)), env=env, capture_output=True, text=True, errors='replace')
    return proc.stdout + proc.stderr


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
emit(dict(kind='inputs', **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()}))
if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
    raise ValueError('dev data differs from dup-local-dev-r1')

# 1. Builds.
if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
    raise ValueError('fixed dependency status changed')
gxx = prior / 'toolchain/usr/bin/g++-14'
gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
           if p.exists())
deps = prior / 'build/vcpkg_installed/x64-linux'
(results / 'compiler-defaults.txt').write_text(
    capture([gxx, '-v']) + '\n== -O2 -dM -E (hardening macros)\n' +
    '\n'.join(l for l in capture([gxx, '-O2', '-dM', '-E', '-x', 'c++', '/dev/null']).splitlines()
              if any(k in l for k in ('FORTIFY', 'SSP', 'PIE', 'PIC', 'CET'))))
bins = {}
for name, zip_name, flags in (('old', 'source-old.zip', None), ('new', 'source-new.zip', None),
                              ('hard', 'source-new.zip', (HARD_C, HARD_LD))):
    note('build ' + name)
    source = unzip(zip_name) if name != 'hard' else work / 'source-new'
    build = work / ('build-' + name)
    extra = [] if flags is None else ['-DCMAKE_C_FLAGS=' + flags[0], '-DCMAKE_CXX_FLAGS=' + flags[0],
                                      '-DCMAKE_EXE_LINKER_FLAGS=' + flags[1]]
    code = run(['cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=' + ('ON' if name == 'hard' else 'OFF'),
                '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
                '-DCMAKE_PREFIX_PATH=' + str(deps), *extra], 'configure-' + name)
    if code == 0:
        code = run(['cmake', '--build', build, '--parallel', str(os.cpu_count() or 4)], 'build-' + name)
    warnings = (results / ('build-' + name + '.log')).read_text(errors='replace').count('warning:') if code == 0 else None
    emit(dict(kind='build', name=name, exit=code, warnings=warnings))
    if name == 'hard':
        check(code == 0, 'hard build')
        if code == 0:
            note('ctest hard')
            check(run(['ctest', '--test-dir', build, '--output-on-failure', '--parallel', '1', '-R', SHORT_TESTS],
                      'ctest-hard', timeout=4 * 3600) == 0, 'hard short ctest')
    else:
        if code or warnings:
            raise ValueError(f'{name} build failed or has warnings; see build-{name}.log')
    if code == 0:
        cli = work / ('seedarc-' + name)
        shutil.copy2(build / 'cli/seedarc', cli)
        bins[name] = cli
        (results / ('readelf-' + name + '.txt')).write_text(capture(['readelf', '-h', '-l', '-d', '-W', cli]))
        syms = capture(['readelf', '-s', '-W', '--dyn-syms', cli])
        emit(dict(kind='hardening', name=name, sha256=sha(cli),
                  pie='Type:                              DYN' in (results / ('readelf-' + name + '.txt')).read_text()
                      or 'DYN (Position-Independent' in (results / ('readelf-' + name + '.txt')).read_text(),
                  relro='GNU_RELRO' in (results / ('readelf-' + name + '.txt')).read_text(),
                  bind_now='BIND_NOW' in (results / ('readelf-' + name + '.txt')).read_text()
                           or 'FLAGS_1' in (results / ('readelf-' + name + '.txt')).read_text()
                           and 'NOW' in (results / ('readelf-' + name + '.txt')).read_text(),
                  stack_chk='__stack_chk_fail' in syms,
                  fortified=sorted({s.split('@')[0].split()[-1] for s in syms.splitlines() if '_chk' in s})))
    remove_owned(build)
    if name in ('old', 'hard'):
        remove_owned(source)
emit(dict(kind='start', host='india', platform=platform.platform(), cpu_count=os.cpu_count(),
          affinity=len(os.sched_getaffinity(0)),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None),
          mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
          compiler=capture([gxx, '--version']).splitlines()[0], binaries=list(bins), budget=BUDGET, reps=REPS))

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
pool_a, pool_b = pools_root / 'cargo', pools_root / 'rustup'
if not pool_a.is_dir() or not pool_b.is_dir():
    raise ValueError('cargo / rustup pools missing')
files_a = {p.relative_to(pool_a).as_posix(): sha(p) for p in pool_a.rglob('*') if p.is_file()}
emit(dict(kind='pools', a_files=len(files_a), a_bytes=sum(p.stat().st_size for p in pool_a.rglob('*') if p.is_file()),
          b_bytes=sum(p.stat().st_size for p in pool_b.rglob('*') if p.is_file())))

arch = work / 'arch'
arch.mkdir()
J4 = ['--jobs', '4']
MODES = (('j4', J4), ('j4-budget', [*J4, '--memory-budget', str(BUDGET)]), ('j1', ['--jobs', '1']))


def extract_and_check(cli, archive, label, extra, **info):
    out = work / 'out'
    if out.exists():
        remove_owned(out)
    r = timed([cli, 'extract', archive, '-o', out, *extra], label, **info)
    ok = r['exit'] == 0
    if ok:
        got = {p.relative_to(out / 'cargo').as_posix(): sha(p) for p in (out / 'cargo').rglob('*') if p.is_file()} \
            if (out / 'cargo').is_dir() else {p.relative_to(out).as_posix(): sha(p) for p in out.rglob('*') if p.is_file()}
        ok = got == files_a
    if out.exists():
        remove_owned(out)
    return r, ok


# 3. R15: decode memory with and without a budget, old and new.
for name in ('old', 'new'):
    cli = bins[name]
    for tier in ('medium', 'smallest'):
        note(f'r15 {name} {tier}')
        a, b = arch / f'{name}-{tier}-a.sarc', arch / f'{name}-{tier}-b.sarc'
        for out, src, tag in ((a, pool_a, 'a'), (b, pool_b, 'b')):
            r = timed([cli, 'compress', src, '-o', out, '--tier', tier, *J4], f'r15.{name}.{tier}.compress-{tag}',
                      binary=name, tier=tier)
            check(r['exit'] == 0, f'r15 {name} {tier} compress {tag}')
        for mode, extra in MODES:
            for rep in range(REPS):
                info = dict(binary=name, tier=tier, mode=mode, rep=rep)
                r, ok = extract_and_check(cli, a, f'r15.{name}.{tier}.extract-{mode}', extra, **info)
                check(ok, f'r15 {name} {tier} extract {mode} rep {rep}')
                r = timed([cli, 'verify', a, *extra], f'r15.{name}.{tier}.verify-{mode}', **info)
                check(r['exit'] == 0, f'r15 {name} {tier} verify {mode} rep {rep}')
                s = arch / 'spliced.sarc'
                r = timed([cli, 'splice', a, b, '-o', s, *extra], f'r15.{name}.{tier}.splice-{mode}', **info)
                check(r['exit'] == 0, f'r15 {name} {tier} splice {mode} rep {rep}')
                remove_owned(s)
for tier in ('medium', 'smallest'):
    for tag in ('a', 'b'):
        emit(dict(kind='same-bytes', what=f'old vs new {tier} {tag}',
                  same=sha(arch / f'old-{tier}-{tag}.sarc') == sha(arch / f'new-{tier}-{tag}.sarc')))
for p in list(arch.iterdir()):
    if not p.name.startswith('new-'):
        remove_owned(p)

# 4. R25: hardening flags, new vs hard, ABBA.
if 'hard' in bins:
    order = ['new', 'hard', 'hard', 'new', 'new', 'hard', 'hard', 'new']
    for i, name in enumerate(order):
        note(f'r25 step {i} {name}')
        cli, info = bins[name], dict(binary=name, step=i)
        for tier in ('fastest', 'medium'):
            out = arch / f'r25-{name}-{tier}.sarc'
            if out.exists():
                remove_owned(out)
            r = timed([cli, 'compress', pool_a, '-o', out, '--tier', tier, *J4], f'r25.{name}.compress-{tier}',
                      tier=tier, **info)
            check(r['exit'] == 0, f'r25 {name} compress {tier} step {i}')
            ref = arch / f'new-{tier}-a.sarc' if tier == 'medium' else None
            if r['exit'] == 0 and ref is not None:
                check(sha(out) == sha(ref), f'r25 {name} compress {tier} equals new step {i}')
        for tier in ('fastest',):
            if (arch / 'r25-new-fastest.sarc').exists() and (arch / 'r25-hard-fastest.sarc').exists():
                check(sha(arch / 'r25-new-fastest.sarc') == sha(arch / 'r25-hard-fastest.sarc'),
                      f'r25 fastest new equals hard step {i}')
        r, ok = extract_and_check(cli, arch / 'new-medium-a.sarc', f'r25.{name}.extract-medium', J4, tier='medium', **info)
        check(ok, f'r25 {name} extract medium step {i}')
        r = timed([cli, 'verify', arch / 'new-smallest-a.sarc', *J4], f'r25.{name}.verify-smallest', tier='smallest', **info)
        check(r['exit'] == 0, f'r25 {name} verify smallest step {i}')
else:
    emit(dict(kind='skip', what='r25: the hardened build failed'))

note('done')
emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
(results / 'summary.json').write_text(json.dumps(dict(failures=failures, binaries=list(bins)), indent=1))
raise SystemExit(1 if failures else 0)
