# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure the candidate points of the time / size axis (tier-axis-r0) on given trees.

    axis_measure.py --cli seedarc --work DIR --out raw.jsonl [--reps N] [--quick] [--public]
                    [--skip POINT,...] NAME=TREE...

Same program on every machine. The trees are only read. For every tree:
- a sample: up to 16 MiB in 16 evenly spaced windows over the files that are not of a compressed
  format (by extension, in place of KindProbe); every point packs it --reps times;
- every point packs the whole tree --reps times; the first archive is verified; all are deleted.
The order of the points is shuffled by a fixed hash in every round. Rows hold sizes, times,
workers and exit codes; output of the program is kept only with --public (public data), because
error texts can hold paths.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import time

MiB = 1 << 20
SAMPLE_BYTES, WINDOWS = 16 * MiB, 16
F = '/dedup/x86/store'
POINTS = {  # name -> arguments; the five tiers by name, so that their own memory shares apply
    'fastest': ['--tier', 'fastest'],
    'zstd-6': ['--recipe', 'solid/zstd-6/g1-r0/frame-32MiB' + F],
    'zstd-9': ['--recipe', 'solid/zstd-9/g1-r0/frame-32MiB' + F],
    'zstd-12': ['--recipe', 'solid/zstd-12/g1-r0/frame-32MiB' + F],
    'zstd-12-128': ['--recipe', 'solid/zstd-12/g1-r0/frame-128MiB' + F],
    'faster': ['--tier', 'faster'],
    'lzma2-5': ['--recipe', 'solid/lzma2-5-sdk/g1-r0/frame-32MiB' + F],
    'lzma2-7': ['--recipe', 'solid/lzma2-7-sdk/g1-r0/frame-32MiB' + F],
    'lzma2-9': ['--recipe', 'solid/lzma2-9-sdk/g1-r0/frame-32MiB' + F],
    'medium': ['--tier', 'medium'],
    'lzma2-9e-64': ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-64MiB' + F],
    'lzma2-9e-128': ['--recipe', 'solid/lzma2-9e-sdk/g1-r0/frame-128MiB' + F],
    'smaller': ['--tier', 'smaller'],
    'smallest': ['--tier', 'smallest'],
}
PACKED = set('''jpg jpeg png gif webp heic heif avif jxl mp3 m4a aac ogg oga opus flac wma ape
mp4 m4v mov mkv webm avi wmv flv ogv mpg mpeg ts zip 7z rar gz tgz bz2 xz txz zst lz4 br cab
docx xlsx pptx docm xlsm pptm odt ods odp epub jar apk aar war whl nupkg vsix crx xpi woff woff2
sarc zipx msix appx'''.split())


def timed(argv):
    t0 = time.monotonic()
    p = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = p.stdout.read().decode(errors='replace')
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        code = p.wait()
        wall = time.monotonic() - t0
        t = [wintypes.FILETIME() for _ in range(4)]
        if not ctypes.windll.kernel32.GetProcessTimes(wintypes.HANDLE(int(p._handle)), *map(ctypes.byref, t)):
            raise OSError('GetProcessTimes')
        sys_s, user_s = (((x.dwHighDateTime << 32) + x.dwLowDateTime) / 1e7 for x in t[2:])
        rss = None
    else:
        _, status, u = os.wait4(p.pid, 0)
        wall = time.monotonic() - t0
        code = p.returncode = os.waitstatus_to_exitcode(status)
        user_s, sys_s, rss = u.ru_utime, u.ru_stime, u.ru_maxrss * 1024
    return dict(exit=code, wall_s=round(wall, 4), user_s=round(user_s, 4), sys_s=round(sys_s, 4),
                maxrss_bytes=rss), out


