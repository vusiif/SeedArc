# SPDX-License-Identifier: GPL-3.0-or-later
"""Server task of tier-axis-r0: build the CLI, make the public trees, run axis_measure.py.

    axis_task.py in1|us2

TASK_WORK holds source.zip (git archive), axis_task.py, axis_measure.py and the start script.
Data: public files the server fetches itself (PUBLIC); on in1 also dev040, already there (checked
by SHA-256). us2 has other files than in1, and 1.9 GiB, so it leaves out smaller and smallest. Build and tree rules follow 20261215-ops-route-a-neon-001.
AXIS_QUICK=1 with AXIS_CLI is the local smoke test: made-up pools, no network.
"""
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import random
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

MiB = 1 << 20
ROLE = sys.argv[1]
if ROLE not in ('in1', 'us2'):
    raise SystemExit('role: in1 or us2')
DATA_SHA = '145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e'
MANIFEST_SHA = 'a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80'
VCPKG_STATUS_SHA = 'c894d1796de7f727ca1a2fc680a9f5324a067da90a6a4b68f8c6233687914bec'
DEV = {'cargo': 'dup-local-dev-r1/cargo', 'rustup': 'dup-local-dev-r1/rustup', 'npm': 'dup-local-dev-r1/npm',
       'linux-src': 'append-r1-dev/linux-src', 'native-bin': 'append-r1-dev/native-bin',
       'silesia': 'append-r1-dev/silesia', 'wiki-text': 'append-r1-dev/wiki-text'}
SINTEL = 'https://download.blender.org/durian/trailer/'
PUBLIC = [  # pool, url, suffix taken from a tar or zip (None: the file itself), cap in bytes, exact size
    ('photo', 'https://storage.googleapis.com/download.tensorflow.org/example_images/flower_photos.tgz',
     '.jpg', 96 * MiB, 228813984),                                          # CC BY 2.0
    ('audio', 'https://media.xiph.org/sintel/sintel-master-st.flac', None, None, 71533398),                # CC BY 3.0
    ('audio', 'https://media.xiph.org/sintel/sintel_trailer-audio.flac', None, None, 4692805),
    ('video', SINTEL + 'Sintel_Trailer.1080p.DivX_Plus_HD.mkv', None, None, 28209301),    # CC BY 3.0
    ('video', SINTEL + 'sintel_trailer-1080p.mp4', None, None, 14621544),
    ('video', SINTEL + 'sintel_trailer-1080p.ogv', None, None, 44448221),
    ('zh-docs', 'https://codeload.github.com/python/python-docs-zh-cn/tar.gz/f2c15589cd7a', '.po', None, None),  # CC0
]
MEDIA = {'photo': None, 'audio': None, 'video': None}
TREES = {  # tree -> pool -> MiB (None: all of it)
    'cargo': {'cargo': None}, 'rustup': {'rustup': None}, 'linux-src': {'linux-src': None},
    'native-bin': {'native-bin': None}, 'silesia': {'silesia': None}, 'wiki-text': {'wiki-text': None},
    'zh-docs': {'zh-docs': None}, 'media': MEDIA,
    'home': {'photo': 64, 'audio': 8, 'video': 48, 'native-bin': 48, 'wiki-text': 16, 'zh-docs': 16, 'cargo': 32},
    'bin-hard': {'rustup': 64, 'native-bin': 32, 'hard': 32},
    'small': {'cargo': 8, 'wiki-text': 8, 'native-bin': 8},
    'dup-all': {'cargo': None, 'rustup': None, 'npm': None},
    # Not above dup-all (519 MiB): smallest puts all of it in one frame, and the server has 5.8 GiB.
    'big': {'cargo': 144, 'rustup': 96, 'linux-src': None, 'native-bin': 48, 'silesia': 48,
            'photo': 72, 'audio': 8, 'video': 40},
}
if ROLE == 'us2':
    DEV = {}
    PUBLIC = [
        ('node', 'https://nodejs.org/dist/v22.11.0/node-v22.11.0-linux-x64.tar.gz', '', None, 53135426),  # MIT and others
        ('python', 'https://www.python.org/ftp/python/3.13.0/Python-3.13.0.tgz', '', None, 29186321),     # PSF
        ('sqlite-doc', 'https://www.sqlite.org/2024/sqlite-doc-3470000.zip', '', None, 10937359),         # public domain
        ('fonts', 'https://github.com/be5invis/Iosevka/releases/download/v32.0.0/PkgTTF-IosevkaFixed-32.0.0.zip',
         '.ttf', 64 * MiB, 119534723),                                                                    # OFL 1.1
        ('video2', 'https://download.blender.org/peach/bigbuckbunny_movies/BigBuckBunny_320x180.mp4.zip',
         None, None, 64657225),                                                                           # CC BY 3.0
        ('video2', SINTEL + 'sintel_trailer-720p.ogv', None, None, 23477110),
    ]
    MEDIA = {'video2': None}
    TREES = {
        'node': {'node': None}, 'python': {'python': None}, 'sqlite-doc': {'sqlite-doc': None}, 'fonts': {'fonts': None},
        'video2': {'video2': None},
        'home2': {'video2': None, 'python': 32, 'sqlite-doc': 16, 'fonts': 24},
        'small2': {'python': 8, 'sqlite-doc': 8, 'fonts': 8},
    }
