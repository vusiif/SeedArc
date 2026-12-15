# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261214-review-followup-main-001, part 2: the generation
limit of splice on the server, after the fix of 20261214-splice-servers-main-001 (1024 one-file
archives failed with "cannot open the archive": every input stayed open, 1021 archives plus the
three standard streams hit the default 1024 descriptors; fab3b07 closes each input after its index
is read and reopens it to copy).

    limit_task.py          (run by task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (git archive of main 338cb97: the four review batches plus R29 and
R30), limit_task.py, task.sh.

1. Release build with the fixed toolchain of task 20261123T123105Z-d5596074 (never cleaned):
   0 warnings, short CTest (solid.archive, cli.*, golden.*).
2. 1025 one-file archives (fastest). Splice the first 1024 (accepted) with --jobs 1 and
   --jobs 4 (same bytes), and once more with the open-file limit lowered to 64 (same bytes: the
   splice must not need a descriptor per input); verify; split the 512 odd generations, then
   generation 0 of that, which must equal input 1 byte for byte; 1025 refused by --check and
   nothing written.

Pass conditions: the build, the short CTest, the acceptances, refusals and byte identities.
Times and memory are recorded as measurements.
"""
import hashlib
import json
import os
import platform
from pathlib import Path, PurePosixPath
import resource
import shutil
import subprocess
import sys
import time
import zipfile

work = Path(os.environ['TASK_WORK']).resolve()
results = Path(os.environ['TASK_RESULTS']).resolve()
started = time.monotonic()
MiB = 1 << 20
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
SHORT_TESTS = r'^(solid\.archive|cli\..*|golden\..*)$'
LOW_NOFILE = 64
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
        proc = subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=timeout)
    if proc.returncode:
        raise RuntimeError(label + ' failed; see ' + label + '.log')


def low_nofile():
    resource.setrlimit(resource.RLIMIT_NOFILE, (LOW_NOFILE, LOW_NOFILE))


def timed(argv, label, preexec=None, **info):
    """One process: wall, CPU, peak RSS (wait4), exit code, the tail of its output."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                            preexec_fn=preexec)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    row = dict(kind='run', label=label, argv=[Path(a).name if isinstance(a, Path) else str(a) for a in argv][:6],
               argc=len(argv), wall_s=round(time.monotonic() - t0, 3), user_s=round(usage.ru_utime, 3),
               sys_s=round(usage.ru_stime, 3), maxrss_bytes=usage.ru_maxrss * 1024,
               exit=os.waitstatus_to_exitcode(status), tail=out.decode(errors='replace')[-600:], **info)
    emit(row)
    return row


# 0. Inputs.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
emit(dict(kind='inputs', **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()},
          nofile=resource.getrlimit(resource.RLIMIT_NOFILE)))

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
          compiler=subprocess.run([str(gxx), '--version'], capture_output=True, text=True, env=env).stdout.splitlines()[0],
          cli_sha256=sha(cli), source_zip_sha256=sha(work / 'source.zip'), low_nofile=LOW_NOFILE))

# 2. Generation limit.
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
spliced = {}
for tag, extra, pre in (('j1', ['--jobs', '1'], None), ('j4', ['--jobs', '4'], None),
                        ('j4-nofile64', ['--jobs', '4'], low_nofile)):
    spliced[tag] = tiny / f'spliced-1024-{tag}.sarc'
    r = timed([cli, 'splice', *parts[:1024], '-o', spliced[tag], '--json', *extra], f'limit.splice-1024-{tag}',
              preexec=pre, mode=tag)
    check(r['exit'] == 0, f'limit: 1024 generations spliced ({tag})')
big = spliced['j4']
if all(p.exists() for p in spliced.values()):
    check(sha(spliced['j1']) == sha(big) and sha(spliced['j4-nofile64']) == sha(big),
          'limit: same bytes with 1 job, 4 jobs and 64 descriptors')
    emit(dict(kind='sizes', spliced_bytes=big.stat().st_size, spliced_sha256=sha(big)))
if big.exists():
    r = timed([cli, 'verify', big], 'limit.verify-1024')
    check(r['exit'] == 0, 'limit: 1024 generations verify')
    r = timed([cli, 'verify', big, '--jobs', '4'], 'limit.verify-1024-nofile64', preexec=low_nofile)
    check(r['exit'] == 0, 'limit: 1024 generations verify with 64 descriptors')
    odd = ','.join(str(i) for i in range(1, 1024, 2))
    r = timed([cli, 'split', big, '--generations', odd, '-o', tiny / 'odd.sarc'], 'limit.split-odd')
    check(r['exit'] == 0, 'limit: split 512 odd generations')
    r = timed([cli, 'split', tiny / 'odd.sarc', '--generations', '0', '-o', tiny / 'one.sarc'], 'limit.split-one')
    check(r['exit'] == 0 and (tiny / 'one.sarc').exists() and sha(tiny / 'one.sarc') == sha(parts[1]),
          'limit: generation 1 of 1024 comes back byte for byte')
r = timed([cli, 'splice', *parts, '-o', tiny / 'unused.sarc', '--check', '--json'], 'limit.check-1025')
check(r['exit'] != 0 and not (tiny / 'unused.sarc').exists(), 'limit: 1025 generations refused')
r = timed([cli, 'splice', *parts, '-o', tiny / 'unused.sarc', '--json'], 'limit.splice-1025')
check(r['exit'] != 0 and not (tiny / 'unused.sarc').exists(), 'limit: 1025 generations refused without --check')
remove_owned(tiny)

emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
note('done')
print(json.dumps(dict(failures=failures, elapsed_s=round(time.monotonic() - started))))
sys.exit(1 if failures else 0)
