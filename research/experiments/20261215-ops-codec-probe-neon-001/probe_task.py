# SPDX-License-Identifier: GPL-3.0-or-later
"""India task for research/experiments/20261215-ops-codec-probe-neon-001
(offline-param-search Route B: out-of-space LZMA2 SDK parameters lc/lp/pb, fb/mc, hc4/hc5).

    probe_task.py          (run by probe_task.sh with TASK_WORK / TASK_RESULTS set)

Inputs in TASK_WORK: source.zip (git archive of main), codec_probe.cpp, probe_task.py, probe_task.sh
(and optionally extra_trees/<name>/ if an approved public extra tree is staged).
"""
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import shutil
import subprocess
import tarfile
import time
import urllib.request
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
JOBS = '4'
QUICK = os.environ.get('OPS_QUICK') == '1'

POOLS = {
    'cargo': 'dup-local-dev-r1/cargo',
    'rustup': 'dup-local-dev-r1/rustup',
    'native-bin': 'append-r1-dev/native-bin',
    'silesia': 'append-r1-dev/silesia',
    'wiki-text': 'append-r1-dev/wiki-text',
}
MIX_BYTES = 128 * MiB
MIXES = {
    'mix-bin': {'rustup': 50, 'native-bin': 30, 'cargo': 20},
}
LARGE_TREES = ('cargo', 'rustup', 'mix-bin')

PUBLIC_ZH_POOLS = [
    dict(
        name='zh-docs',
        repo='python/python-docs-zh-cn',
        commit='f2c15589cd7a',
        license='CC0-1.0',
        suffix='.po',
        cap_bytes=None,
    ),
    dict(
        name='zh-json',
        repo='chinese-poetry/chinese-poetry',
        commit='b8594f81a897',
        license='MIT',
        suffix='.json',
        cap_bytes=48 * MiB,
    ),
]

# Sub-experiment A: (lc, lp, pb) on medium (frame-32MiB, dict-64MiB, fb=273, mc=512).
PART_A = [
    dict(name=f'lc{lc}_lp{lp}_pb{pb}', frame_mib=32, dict_mib=64,
         lc=lc, lp=lp, pb=pb, algo=1, bt=1, hb=4, fb=273, mc=512)
    for (lc, lp, pb) in [
        (3, 0, 2),  # baseline (exact SeedArc default)
        (3, 0, 0),
        (4, 0, 0),
        (4, 0, 2),
        (3, 0, 1),
        (2, 1, 2),
        (2, 2, 2),
        (1, 2, 2),
        (0, 4, 2),
    ]
]

# Sub-experiment B: fb x mc + hc4/hc5 on medium (frame-32MiB, dict-64MiB, lc=3, lp=0, pb=2), 2 reps.
PART_B = [
    dict(name=f'bt4_fb{fb}_mc{mc}', frame_mib=32, dict_mib=64,
         lc=3, lp=0, pb=2, algo=1, bt=1, hb=4, fb=fb, mc=mc)
    for (fb, mc) in [
        (32, 32),
        (64, 32),
        (64, 48),    # exact lzma2-9-sdk
        (64, 128),
        (128, 48),
        (128, 64),
        (128, 128),
        (128, 256),
        (273, 64),
        (273, 128),
        (273, 256),
        (273, 512),  # exact lzma2-9e-sdk (medium)
    ]
] + [
    dict(name='hc4_fb64_mc32', frame_mib=32, dict_mib=64,
         lc=3, lp=0, pb=2, algo=0, bt=0, hb=4, fb=64, mc=32),
    dict(name='hc5_fb64_mc32', frame_mib=32, dict_mib=64,
         lc=3, lp=0, pb=2, algo=0, bt=0, hb=5, fb=64, mc=32),
]

# Sub-experiment C: fb x mc on smaller (frame-256MiB, dict-128MiB, lc=3, lp=0, pb=2), 2 reps.
PART_C = [
    dict(name=f's_bt4_fb{fb}_mc{mc}', frame_mib=256, dict_mib=128,
         lc=3, lp=0, pb=2, algo=1, bt=1, hb=4, fb=fb, mc=mc)
    for (fb, mc) in [
        (64, 48),    # exact level 9
        (64, 128),
        (128, 64),
        (128, 128),
        (128, 256),
        (273, 128),
        (273, 512),  # exact smaller (9e)
    ]
]