work, results = (Path(os.environ[k]).resolve() for k in ('TASK_WORK', 'TASK_RESULTS'))
QUICK = os.environ.get('AXIS_QUICK') == '1'
env = dict(os.environ, LC_ALL='C.UTF-8')
info = (results / 'data.jsonl').open('x', encoding='utf-8')


def emit(**row):
    info.write(json.dumps(row, sort_keys=True) + '\n')
    info.flush()


def sha(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def run(argv, label):
    with (results / (label + '.log')).open('w') as log:
        if subprocess.run(list(map(str, argv)), env=env, stdout=log, stderr=subprocess.STDOUT).returncode:
            raise RuntimeError(label + ' failed')


def build_cli():
    prior = Path.home() / 'long-tasks/20261123T123105Z-d5596074/work'  # in1: fixed toolchain, never clean
    if ROLE == 'us2':
        gxx, gcc, prefix = 'g++-14', 'gcc-14', Path.home() / 'seedarc-env/installed/x64-linux'
    elif sha(prior / 'build/vcpkg_installed/vcpkg/status') != VCPKG_STATUS_SHA:
        raise ValueError('fixed dependency status changed')
    else:
        tools = prior / 'toolchain/usr/bin'
        env.update(PATH=f'{tools}:{env["PATH"]}', LD_LIBRARY_PATH=str(prior / 'toolchain/usr/lib/x86_64-linux-gnu'))
        gxx, gcc = tools / 'g++-14', next(p for p in (tools / 'gcc-14', tools / 'x86_64-linux-gnu-gcc-14') if p.exists())
        prefix = prior / 'build/vcpkg_installed/x64-linux'
    src, build = work / 'src', work / 'build'
    with zipfile.ZipFile(work / 'source.zip') as z:
        if any(PurePosixPath(n).is_absolute() or '..' in PurePosixPath(n).parts for n in z.namelist()):
            raise ValueError('unsafe source entry')
        z.extractall(src)
    # in1: its GCC 14.2.0-4ubuntu2~24.04.1 gives false -Wstringop warnings in remove.cpp under LTO, so no
    # LTO there (same speed: 20261218-slim-lto-timing-main-001); the rule of 0 warnings stays.
    lto = [] if ROLE == 'us2' else ['-DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=OFF']
    run(['cmake', '-S', src, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',
         '-DSEEDARC_BUILD_RESEARCH_TOOLS=OFF', f'-DCMAKE_CXX_COMPILER={gxx}', f'-DCMAKE_C_COMPILER={gcc}',
         f'-DCMAKE_PREFIX_PATH={prefix}', *lto], 'configure')
    run(['cmake', '--build', build, '--parallel', os.cpu_count()], 'build')
    warnings = [l for l in (results / 'build.log').read_text(errors='replace').splitlines() if 'warning:' in l]
    # The one known warning (record.md): a bounded snprintf of an error text, not used by compress.
    known = [l for l in warnings if 'foreign_archive.cpp:512:' in l and l.endswith('[-Wformat-truncation=]')]
    emit(kind='build', warnings=len(warnings), known=len(known))
    if len(warnings) > len(known) or len(known) > 1:
        raise ValueError('build has warnings')
    shutil.copy2(build / 'cli/seedarc', work / 'seedarc')
    return work / 'seedarc'


def take(files, cap):
    """files: [(name, size)] -> names in the order of their hash while they fit in the cap."""
    total, names = 0, []
    for name, size in sorted(files, key=lambda f: hashlib.sha256(('axis-r0:' + f[0]).encode()).digest()):
        if cap is None or total + size <= cap:
            names.append(name)
            total += size
    return names


def dev_pools(pools):
    data = Path.home() / 'seedarc-data/dev040'
    archive, listing = data / 'dev-trees.tar.zst', data / 'dev-trees.tar.manifest.tsv'
    if sha(archive) != DATA_SHA or sha(listing) != MANIFEST_SHA:
        raise ValueError('dev data differs from dev040')
    raw = work / 'dev'
    raw.mkdir()
    with subprocess.Popen(['zstd', '-dc', '--long=27', archive], stdout=subprocess.PIPE, env=env) as dz:
        code = subprocess.run(['tar', '-x', '-f', '-', '-C', raw, '--no-same-owner', '--', *DEV.values()],
                              stdin=dz.stdout, env=env).returncode
        dz.stdout.close()
    if code or dz.returncode:
        raise RuntimeError('unpack failed')
    want = {}
    for line in listing.read_text(encoding='utf-8').splitlines():
        name, size, digest = line.split('\t')
        if name.startswith(tuple(d + '/' for d in DEV.values())):
            want[name] = (int(size), digest)
    got = {p.relative_to(raw).as_posix(): p for p in raw.rglob('*') if p.is_file()}
    if got.keys() != want.keys() or any(p.stat().st_size != want[n][0] or sha(p) != want[n][1] for n, p in got.items()):
        raise ValueError('unpacked files differ from the manifest')
    for name, where in DEV.items():
        (raw / where).rename(pools / name)


def real_pools(pools):
    if DEV:
        dev_pools(pools)
    for pool, url, suffix, cap, size in PUBLIC:
        dest = pools / pool
        dest.mkdir(exist_ok=True)
        got = work / 'download'
        with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'research-fetch'}), timeout=120) as r, \
                got.open('wb') as f:
            shutil.copyfileobj(r, f, MiB)
        if size is not None and got.stat().st_size != size:
            raise ValueError('unexpected size: ' + url)
        emit(kind='download', pool=pool, url=url, bytes=got.stat().st_size, sha256=sha(got))
        if suffix is None:
            got.rename(dest / url.rsplit('/', 1)[1])
            continue
        zipped = url.endswith('.zip')
        with (zipfile.ZipFile(got) if zipped else tarfile.open(got, 'r:gz')) as box:
            if zipped:
                members = {m.filename: (m, m.file_size) for m in box.infolist() if not m.is_dir()}
            else:
                members = {m.name: (m, m.size) for m in box.getmembers() if m.isfile()}
            chosen = set(take([(n, s) for n, (_, s) in members.items() if s and n.endswith(suffix)], cap))
            for name in filter(chosen.__contains__, members):  # archive order: a .tar.gz cannot seek back cheaply
                rel = PurePosixPath(name)
                if rel.is_absolute() or '..' in rel.parts:
                    raise ValueError('unsafe name in ' + url)
                path = dest / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes((box.open if zipped else box.extractfile)(members[name][0]).read())
        got.unlink()


