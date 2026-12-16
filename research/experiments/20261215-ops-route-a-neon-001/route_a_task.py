# SPDX-License-Identifier: GPL-3.0-or-later
"""Unified runner for research/experiments/20261215-ops-route-a-neon-001
(Route A: incompressible crossover p*, 30-tree multi-composition grid, dual-server parallel sweep,
and cheap feature extraction).

    python3 -I -B route_a_task.py --role in1|us2

Inputs in TASK_WORK: source.zip, route_a_task.py, extract_tree_features.py, task_<role>.sh.
- role=in1: fixed GCC 14 toolchain, 16 core Pareto recipes x 2 reps (--jobs 4) + tree features.
- role=us2: native GCC 14 + ~/seedarc-env, 2 overlap anchors + 12 extra pure-byte recipes x 1 rep
  (--jobs 2 for frame<=64MiB, --jobs 1 for frame>=128MiB to stay within 1.9 GiB RAM).
Every tree file has mtime set to 0 so archive SHA256 matches byte-for-byte between in1 and us2.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import platform
import random
import shutil
import subprocess
import tarfile
import time
import urllib.request
import zipfile
import zlib

MiB = 1 << 20
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'

DEV040_POOLS = {
    'cargo': 'dup-local-dev-r1/cargo',
    'rustup': 'dup-local-dev-r1/rustup',
    'linux-src': 'append-r1-dev/linux-src',
    'native-bin': 'append-r1-dev/native-bin',
    'silesia': 'append-r1-dev/silesia',
    'wiki-text': 'append-r1-dev/wiki-text',
}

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

# 16 core Pareto recipes timed on in1 (2 reps each, --jobs 4).
IN1_RECIPES = [
    'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',                  # fastest
    'solid/zstd-6/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-9/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-12/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',                 # faster (anchor 1)
    'solid/zstd-17/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-3-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-7-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-9-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',            # medium (anchor 2)
    'solid/lzma2-1-sdk/g1-r0/frame-16MiB/dedup/x86',
    'solid/lzma2-3-sdk/g1-r0/frame-16MiB/dedup/x86',
    'solid/lzma2-9e-sdk/g1-r0/frame-16MiB/dedup/x86',
    'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',  # smaller
]

# 2 overlap anchors (cross-CPU SHA256 verification) + 12 extra pure-byte recipes on us2 (1 rep).
US2_RECIPES = [
    'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',                 # anchor 1
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',            # anchor 2
    'solid/zstd-1/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-15/g1-r0/frame-16MiB/dedup/x86',
    'solid/zstd-15/g1-r0/frame-128MiB/dedup/x86',
    'solid/zstd-19/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-5-sdk/g1-r0/frame-16MiB/dedup/x86',
    'solid/lzma2-9-sdk/g1-r0/frame-16MiB/dedup/x86',
    'solid/lzma2-5-sdk/g1-r0/frame-64MiB/dedup/x86',
    'solid/lzma2-9-sdk/g1-r0/frame-64MiB/dedup/x86',
    'solid/lzma2-9e-sdk/g1-r0/frame-64MiB/dedup/x86',
    'solid/lzma2-9e-sdk/g1-r0/frame-128MiB/dedup/x86',
    'solid/zstd-15/g1-r0/frame-32MiB/dedup',                     # x86 off check
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup',                # x86 off check
]


def make_tree_specs(quick: bool):
    """Return list of (name, group, target_bytes_or_None, shares_dict)."""
    scale = (1 << 18) if quick else MiB  # 256 KiB per "MiB" unit in quick mode
    if quick:
        return [
            ('bin-0', 'g1_bin', 4 * scale, {'rustup': 60, 'native-bin': 40}),
            ('bin-50', 'g1_bin', 4 * scale, {'rustup': 30, 'native-bin': 20, 'hard': 50}),
            ('zh-0', 'g1_zh', 4 * scale, {'zh-docs': 40, 'zh-json': 60}),
            ('zh-50', 'g1_zh', 4 * scale, {'zh-docs': 20, 'zh-json': 30, 'hard': 50}),
            ('hard-100', 'g1_hard', 4 * scale, {'hard': 100}),
            ('mix-small-32MiB', 'g3_scale', 2 * scale, {'cargo': 50, 'rustup': 50}),
        ]

    specs = []
    # Group 1: incompressible crossover gradient (16 trees)
    for p in (0, 15, 30, 50, 75):
        rem = 100 - p
        specs.append((f'bin-{p}', 'g1_bin', 128 * MiB,
                      {'rustup': rem * 60, 'native-bin': rem * 40, 'hard': p * 100}))
    for p in (0, 15, 30, 50, 75):
        rem = 100 - p
        specs.append((f'src-{p}', 'g1_src', 128 * MiB,
                      {'cargo': rem * 70, 'linux-src': rem * 30, 'hard': p * 100}))
    for p in (0, 15, 30, 50, 75):
        rem = 100 - p
        specs.append((f'zh-{p}', 'g1_zh', 64 * MiB,
                      {'zh-docs': rem * 40, 'zh-json': rem * 60, 'hard': p * 100}))
    specs.append(('hard-100', 'g1_hard', 128 * MiB, {'hard': 100}))

    # Group 2: multi-composition mixed trees (10 trees)
    specs += [
        ('wiki-pure', 'g2_wiki', None, {'wiki-text': 100}),
        ('silesia-pure', 'g2_silesia', None, {'silesia': 100}),
        ('bin50-src50', 'g2_mix', 128 * MiB, {'rustup': 30, 'native-bin': 20, 'cargo': 35, 'linux-src': 15}),
        ('bin50-zh50', 'g2_mix', 96 * MiB, {'rustup': 30, 'native-bin': 20, 'zh-docs': 20, 'zh-json': 30}),
        ('src50-zh50', 'g2_mix', 96 * MiB, {'cargo': 35, 'linux-src': 15, 'zh-docs': 20, 'zh-json': 30}),
        ('bin60-src20-hard20', 'g2_mix', 128 * MiB, {'rustup': 36, 'native-bin': 24, 'cargo': 20, 'hard': 20}),
        ('src60-zh20-hard20', 'g2_mix', 128 * MiB, {'cargo': 42, 'linux-src': 18, 'zh-json': 20, 'hard': 20}),
        ('bin30-src30-zh20-hard20', 'g2_mix', 128 * MiB, {'rustup': 18, 'native-bin': 12, 'cargo': 30, 'zh-json': 20, 'hard': 20}),
        ('bin20-src20-zh20-hard40', 'g2_mix', 128 * MiB, {'rustup': 12, 'native-bin': 8, 'cargo': 20, 'zh-json': 20, 'hard': 40}),
        ('all-balanced', 'g2_mix', 128 * MiB, {'rustup': 20, 'cargo': 20, 'zh-json': 20, 'wiki-text': 20, 'hard': 20}),
    ]

    # Group 3: scale & parallelism gradient (4 trees)
    specs += [
        ('mix-small-32MiB', 'g3_scale', 32 * MiB, {'rustup': 40, 'cargo': 40, 'hard': 20}),
        ('mix-small-64MiB', 'g3_scale', 64 * MiB, {'rustup': 40, 'cargo': 40, 'hard': 20}),
        ('cargo-256MiB', 'g3_scale', None, {'cargo': 100}),
        ('rustup-245MiB', 'g3_scale', None, {'rustup': 100}),
    ]
    return specs


def sha(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for blk in iter(lambda: f.read(MiB), b''):
            h.update(blk)
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--role', choices=('in1', 'us2'), required=True)
    args = parser.parse_args()
    role = args.role

    work = Path(os.environ['TASK_WORK']).resolve()
    results = Path(os.environ['TASK_RESULTS']).resolve()
    started = time.monotonic()
    quick = os.environ.get('OPS_QUICK') == '1'

    env = os.environ.copy()
    env['LC_ALL'] = 'C.UTF-8'
    prior = Path.home() / 'long-tasks' / '20261123T123105Z-d5596074' / 'work'
    if not quick and role == 'in1':
        env.update(PATH=str(prior / 'toolchain/usr/bin') + ':' + env['PATH'],
                   LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))

    raw = (results / 'raw.jsonl').open('a', encoding='utf-8')
    failures = []

    def note(phase):
        (results / 'progress.json').write_text(
            json.dumps(dict(role=role, phase=phase, elapsed_s=round(time.monotonic() - started))),
            encoding='utf-8',
        )

    def emit(row):
        raw.write(json.dumps(row, sort_keys=True) + '\n')
        raw.flush()

    def remove_owned(path: Path):
        path = path.resolve()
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

    def timed_wait4(argv):
        t0 = time.monotonic()
        proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        out = proc.stdout.read()
        _, status, usage = os.wait4(proc.pid, 0)
        return dict(
            wall_s=round(time.monotonic() - t0, 3),
            user_s=round(usage.ru_utime, 3),
            sys_s=round(usage.ru_stime, 3),
            maxrss_bytes=usage.ru_maxrss * 1024,
            exit=os.waitstatus_to_exitcode(status),
            tail=out.decode(errors='replace')[-400:],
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
    emit(dict(kind='inputs', role=role, quick=quick,
              **{p.name: sha(p) for p in sorted(work.iterdir()) if p.is_file()}))

    if quick:
        cli = Path(os.environ['OPS_CLI'])
        pools_root = Path(os.environ['OPS_DATA'])
    else:
        data_dir = Path.home() / 'seedarc-data' / 'dev040'
        if sha(data_dir / 'dev-trees.tar.zst') != DATA_SHA or sha(data_dir / 'dev-trees.tar.manifest.tsv') != MANIFEST_SHA:
            raise ValueError('dev data differs from dev040')
        if role == 'in1':
            if sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
                raise ValueError('fixed dependency status changed on in1')
            gxx = str(prior / 'toolchain/usr/bin/g++-14')
            gcc = str(next(p for p in [prior / 'toolchain/usr/bin/gcc-14',
                                       prior / 'toolchain/usr/bin/x86_64-linux-gnu-gcc-14'] if p.exists()))
            prefix = str(prior / 'build/vcpkg_installed/x64-linux')
            build_jobs = str(os.cpu_count() or 4)
        else:  # us2
            gxx = 'g++-14'
            gcc = 'gcc-14'
            prefix = str(Path.home() / 'seedarc-env/installed/x64-linux')
            build_jobs = str(min(3, os.cpu_count() or 2))

        note('build')
        source = unzip('source.zip')
        build = work / 'build'
        code = run_logged([
            'cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
            '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', '-DBUILD_TESTING=OFF',
            '-DCMAKE_CXX_COMPILER=' + gxx, '-DCMAKE_C_COMPILER=' + gcc,
            '-DCMAKE_PREFIX_PATH=' + prefix,
        ], 'configure')
        if code == 0:
            code = run_logged(['cmake', '--build', build, '--parallel', build_jobs], 'build')
        warnings = (results / 'build.log').read_text(errors='replace').count('warning:') if code == 0 else None
        emit(dict(kind='build', role=role, exit=code, warnings=warnings))
        if code or warnings:
            raise ValueError('build failed or has warnings')
        cli = work / 'seedarc'
        shutil.copy2(build / 'cli/seedarc', cli)
        remove_owned(build)
        remove_owned(source)

        # 1. Unpack dev040 with SHA check and mtime=0 normalization.
        note('unpack_dev040')
        manifest = {}
        for line in (data_dir / 'dev-trees.tar.manifest.tsv').read_text(encoding='utf-8').splitlines():
            name, size, digest = line.split('\t')
            manifest[name] = (int(size), digest)
        pools_root = work / 'pools'
        pools_root.mkdir()
        with subprocess.Popen([shutil.which('zstd'), '-dc', '--long=27', str(data_dir / 'dev-trees.tar.zst')],
                              stdout=subprocess.PIPE, env=env) as dz:
            proc = subprocess.run(['tar', '-x', '-C', str(pools_root), '--no-same-owner', '--',
                                   *sorted(set(DEV040_POOLS.values()))],
                                  stdin=dz.stdout, env=env)
            dz.stdout.close()
        if proc.returncode or dz.returncode:
            raise RuntimeError('dev040 unpack failed')
        want = {k: v for k, v in manifest.items() if any(k.startswith(d + '/') for d in DEV040_POOLS.values())}
        got = [p for p in pools_root.rglob('*') if p.is_file()]
        if len(got) != len(want):
            raise ValueError(f'{len(got)} files, manifest {len(want)}')
        for p in got:
            rel = p.relative_to(pools_root).as_posix()
            if p.is_symlink() or rel not in want or p.stat().st_size != want[rel][0] or sha(p) != want[rel][1]:
                raise ValueError('unpacked file differs: ' + rel)
            os.utime(p, (0, 0))

        # 2. Fetch pinned public Chinese pools directly on server (mtime=0).
        dl_dir = work / 'dl'
        dl_dir.mkdir(exist_ok=True)
        for spec in PUBLIC_ZH_POOLS:
            note(f"fetch_{spec['name']}")
            url = f"https://codeload.github.com/{spec['repo']}/tar.gz/{spec['commit']}"
            tgz = dl_dir / f"{spec['name']}.tar.gz"
            t0 = time.monotonic()
            req = urllib.request.Request(url, headers={'User-Agent': 'SeedArc-research'})
            with urllib.request.urlopen(req, timeout=180) as resp, tgz.open('wb') as out_f:
                shutil.copyfileobj(resp, out_f, length=MiB)
            dl_s = round(time.monotonic() - t0, 3)
            tgz_sha = sha(tgz)
            tgz_bytes = tgz.stat().st_size

            dest_pool = pools_root / spec['name']
            dest_pool.mkdir()
            cands = []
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
                    cands.append((hashlib.sha256(('ops-zh-r0:' + rel).encode()).hexdigest(), rel, m))
                cands.sort(key=lambda x: (x[0], x[1]))
                total_b = 0
                cap = spec['cap_bytes']
                mlines = []
                for _, rel, m in cands:
                    if cap is not None and total_b + m.size > cap:
                        continue
                    out_p = dest_pool / rel
                    out_p.parent.mkdir(parents=True, exist_ok=True)
                    with tf.extractfile(m) as sf, out_p.open('wb') as df:
                        data = sf.read()
                        df.write(data)
                    os.utime(out_p, (0, 0))
                    mlines.append(f'{rel}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\n')
                    total_b += len(data)
            remove_owned(tgz)
            msha = hashlib.sha256(''.join(sorted(mlines)).encode('utf-8')).hexdigest()
            emit(dict(kind='public_pool', pool=spec['name'], repo=spec['repo'], commit=spec['commit'],
                      license=spec['license'], tarball_bytes=tgz_bytes, tarball_sha256=tgz_sha,
                      download_s=dl_s, files=len(mlines), bytes=total_b, manifest_sha256=msha))
        remove_owned(dl_dir)

    # 3. Deterministic incompressible hard pool (128 MiB: 50% PRNG .bin + 50% DEFLATE-compressed .pak).
    # Pure stdlib (random + zlib level 6) guarantees byte-identical SHA256 across in1, us2, hk1, WSL.
    note('gen_hard')
    hard_dir = work / 'hard_pool'
    hard_dir.mkdir(exist_ok=True)
    rng = random.Random(20261215)
    hard_mlines = []
    if quick:
        hard_plan = [(f'rnd_{i:02d}.bin', 256 * 1024, 'rnd') for i in range(4)] + \
                    [(f'cmp_{i:02d}.pak', 256 * 1024, 'cmp') for i in range(4)]
    else:
        hard_plan = (
            [(f'rnd_1m_{i:02d}.bin', MiB, 'rnd') for i in range(32)]
            + [(f'rnd_4m_{i:02d}.bin', 4 * MiB, 'rnd') for i in range(8)]
            + [(f'cmp_1m_{i:02d}.pak', MiB, 'cmp') for i in range(32)]
            + [(f'cmp_4m_{i:02d}.pak', 4 * MiB, 'cmp') for i in range(8)]
        )
    comp_stream = bytearray()
    need_comp = sum(sz for _, sz, kind in hard_plan if kind == 'cmp')
    src_rng = random.Random(2026121501)
    block_idx = 0
    while len(comp_stream) < need_comp:
        chunk = bytearray()
        for _ in range(2048):
            w = src_rng.getrandbits(64)
            chunk.extend(f'rec-{block_idx}-{w:016x}-seedarc-route-a-'.encode('ascii'))
            chunk.extend(src_rng.randbytes(16))
            chunk.append(10)
        comp_stream.extend(zlib.compress(bytes(chunk), level=6))
        block_idx += 1

    comp_off = 0
    for fn, sz, kind in hard_plan:
        fp = hard_dir / fn
        if kind == 'rnd':
            data = rng.randbytes(sz)
        else:
            data = bytes(comp_stream[comp_off:comp_off + sz])
            comp_off += sz
        fp.write_bytes(data)
        os.utime(fp, (0, 0))
        hard_mlines.append(f'{fn}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\n')
    hard_msha = hashlib.sha256(''.join(sorted(hard_mlines)).encode('utf-8')).hexdigest()
    emit(dict(kind='hard_pool', files=len(hard_plan), bytes=sum(sz for _, sz, _ in hard_plan),
              manifest_sha256=hard_msha))

    # Map pool name -> directory
    pool_dirs = {name: pools_root / rel for name, rel in DEV040_POOLS.items()}
    pool_dirs['zh-docs'] = pools_root / 'zh-docs'
    pool_dirs['zh-json'] = pools_root / 'zh-json'
    pool_dirs['hard'] = hard_dir

    emit(dict(
        kind='start', role=role, host=platform.node(), platform=platform.platform(),
        cpu_count=os.cpu_count(),
        cpu_model=next((l.split(':', 1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines()
                        if l.startswith('model name')), None) if Path('/proc/cpuinfo').exists() else None,
        cli_sha256=sha(cli),
    ))

    # 4. Build all 30 trees via hard links (identical deterministic rule on both servers).
    note('build_trees')
    trees_root = work / 'trees'
    trees_root.mkdir()
    tree_specs = make_tree_specs(quick)
    trees = []
    for name, grp, target_b, shares in tree_specs:
        t = trees_root / name
        t.mkdir()
        taken = {}
        weight_sum = sum(shares.values())
        for pool, weight in shares.items():
            if weight <= 0:
                continue
            base = pool_dirs[pool]
            all_files = sorted(
                (p for p in base.rglob('*') if p.is_file()),
                key=lambda p: hashlib.sha256(('ops-a-r0:' + pool + '/' + p.relative_to(base).as_posix()).encode()).hexdigest(),
            )
            quota = None if target_b is None else (target_b * weight // weight_sum)
            total = 0
            for p in all_files:
                sz = p.stat().st_size
                if quota is not None and total + sz > quota:
                    continue
                dest = t / pool / p.relative_to(base)
                dest.parent.mkdir(parents=True, exist_ok=True)
                os.link(p, dest)
                total += sz
            taken[pool] = total
        files = [p for p in t.rglob('*') if p.is_file()]
        emit(dict(kind='tree', tree=name, group=grp, target_bytes=target_b,
                  shares=shares, taken_bytes=taken, files=len(files),
                  bytes=sum(p.stat().st_size for p in files)))
        trees.append((name, grp, t))

    # 5. Extract cheap features on in1 using exact extract_tree_features.py.
    if role == 'in1':
        note('features')
        feat_path = work / 'extract_tree_features.py'
        spec = importlib.util.spec_from_file_location('extract_tree_features', feat_path)
        fmod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(fmod)
        for name, grp, t in trees:
            feat = fmod.extract_features(t, tier='1b', max_probe_files=512)
            emit(dict(kind='features', tree=name, group=grp, features=feat))

    # 6. Evaluate recipes.
    recipes = IN1_RECIPES if role == 'in1' else US2_RECIPES
    reps = 2 if role == 'in1' else 1
    if quick:
        recipes = (
            [IN1_RECIPES[0], IN1_RECIPES[4], IN1_RECIPES[6], IN1_RECIPES[11]]
            if role == 'in1' else US2_RECIPES[:4]
        )

    arch = work / 'arch.sarc'
    for name, grp, t in trees:
        for recipe in recipes:
            # Memory-safe jobs on us2 (1.9 GiB RAM): --jobs 1 for >=128MiB frames, --jobs 2 otherwise.
            if role == 'in1':
                jobs = '4'
            else:
                jobs = '1' if ('frame-128MiB' in recipe or 'frame-256MiB' in recipe or 'frame-whole' in recipe) else '2'
            for rep in range(reps):
                note(f'{role} {name} {recipe} r{rep}')
                if arch.exists():
                    remove_owned(arch)
                c = timed_wait4([cli, 'compress', t, '-o', arch, '--recipe', recipe, '--jobs', jobs])
                ok_c = c['exit'] == 0 and arch.exists()
                b = arch.stat().st_size if ok_c else None
                asha = sha(arch) if ok_c else None
                row = dict(kind='eval', role=role, tree=name, group=grp, recipe=recipe,
                           rep=rep, jobs=int(jobs), bytes=b, archive_sha256=asha, compress=c)
                if ok_c:
                    v = timed_wait4([cli, 'verify', arch, '--jobs', jobs])
                    row['verify_exit'] = v['exit']
                    row['verify_wall_s'] = v['wall_s']
                    if v['exit'] != 0:
                        failures.append(f'verify {name} {recipe} r{rep}')
                else:
                    failures.append(f'compress {name} {recipe} r{rep}')
                emit(row)
                if arch.exists():
                    remove_owned(arch)

    note('done')
    emit(dict(kind='end', role=role, failures=failures, elapsed_s=round(time.monotonic() - started)))
    (results / 'summary.json').write_text(json.dumps(dict(role=role, failures=failures), indent=1), encoding='utf-8')
    raise SystemExit(1 if failures else 0)


if __name__ == '__main__':
    main()