if QUICK:
    PART_A = PART_A[:3]
    PART_B = [PART_B[2], PART_B[6], PART_B[11], PART_B[12], PART_B[13]]
    PART_C = [PART_C[0], PART_C[-1]]

env = os.environ.copy()
env['LC_ALL'] = 'C.UTF-8'
if not QUICK:
    env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
               LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))

raw = open(results / 'raw.jsonl', 'a', encoding='utf-8')
failures = []


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def note(phase):
    (results / 'progress.json').write_text(
        json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))),
        encoding='utf-8',
    )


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


def run_logged(argv, label, timeout=3600):
    with (results / (label + '.log')).open('w', encoding='utf-8') as stream:
        return subprocess.run(list(map(str, argv)), env=env, stdout=stream, stderr=subprocess.STDOUT,
                              timeout=timeout).returncode


def timed(argv, timeout=3600):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    out, err = proc.communicate(timeout=timeout)
    # Use Popen + wait4 style via resource? On Linux wait4 gives exact child maxrss; run manually:
    return out, err, proc.returncode, round(time.monotonic() - t0, 4)


def timed_wait4(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    out = proc.stdout.read()
    err = proc.stderr.read()
    _, status, usage = os.wait4(proc.pid, 0)
    return dict(
        wall_s=round(time.monotonic() - t0, 4),
        user_s=round(usage.ru_utime, 4),
        sys_s=round(usage.ru_stime, 4),
        maxrss_bytes=usage.ru_maxrss * 1024,
        exit=os.waitstatus_to_exitcode(status),
        stdout=out.decode(errors='replace'),
        stderr=err.decode(errors='replace')[-600:],
    )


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
inputs.mkdir(exist_ok=True)
for p in work.iterdir():
    if p.is_file() and not p.name.endswith('.zip'):
        shutil.copyfile(p, inputs / p.name)
emit(dict(kind='inputs', quick=QUICK, **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()}))

if QUICK:
    probe_bin = Path(os.environ['OPS_PROBE_BIN'])
    data_root = Path(os.environ['OPS_DATA'])
else:
    if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
        raise ValueError('dev data differs from dev040')
    if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
        raise ValueError('fixed dependency status changed')
    gxx = prior / 'toolchain/usr/bin/g++-14'
    gcc = next(p for p in [prior / 'toolchain/usr/bin/gcc-14', prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14']
               if p.exists())
    vcpkg_root = prior / 'build/vcpkg_installed/x64-linux'

    note('build')
    source = unzip('source.zip')
    build = work / 'build'
    code = run_logged([
        'cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=OFF',
        '-DCMAKE_CXX_COMPILER=' + str(gxx), '-DCMAKE_C_COMPILER=' + str(gcc),
        '-DCMAKE_PREFIX_PATH=' + str(vcpkg_root),
    ], 'configure')
    if code == 0:
        code = run_logged(['cmake', '--build', build, '--target', 'libseedarc', '--parallel',
                           str(os.cpu_count() or 4)], 'build')
    lib_warnings = (results / 'build.log').read_text(errors='replace').count('warning:') if code == 0 else None
    emit(dict(kind='build_core', exit=code, warnings=lib_warnings))
    if code or lib_warnings:
        raise ValueError('core build failed or has warnings')

    libseedarc_a = build / 'core/liblibseedarc.a'
    libsdk_a = build / 'core/libseedarc_lzma_sdk_c.a'
    if not libseedarc_a.is_file() or not libsdk_a.is_file():
        raise FileNotFoundError(f'missing built libs: {libseedarc_a}, {libsdk_a}')
    liblzma_a = vcpkg_root / 'lib/liblzma.a'
    libzstd_a = vcpkg_root / 'lib/libzstd.a'
    probe_bin = work / 'ops_codec_probe'
    probe_code = run_logged([
        gxx, '-std=c++23', '-O3', '-DNDEBUG', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
        '-I' + str(source / 'core/include'),
        '-I' + str(source / 'core'),
        '-I' + str(build / 'core/generated'),
        '-isystem', str(source / 'third_party/lzma-sdk/C'),
        '-isystem', str(vcpkg_root / 'include'),
        str(work / 'codec_probe.cpp'),
        str(libseedarc_a), str(libsdk_a), str(liblzma_a), str(libzstd_a),
        '-pthread', '-o', str(probe_bin),
    ], 'build_probe')
    probe_warnings = (results / 'build_probe.log').read_text(errors='replace').count('warning:') if probe_code == 0 else None
    emit(dict(kind='build_probe', exit=probe_code, warnings=probe_warnings))
    if probe_code or probe_warnings:
        raise ValueError('probe build failed or has warnings')

    remove_owned(build)
    remove_owned(source)

    # 1. Data unpack & SHA check.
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

emit(dict(
    kind='start',
    host=platform.node(),
    platform=platform.platform(),
    cpu_count=os.cpu_count(),
    cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                    if l.startswith('model name')), None) if Path('/proc/cpuinfo').exists() else None,
    probe_sha256=sha(probe_bin),
))

