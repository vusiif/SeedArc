# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261215-ops-headroom-main-001 (offline-param-search-r0,
first round): how far are the current tier rules from the best recipe found by search, on pure
and mixed trees of the dev data?

    ops_task.py            (run by ops_task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (git archive of main), ops_task.py, ops_task.sh.

1. Builds the CLI with the fixed toolchain of task 20261123T123105Z-d5596074, Release, 0 warnings.
2. Unpacks dev040 (dup-local-dev-r1 and append-r1-dev), SHA-checked file by file, and builds the
   trees: seven pure pools, and three mixes of 128 MiB with fixed byte shares (MIXES); files are
   taken per pool in the order of sha256("ops-r0:" + path) while they fit in the pool's quota.
3. Part S (bytes, around smallest): the smallest recipe, its one-factor neighbours (NEIGHBOURS),
   then the combination of the best improving value of every factor and its leave-one-out
   variants. Dictionary 512 MiB is left out: no tree is larger than 256 MiB, and its encoder
   needs more memory than the machine has.
4. Part P (bytes and time, the other tiers): the points of PARETO, two runs each (the smaller
   wall time is kept), all --jobs 4.
Every archive is verified with `seedarc verify` and then deleted; the run records bytes, wall,
CPU, peak RSS. Pass conditions: the build, every compress and verify. The headroom figures and
their thresholds are computed afterwards by analyze.py, as written in record.md beforehand.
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
prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'  # fixed toolchain, never clean
J4 = ['--jobs', '4']
QUICK = os.environ.get('OPS_QUICK') == '1'  # local smoke test: tiny trees, few candidates

POOLS = {  # name -> directory inside the unpacked tar
    'cargo': 'dup-local-dev-r1/cargo', 'rustup': 'dup-local-dev-r1/rustup', 'npm': 'dup-local-dev-r1/npm',
    'linux-src': 'append-r1-dev/linux-src', 'native-bin': 'append-r1-dev/native-bin',
    'silesia': 'append-r1-dev/silesia', 'wiki-text': 'append-r1-dev/wiki-text',
}
MIX_BYTES = 128 * MiB
MIXES = {
    'mix-text': {'cargo': 50, 'wiki-text': 25, 'linux-src': 25},
    'mix-bin': {'rustup': 50, 'native-bin': 30, 'cargo': 20},
    'mix-all': {'cargo': 25, 'rustup': 25, 'silesia': 20, 'native-bin': 15, 'wiki-text': 15},
}

SMALLEST = dict(codec='lzma2-9e', dict='-dict256MiB', enc='-sdk', plan='g1-r0', frame='whole', dedup=True, x86=True)
NEIGHBOURS = [('dict', ''), ('dict', '-dict128MiB'), ('frame', '256MiB'), ('frame', '64MiB'),
              ('dedup', False), ('x86', False), ('enc', '')] + \
             [('plan', f'g{k}-r{r}') for k in (2, 4, 8) for r in range(4)]
PARETO = (['solid/zstd-%d/g1-r0/frame-32MiB/dedup/x86' % lv for lv in (1, 3, 6, 9, 12, 15, 17, 19)] +
          ['solid/lzma2-%s-sdk/g1-r0/frame-32MiB/dedup/x86' % lv for lv in ('1', '3', '5', '7', '9', '9e')] +
          ['solid/zstd-3/g1-r0/frame-16MiB/dedup/x86', 'solid/zstd-3/g1-r0/frame-128MiB/dedup/x86',
           'solid/zstd-15/g1-r0/frame-16MiB/dedup/x86', 'solid/zstd-15/g1-r0/frame-128MiB/dedup/x86',
           'solid/lzma2-9e-sdk/g1-r0/frame-16MiB/dedup/x86', 'solid/lzma2-9e-sdk/g1-r0/frame-128MiB/dedup/x86',
           'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86'])
TIER_POINTS = {'smaller': 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',
               'medium': 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
               'faster': 'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
               'fastest': 'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86'}
if QUICK:
    NEIGHBOURS = NEIGHBOURS[:3] + [('plan', 'g2-r2')]
    PARETO = PARETO[:2] + [TIER_POINTS['medium']]

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
if not QUICK:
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


def timed(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    return dict(wall_s=round(time.monotonic() - t0, 3), user_s=round(usage.ru_utime, 3),
                sys_s=round(usage.ru_stime, 3), maxrss_bytes=usage.ru_maxrss * 1024,
                exit=os.waitstatus_to_exitcode(status), tail=out.decode(errors='replace')[-400:])


def recipe_text(r):
    return (f"solid/{r['codec']}{r['dict']}{r['enc']}/{r['plan']}/frame-{r['frame']}"
            + ('/dedup' if r['dedup'] else '') + ('/x86' if r['x86'] else ''))


cli = None
arch = work / 'arch.sarc'


def evaluate(tree, recipe, part, **info):
    """Compress, verify, delete; one raw row. Returns bytes or None."""
    if arch.exists():
        remove_owned(arch)
    c = timed([cli, 'compress', tree, '-o', arch, '--recipe', recipe, *J4])
    row = dict(kind='eval', part=part, tree=tree.name, recipe=recipe, **info,
               compress=c, bytes=arch.stat().st_size if c['exit'] == 0 and arch.exists() else None)
    if row['bytes'] is not None:
        v = timed([cli, 'verify', arch, *J4])
        row['verify_exit'] = v['exit']
        if v['exit'] != 0:
            failures.append(f'verify {tree.name} {recipe}')
    else:
        failures.append(f'compress {tree.name} {recipe}')
    emit(row)
    if arch.exists():
        remove_owned(arch)
    return row['bytes'] if row.get('verify_exit') == 0 else None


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


# 0. Inputs and build.
inputs = results / 'inputs'
inputs.mkdir()
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
emit(dict(kind='inputs', quick=QUICK, **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()}))
if QUICK:
    cli = Path(os.environ['OPS_CLI'])
    data_root = Path(os.environ['OPS_DATA'])
else:
    if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
        raise ValueError('dev data differs from dev040')
    if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
        raise ValueError('fixed dependency status changed')
    gxx = prior / 'toolchain/usr/bin/g++-14'
    gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
               if p.exists())
    note('build')
    source = unzip('source.zip')
    build = work / 'build'
    code = run(['cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=OFF', '-DCMAKE_CXX_COMPILER=' + str(gxx),
                '-DCMAKE_C_COMPILER=' + str(gcc), '-DCMAKE_PREFIX_PATH=' + str(prior / 'build/vcpkg_installed/x64-linux')],
               'configure')
    if code == 0:
        code = run(['cmake', '--build', build, '--parallel', str(os.cpu_count() or 4)], 'build')
    warnings = (results / 'build.log').read_text(errors='replace').count('warning:') if code == 0 else None
    emit(dict(kind='build', exit=code, warnings=warnings))
    if code or warnings:
        raise ValueError('build failed or has warnings')
    cli = work / 'seedarc'
    shutil.copy2(build / 'cli/seedarc', cli)
    remove_owned(build)
    remove_owned(source)
    # 1. Data.
    note('unpack')
    manifest = {}
    for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
        name, size, digest = line.split('\t')
        manifest[name] = (int(size), digest)
    data_root = work / 'data'
    data_root.mkdir()
    with subprocess.Popen([shutil.which('zstd'), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                          stdout=subprocess.PIPE, env=env) as dz:
        proc = subprocess.run(['tar', '-x', '-C', str(data_root), '--no-same-owner', '--', *sorted(set(POOLS.values()))],
                              stdin=dz.stdout, env=env)
        dz.stdout.close()
    if proc.returncode or dz.returncode:
        raise RuntimeError('unpack failed')
    want = {k: v for k, v in manifest.items() if any(k.startswith(d + '/') for d in POOLS.values())}
    got = [p for p in data_root.rglob('*') if p.is_file()]
    if len(got) != len(want):
        raise ValueError(f'{len(got)} files, manifest {len(want)}')
    for p in got:
        rel = p.relative_to(data_root).as_posix()
        if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
            raise ValueError('unpacked file differs: ' + rel)
emit(dict(kind='start', host=platform.node(), platform=platform.platform(), cpu_count=os.cpu_count(),
          cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                          if l.startswith('model name')), None) if Path('/proc/cpuinfo').exists() else None,
          cli_sha256=sha(cli)))

