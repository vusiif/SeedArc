# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-056: which files are worth compressing? KindProbe formats against measured ratios.

  python -I research/scripts/store_class_probe.py --kindprobe EXE --out DIR [--jobs N]
         [--full-max-mib 64] [--sample-kib 64] TREE...

For every regular file under each TREE:
- KindProbe (the user's content-first format identifier, run as its CLI in batch JSONL mode)
  gives format_id, category, container_id and identification;
- sample ratio: three fixed slices of SAMPLE_KIB (start, middle, end; the whole file when it is
  at most three slices long) compressed with zstd level 1, the cheap test a classifier could run;
- interior ratio: the same with three slices centred at 25 / 50 / 75% of the file (away from
  headers, tags and trailing directories; added after the first Downloads run showed that the edge
  slices see compressible metadata in FLAC, MP3 and ZIP files);
- full ratio: the first FULL_MAX_MIB of the file compressed with LZMA preset 6 (Python's lzma,
  a stand-in for "what a strong codec gets"), with the time it took: what storing saves.
Paths are personal: the output keeps only a SHA-256 prefix of the relative path, the lower-cased
extension and the measurements (raw.jsonl), plus the tool versions (run.json).
"""
import argparse
import compression.zstd as zstd
import concurrent.futures
import hashlib
import json
import lzma
import os
from pathlib import Path
import subprocess
import sys
import time


def sample_ratio(path, size, slice_bytes):
    with open(path, 'rb') as f:
        if size <= 3 * slice_bytes:
            data = f.read()
        else:
            parts = []
            for start in (0, (size - slice_bytes) // 2, size - slice_bytes):
                f.seek(start)
                parts.append(f.read(slice_bytes))
            data = b''.join(parts)
    if not data:
        return None, 0
    return len(zstd.compress(data, level=1)) / len(data), len(data)


def interior_ratio(path, size, slice_bytes):
    """Three slices centred at 25%, 50% and 75% of the file: away from headers, tags, cover art,
    padding and trailing directories, which the edge slices of sample_ratio keep hitting."""
    if size <= 4 * slice_bytes:
        return sample_ratio(path, size, slice_bytes)[0]
    parts = []
    with open(path, 'rb') as f:
        for quarter in (1, 2, 3):
            f.seek(size * quarter // 4 - slice_bytes // 2)
            parts.append(f.read(slice_bytes))
    data = b''.join(parts)
    return len(zstd.compress(data, level=1)) / len(data)


def full_ratio(path, limit, size=None, windows=False):
    """LZMA-6 over the first `limit` bytes, or with `windows` and a file larger than `limit`, over
    four windows of limit/4 at 0 / 25 / 50 / 75% (each its own stream): the first Downloads run
    showed that the head alone misjudges disc images, whose first MiBs are directories and zeros."""
    starts = [0]
    span = limit
    if windows and size is not None and size > limit:
        span = limit // 4
        starts = [size * q // 4 for q in range(4)]
    raw = out = 0
    begin = time.perf_counter()
    with open(path, 'rb') as f:
        for start in starts:
            comp = lzma.LZMACompressor(preset=6)
            f.seek(start)
            done = 0
            while done < span:
                chunk = f.read(min(1 << 20, span - done))
                if not chunk:
                    break
                done += len(chunk)
                out += len(comp.compress(chunk))
            out += len(comp.flush())
            raw += done
    seconds = time.perf_counter() - begin
    return (out / raw if raw else None), raw, seconds


def measure(item):
    path, rel, size, kind, slice_bytes, limit, windows = item
    ext = Path(rel).suffix.lower().lstrip('.')
    row = dict(id=hashlib.sha256(rel.encode('utf-8', 'surrogatepass')).hexdigest()[:16], ext=ext[:16], size=size, **kind)
    try:
        s_ratio, s_bytes = sample_ratio(path, size, slice_bytes)
        mid = interior_ratio(path, size, slice_bytes)
        f_ratio, f_bytes, f_seconds = full_ratio(path, limit, size, windows) if limit > 0 else (None, 0, 0.0)
    except OSError as e:  # locked, vanished or unreadable: recorded, never fatal
        return dict(row, error=type(e).__name__, sample_ratio=None, sample_bytes=0, interior_ratio=None,
                    full_ratio=None, full_bytes=0, full_lzma6_s=0.0)
    return dict(row, sample_ratio=s_ratio and round(s_ratio, 5), sample_bytes=s_bytes,
                interior_ratio=mid and round(mid, 5),
                full_ratio=f_ratio and round(f_ratio, 5), full_bytes=f_bytes, full_lzma6_s=round(f_seconds, 4))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--kindprobe', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    ap.add_argument('--full-max-mib', type=int, default=64, help='0 skips the full LZMA-6 pass')
    ap.add_argument('--sample-kib', type=int, default=64)
    ap.add_argument('--full-windows', action='store_true',
                    help='files above FULL_MAX_MIB: LZMA-6 over four windows at 0/25/50/75%% instead of the head')
    ap.add_argument('--min-size-mib', type=int, default=0, help='only files of at least this size')
    ap.add_argument('trees', nargs='+')
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=False)
    kinds = {}
    for tree in a.trees:
        proc = subprocess.run([a.kindprobe, '--batch', '-r', '--jsonl', tree], capture_output=True, text=True,
                              encoding='utf-8')
        if proc.returncode not in (0, 3):
            raise SystemExit(f'kindprobe exit {proc.returncode}: {proc.stderr[:500]}')
        for line in proc.stdout.splitlines():
            r = json.loads(line)
            kinds[os.path.normcase(os.path.abspath(r['path']))] = dict(
                status=r.get('status'), format_id=r.get('format_id'), category=r.get('category'),
                container_id=r.get('container_id'), identification=r.get('identification'))
    items = []
    for tree in a.trees:
        root = Path(tree)
        found = []
        for dirpath, _, names in os.walk(root):  # unreadable directories are skipped
            found += [Path(dirpath) / n for n in names]
        for p in sorted(q for q in found if q.is_file() and not q.is_symlink()):
            key = os.path.normcase(os.path.abspath(p))
            kind = kinds.get(key, dict(status='missing', format_id=None, category=None, container_id=None,
                                       identification=None))
            try:
                size = p.stat().st_size
            except OSError:
                continue
            if size < a.min_size_mib << 20:
                continue
            items.append((str(p), f'{root.name}/{p.relative_to(root).as_posix()}', size, kind,
                          a.sample_kib << 10, a.full_max_mib << 20, a.full_windows))
    started = time.perf_counter()
    with concurrent.futures.ProcessPoolExecutor(a.jobs) as pool, (out / 'raw.jsonl').open('w') as raw:
        for row in pool.map(measure, items, chunksize=8):
            raw.write(json.dumps(row) + '\n')
    kp = subprocess.run([a.kindprobe, '--version'], capture_output=True, text=True).stdout.strip()
    (out / 'run.json').write_text(json.dumps(dict(
        kindprobe=kp, kindprobe_sha256=hashlib.sha256(Path(a.kindprobe).read_bytes()).hexdigest(),
        python=sys.version, zstd=list(zstd.zstd_version_info), files=len(items),
        bytes=sum(i[2] for i in items), sample_kib=a.sample_kib, full_max_mib=a.full_max_mib,
        full_windows=a.full_windows, min_size_mib=a.min_size_mib,
        jobs=a.jobs, wall_s=round(time.perf_counter() - started, 1)), indent=1))
    print(f'{len(items)} files, {sum(i[2] for i in items):,} B')


if __name__ == '__main__':
    main()