# 2. Trees.
note('trees')
trees_root = work / 'trees'
trees_root.mkdir()
trees = []
for name, rel in POOLS.items():
    t = trees_root / name
    shutil.copytree(data_root / rel, t, copy_function=os.link)
    trees.append(t)

mix_bytes = 2 * MiB if QUICK else MIX_BYTES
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

extra_root = work / 'extra_trees'
if extra_root.is_dir():
    for d in sorted(p for p in extra_root.iterdir() if p.is_dir()):
        trees.append(d)

if not QUICK:
    dl_dir = work / 'dl'
    dl_dir.mkdir(exist_ok=True)
    for spec in PUBLIC_ZH_POOLS:
        note(f"fetch {spec['name']}")
        url = f"https://codeload.github.com/{spec['repo']}/tar.gz/{spec['commit']}"
        tgz = dl_dir / f"{spec['name']}.tar.gz"
        t0 = time.monotonic()
        req = urllib.request.Request(url, headers={'User-Agent': 'SeedArc-research'})
        with urllib.request.urlopen(req, timeout=180) as resp, tgz.open('wb') as out_f:
            shutil.copyfileobj(resp, out_f, length=MiB)
        dl_s = round(time.monotonic() - t0, 3)
        tgz_bytes = tgz.stat().st_size
        tgz_sha = sha(tgz)

        dest_tree = trees_root / spec['name']
        dest_tree.mkdir()
        candidates = []
        with tarfile.open(tgz, 'r:gz') as tf:
            for m in tf.getmembers():
                if not m.isfile() or m.size <= 0:
                    continue
                parts = PurePosixPath(m.name).parts
                if len(parts) < 2 or '..' in parts or parts[0].startswith('/'):
                    continue
                rel = PurePosixPath(*parts[1:]).as_posix()
                if not rel.lower().endswith(spec['suffix']):
                    continue
                candidates.append((hashlib.sha256(('ops-zh-r0:' + rel).encode()).hexdigest(), rel, m))
            candidates.sort(key=lambda x: (x[0], x[1]))
            total_b = 0
            cap = spec['cap_bytes']
            manifest_lines = []
            for _, rel, m in candidates:
                if cap is not None and total_b + m.size > cap:
                    continue
                out_p = dest_tree / rel
                out_p.parent.mkdir(parents=True, exist_ok=True)
                with tf.extractfile(m) as src_f, out_p.open('wb') as dst_f:
                    data = src_f.read()
                    dst_f.write(data)
                os.utime(out_p, (0, 0))
                fsha = hashlib.sha256(data).hexdigest()
                manifest_lines.append(f'{rel}\t{len(data)}\t{fsha}\n')
                total_b += len(data)
        remove_owned(tgz)
        manifest_text = ''.join(sorted(manifest_lines)).encode('utf-8')
        msha = hashlib.sha256(manifest_text).hexdigest()
        (results / f"{spec['name']}.manifest.tsv").write_bytes(manifest_text)
        emit(dict(
            kind='public_pool',
            tree=spec['name'],
            repo=spec['repo'],
            commit=spec['commit'],
            license=spec['license'],
            tarball_bytes=tgz_bytes,
            tarball_sha256=tgz_sha,
            download_s=dl_s,
            files=len(manifest_lines),
            bytes=total_b,
            manifest_sha256=msha,
        ))
        trees.append(dest_tree)
    remove_owned(dl_dir)