def fake_pools(pools):
    rng = random.Random(1)
    words = [rng.randbytes(rng.randint(2, 9)).hex() for _ in range(3000)]
    for pool in {*DEV, *(p[0] for p in PUBLIC)}:
        media = pool in MEDIA
        (pools / pool).mkdir()
        for i in range(12):
            data = rng.randbytes(200000) if media else ' '.join(rng.choices(words, k=20000)).encode()
            (pools / pool / f'{i}.{"mp4" if media else "txt"}').write_bytes(data)


cli = Path(os.environ['AXIS_CLI']) if QUICK else build_cli()
pools = work / 'pools'
pools.mkdir()
(fake_pools if QUICK else real_pools)(pools)
hard = pools / 'hard'  # incompressible, and of no format KindProbe knows
hard.mkdir()
rng = random.Random(20261223)
for i in range(1 if QUICK else 32):
    (hard / f'{i:02d}.bin').write_bytes(rng.randbytes(MiB))
trees = work / 'trees'
args = []
for tree, parts in TREES.items():
    for pool, cap in parts.items():
        base = pools / pool
        files = [(p.relative_to(base).as_posix(), p.stat().st_size) for p in base.rglob('*') if p.is_file()]
        for name in take(files, None if cap is None else cap * MiB):
            to = trees / tree / pool / name
            to.parent.mkdir(parents=True, exist_ok=True)
            os.link(base / name, to)
    lines = sorted(f'{p.relative_to(trees / tree).as_posix()}\t{p.stat().st_size}\t{sha(p)}\n'
                   for p in (trees / tree).rglob('*') if p.is_file())
    emit(kind='tree', tree=tree, parts=parts, files=len(lines),
         manifest_sha256=hashlib.sha256(''.join(lines).encode()).hexdigest())
    args.append(f'{tree}={trees / tree}')
raise SystemExit(subprocess.run([sys.executable, '-I', '-B', work / 'axis_measure.py', '--cli', cli, '--work', work,
                                 '--out', results / 'raw.jsonl', '--public', *(['--skip', 'smaller,smallest'] if ROLE == 'us2' else []), *(['--quick', '--reps', '1'] if QUICK else []),
                                 *args], env=env).returncode)