def build_sample(files, dest):
    """files: [(path, size)] in path order. Returns the bytes taken."""
    total = sum(s for _, s in files)
    size = SAMPLE_BYTES // WINDOWS
    windows = ([(0, total)] if total <= SAMPLE_BYTES else
               [(int((i + .5) * total / WINDOWS) - size // 2, size) for i in range(WINDOWS)])
    starts, at = [], 0
    for p, s in files:
        starts.append((at, p, s))
        at += s
    taken = n = 0
    k = 0
    for begin, length in windows:
        end = begin + length
        while k < len(starts) and starts[k][0] + starts[k][2] <= begin:
            k += 1
        j = k
        while j < len(starts) and starts[j][0] < end:
            off, p, s = starts[j]
            a, b = max(begin, off) - off, min(end, off + s) - off
            with open(p, 'rb') as f:
                f.seek(a)
                data = f.read(b - a)
            d = dest / f'{n // 1000:03d}'
            d.mkdir(exist_ok=True)
            (d / f'{n:06d}{p.suffix if p.suffix.isascii() and len(p.suffix) < 12 else ""}').write_bytes(data)
            taken += len(data)
            n += 1
            j += 1
    return taken, n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cli', type=Path, required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--reps', type=int, default=2)
    ap.add_argument('--skip', default='')
    ap.add_argument('--quick', action='store_true')
    ap.add_argument('--public', action='store_true')
    ap.add_argument('trees', nargs='+')
    a = ap.parse_args()
    points = dict(list(POINTS.items())[::4]) if a.quick else POINTS
    points = {k: v for k, v in points.items() if k not in a.skip.split(',')}
    cli = a.cli.resolve()
    own = a.work.resolve() / 'axis-measure-tmp'
    own.mkdir(parents=True)  # must not exist: everything in it is ours and removed at the end
    out = a.out.open('x', encoding='utf-8')
    failures = 0

    def emit(**row):
        out.write(json.dumps(row, sort_keys=True) + '\n')
        out.flush()

    info = Path('/proc/cpuinfo')
    cpu = (next((l.split(':', 1)[1].strip() for l in info.read_text().splitlines() if l.startswith('model name')), None)
           if info.exists() else platform.processor())
    emit(kind='start', platform=platform.platform(), cpu=cpu, cpus=os.cpu_count(), quick=a.quick, reps=a.reps,
         cli_sha256=hashlib.sha256(cli.read_bytes()).hexdigest(), points=points,
         script_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    started = time.monotonic()

    def pack(name, point, tree, what, rep):
        nonlocal failures
        arch = own / 'a.sarc'
        c, text = timed([cli, 'compress', tree, '-o', arch, *points[point]])
        row = dict(kind=what, tree=name, point=point, rep=rep, **c)
        if c['exit'] == 0:
            m = re.search(r'^compressed: .* -> \d+ bytes, (\d+) frames', text, re.M)
            w = re.search(r'^workers: (\d+)', text, re.M)
            row.update(bytes=arch.stat().st_size, frames=int(m[1]), workers=int(w[1]))
            if rep == 0 and what == 'full':
                v, _ = timed([cli, 'verify', arch])
                row.update(verify_exit=v['exit'], verify_wall_s=v['wall_s'])
        if a.public:
            row['output'] = text[-400:]
        failures += c['exit'] != 0 or row.get('verify_exit', 0) != 0
        emit(**row)
        arch.unlink(missing_ok=True)

    for item in a.trees:
        name, _, where = item.partition('=')
        tree = Path(where).resolve(strict=True)
        t0 = time.monotonic()
        files = sorted((p, p.stat().st_size) for p in tree.rglob('*') if p.is_file() and not p.is_symlink())
        plain = [(p, s) for p, s in files if s and p.suffix[1:].lower() not in PACKED]
        sample = own / 'sample'
        sample.mkdir()
        taken, pieces = build_sample(plain, sample)
        emit(kind='tree', tree=name, files=len(files), bytes=sum(s for _, s in files),
             plain_files=len(plain), plain_bytes=sum(s for _, s in plain),
             sample_bytes=taken, sample_pieces=pieces, sample_build_s=round(time.monotonic() - t0, 3))
        for p, _ in files:  # warm the cache
            with open(p, 'rb') as f:
                while f.read(4 * MiB):
                    pass
        for rep in range(a.reps):
            order = sorted(points, key=lambda q: hashlib.sha256(f'axis-r0:{name}:{rep}:{q}'.encode()).digest())
            for q in order:
                if taken:
                    pack(name, q, sample, 'sample', rep)
                pack(name, q, tree, 'full', rep)
        shutil.rmtree(sample)
        print(name, 'done', round(time.monotonic() - started), 's', flush=True)
    own.rmdir()
    emit(kind='end', failures=failures, elapsed_s=round(time.monotonic() - started))
    raise SystemExit(1 if failures else 0)


if __name__ == '__main__':
    main()
