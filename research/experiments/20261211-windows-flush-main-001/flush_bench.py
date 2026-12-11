"""Windows flush cost for many small files (DES-002, plan B).

Writes one tree the way extraction does (temporary name, then rename) under several flush
schemes, and times the real SeedArc extract next to them. Only the OS cost is modelled: no
decompression or CRC here, so compare each scheme with `each` (the current scheme) and use the
`seedarc` row to see how close the model is to the product.

usage: python -I -B flush_bench.py TREE ARCHIVE SEEDARC_EXE WORK_DIR OUT_JSONL [REPS [SCHEMES [SEVENZIP_EXE ARCHIVE_7Z]]]
SCHEMES is a comma list; '7z' runs 7-Zip's extract of ARCHIVE_7Z (no fsync).
On Windows os.fsync is _commit, i.e. FlushFileBuffers. On Linux the '-syncfs' schemes write without\nper-file fsync and call syncfs() once on the output at the end (plan A, ADR-0004 §11).
"""
import json
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

O_BINARY = getattr(os, 'O_BINARY', 0)

tree, archive, seedarc, work, out = sys.argv[1:6]
reps = int(sys.argv[6]) if len(sys.argv) > 6 else 3
chosen = sys.argv[7].split(',') if len(sys.argv) > 7 else None
sevenzip, archive_7z = (sys.argv[8], sys.argv[9]) if len(sys.argv) > 9 else (None, None)

files = []
for root, _, names in os.walk(tree):
    for n in sorted(names):
        p = os.path.join(root, n)
        with open(p, 'rb') as f:
            files.append((os.path.relpath(p, tree), f.read()))
dirs = sorted({os.path.dirname(r) for r, _ in files if os.path.dirname(r)})


def write_one(base, rel, data, flush):
    final = os.path.join(base, rel)
    tmp = final + '.tmp'
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | O_BINARY)
    try:
        view = memoryview(data)
        while view:
            view = view[os.write(fd, view):]
        if flush:
            os.fsync(fd)
    finally:
        os.close(fd)
    os.rename(tmp, final)  # the product refuses an existing name; here the name is always new


def flush_existing(base, rel):
    fd = os.open(os.path.join(base, rel), os.O_RDWR | O_BINARY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def scheme(name, base):
    os.makedirs(base)
    for d in dirs:
        os.makedirs(os.path.join(base, d), exist_ok=True)
    if name == 'none':
        for r, d in files:
            write_one(base, r, d, False)
    elif name == 'each':
        for r, d in files:
            write_one(base, r, d, True)
    elif name.startswith('parallel'):
        with ThreadPoolExecutor(int(name[8:])) as ex:
            list(ex.map(lambda f: write_one(base, f[0], f[1], True), files))
    elif name.startswith('deferred'):
        for r, d in files:
            write_one(base, r, d, False)
        threads = int(name[8:] or 1)
        if threads == 1:
            for r, _ in files:
                flush_existing(base, r)
        else:
            with ThreadPoolExecutor(threads) as ex:
                list(ex.map(lambda f: flush_existing(base, f[0]), files))
    elif name.endswith('-syncfs'):
        threads = int(name[1:-7] or 1) if name.startswith('p') else 1
        if threads == 1:
            for r, d in files:
                write_one(base, r, d, False)
        else:
            with ThreadPoolExecutor(threads) as ex:
                list(ex.map(lambda f: write_one(base, f[0], f[1], False), files))
        import ctypes
        fd = os.open(base, os.O_RDONLY)
        try:
            if ctypes.CDLL(None, use_errno=True).syncfs(fd) != 0:
                raise OSError(ctypes.get_errno(), 'syncfs')
        finally:
            os.close(fd)
    else:
        raise ValueError(name)


SCHEMES = chosen or ['seedarc', 'each', 'none', 'parallel4', 'parallel8', 'deferred', 'deferred8']
with open(out, 'a', encoding='utf-8') as log:
    for rep in range(1, reps + 1):
        order = SCHEMES[rep - 1:] + SCHEMES[:rep - 1]  # rotate so no scheme always goes first
        for s in order:
            base = os.path.join(work, 'out-' + s)
            if os.path.exists(base):
                shutil.rmtree(base)
            t0 = time.perf_counter()
            if s == 'seedarc':
                r = subprocess.run([seedarc, 'extract', archive, '-o', base], capture_output=True)
                ok = r.returncode == 0
            elif s == '7z':
                r = subprocess.run([sevenzip, 'x', '-bd', '-y', '-o' + base, archive_7z], capture_output=True)
                ok = r.returncode == 0
            else:
                scheme(s, base)
                ok = True
            wall = time.perf_counter() - t0
            row = dict(rep=rep, scheme=s, ok=ok, wall_s=round(wall, 3), files=len(files))
            log.write(json.dumps(row) + '\n')
            log.flush()
            print(json.dumps(row), flush=True)
            shutil.rmtree(base)