for t in trees:
    files = [p for p in t.rglob('*') if p.is_file()]
    emit(dict(kind='tree', tree=t.name, files=len(files), bytes=sum(p.stat().st_size for p in files)))

# 3. Byte-identity self-check vs product codec::compress_lzma2_sdk.
note('self_check')
sc_tree = next((t for t in trees if t.name == 'native-bin'), trees[0])
sc = timed_wait4([probe_bin, sc_tree, '--self-check', '--jobs', JOBS])
sc_rows = []
if sc['exit'] == 0:
    for line in sc['stdout'].splitlines():
        if line.strip():
            sc_rows.append(json.loads(line))
emit(dict(kind='self_check', tree=sc_tree.name, exit=sc['exit'], wall_s=sc['wall_s'],
          cases=sc_rows, stderr=sc['stderr']))
if sc['exit'] != 0 or len(sc_rows) != 3 or not all(r.get('ok') for r in sc_rows):
    raise RuntimeError('self-check failed: ' + sc['stderr'])


def evaluate(tree, part, cfg, rep=0):
    argv = [
        probe_bin, tree,
        '--frame-mib', str(cfg['frame_mib']),
        '--dict-mib', str(cfg['dict_mib']),
        '--lc', str(cfg['lc']),
        '--lp', str(cfg['lp']),
        '--pb', str(cfg['pb']),
        '--algo', str(cfg['algo']),
        '--bt', str(cfg['bt']),
        '--hb', str(cfg['hb']),
        '--fb', str(cfg['fb']),
        '--mc', str(cfg['mc']),
        '--x86', '1',
        '--dedup', '1',
        '--jobs', JOBS,
        '--label', f"{part}:{tree.name}:{cfg['name']}:r{rep}",
    ]
    res = timed_wait4(argv)
    probe_out = None
    if res['exit'] == 0:
        lines = [l for l in res['stdout'].splitlines() if l.strip()]
        if lines:
            try:
                probe_out = json.loads(lines[-1])
            except json.JSONDecodeError:
                probe_out = None
    ok = res['exit'] == 0 and isinstance(probe_out, dict) and probe_out.get('ok') is True
    if not ok:
        failures.append(f"{part} {tree.name} {cfg['name']} r{rep} exit={res['exit']}")
    emit(dict(
        kind='eval',
        part=part,
        tree=tree.name,
        config=cfg['name'],
        params=cfg,
        rep=rep,
        probe=probe_out,
        proc=dict(
            wall_s=res['wall_s'],
            user_s=res['user_s'],
            sys_s=res['sys_s'],
            maxrss_bytes=res['maxrss_bytes'],
            exit=res['exit'],
            stderr=res['stderr'],
        ),
    ))


# 4. Sub-experiment A: (lc, lp, pb) on all trees (1 rep).
for t in trees:
    for cfg in PART_A:
        note(f"A {t.name} {cfg['name']}")
        evaluate(t, 'A', cfg, rep=0)

# 5. Sub-experiment B: fb x mc + hc4/hc5 on all trees (2 reps).
for t in trees:
    for cfg in PART_B:
        for rep in range(2):
            note(f"B {t.name} {cfg['name']} r{rep}")
            evaluate(t, 'B', cfg, rep=rep)

# 6. Sub-experiment C: fb x mc on smaller (frame-256MiB, dict-128MiB) on large trees (2 reps).
large = [t for t in trees if t.name in LARGE_TREES]
for t in large:
    for cfg in PART_C:
        for rep in range(2):
            note(f"C {t.name} {cfg['name']} r{rep}")
            evaluate(t, 'C', cfg, rep=rep)

note('done')
emit(dict(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started)))
(results / 'summary.json').write_text(json.dumps(dict(failures=failures), indent=1), encoding='utf-8')
raise SystemExit(1 if failures else 0)