# 2. Trees.
note('trees')
trees_root = work / 'trees'
trees_root.mkdir()
trees = []
for name, rel in POOLS.items():
    t = trees_root / name
    shutil.copytree(data_root / rel, t, copy_function=os.link)  # hard links, no extra space
    trees.append(t)
mix_bytes = 4 * MiB if QUICK else MIX_BYTES
for name, shares in MIXES.items():
    t = trees_root / name
    taken = {}
    for pool, share in shares.items():
        quota, total = mix_bytes * share // 100, 0
        base = data_root / POOLS[pool]
        files = sorted((p for p in base.rglob('*') if p.is_file()),
                       key=lambda p: hashlib.sha256(('ops-r0:' + p.relative_to(data_root).as_posix()).encode()).hexdigest())
        for p in files:
            size = p.stat().st_size
            if total + size <= quota:
                dest = t / pool / p.relative_to(base)
                dest.parent.mkdir(parents=True, exist_ok=True)
                os.link(p, dest)
                total += size
        taken[pool] = total
    emit(dict(kind='mix', tree=name, shares=shares, taken_bytes=taken))
    trees.append(t)
for t in trees:
    files = [p for p in t.rglob('*') if p.is_file()]
    emit(dict(kind='tree', tree=t.name, files=len(files), bytes=sum(p.stat().st_size for p in files)))

# 3. Part S.
for t in trees:
    base = dict(SMALLEST)
    note(f'S {t.name} base')
    best_bytes = evaluate(t, recipe_text(base), 'S', role='base')
    by_factor = {}
    for factor, value in NEIGHBOURS:
        note(f'S {t.name} {factor}={value}')
        r = dict(base, **{factor: value})
        b = evaluate(t, recipe_text(r), 'S', role='neighbour', factor=factor, value=value)
        if b is not None and best_bytes is not None and b < best_bytes:
            if factor not in by_factor or b < by_factor[factor][1]:
                by_factor[factor] = (value, b)
    if by_factor:
        combo = dict(base, **{f: v for f, (v, _) in by_factor.items()})
        note(f'S {t.name} combo')
        evaluate(t, recipe_text(combo), 'S', role='combo', factors=sorted(by_factor))
        if len(by_factor) >= 2:
            for f in sorted(by_factor):
                r = dict(combo, **{f: base[f]})
                evaluate(t, recipe_text(r), 'S', role='leave-one-out', left_out=f)

# 4. Part P.
for t in trees:
    for recipe in PARETO:
        for rep in range(2):
            note(f'P {t.name} {recipe} {rep}')
            evaluate(t, recipe, 'P', rep=rep)

note('done')
emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
(results / 'summary.json').write_text(json.dumps(dict(failures=failures), indent=1))
raise SystemExit(1 if failures else 0)
