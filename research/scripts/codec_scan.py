# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-066: external codec scan, outside SeedArc, on one deduplicated byte stream.

  python -I -B codec_scan.py stream TREE OUT.bin
  python -I -B codec_scan.py run TOOLS.json STREAM WORK RAW.jsonl [main|followup|t3]
  python -I -B codec_scan.py analyse RAW.jsonl SUMMARY.json

Question: do codecs SeedArc does not have (LZ4, Brotli, BWT, PPMd, context mixing) sit on empty
points of the size / speed curve that Zstd and LZMA2 already cover? Only such codecs are worth
adding (a B-level dependency decision, taken separately).

Rules (fixed before any run):
  * Input: one stream. The files of the tree in SeedArc's order (UTF-8 byte order of the relative
    POSIX path), each distinct content once (first occurrence by SHA256), concatenated with no
    headers. Dedup is SeedArc's own job, so codecs are compared on what is left after it. For
    dup-local-dev-r1 the stream is 491 439 783 B from 13 040 of 16 258 files, SHA256
    1d6acc90869e02d1da91544202a280be70487590f4cbcf3407b7d896d94742b7 (computed before the run).
  * Every process is single-threaded where the tool has a switch for it, and pinned to CPU 0
    (taskset); nothing else runs in the task. Cells are the CELLS list below, in that order.
  * Size: compressed file bytes. Time: wall clock of the process. Memory: maximum resident set of
    the process (wait4); the largest over repeats.
  * Repeats: a step (compress or decompress) whose first run takes < 120 s runs 3 times and the
    median is reported; otherwise once. Compressed bytes must be identical across repeats.
  * Every decompression is checked: the output's SHA256 must equal the stream's.
  * Hard limit per process: 3 h. A cell stopped there is reported as "stopped by the hard limit"
    and the scan goes on with the next cell. A tool that is missing, or a cell that fails, is
    reported and skipped; it does not stop the scan.
  * Analysis: for each speed axis (compress, decompress) a cell is on the front when no other cell
    is no larger and no slower on that axis while strictly better in one of the two. Anchors are
    the zstd and xz cells (what SeedArc already has). A new codec is "worth a look" when it is on
    a front. The analysis reports; it does not decide.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time

HARD_LIMIT_S = 3 * 3600
REPEAT_BELOW_S = 120
PIN = ['taskset', '-c', '0']

# (cell, tool, extra compress args, extra decompress args, kind)
#   kind 'stdout': TOOL ARGS -c STREAM > ARC ; TOOL DARGS -c ARC | sha256
#   kind '7z':     7Z a -t7z -mmt1 ARGS ARC STREAM ; 7Z e -so ARC | sha256  (7Z = 7zz or 7za)
#   kind 'zpaq':   zpaq a ARC stream.bin ARGS -t1 (cwd = stream dir) ; zpaq x ARC -t1 (cwd = empty dir)
CELLS = [
    ('zstd -3 --long=27', 'zstd', ['-3', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -9 --long=27', 'zstd', ['-9', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -12 --long=27', 'zstd', ['-12', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -15 --long=27', 'zstd', ['-15', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -17 --long=27', 'zstd', ['-17', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -19 --long=27', 'zstd', ['-19', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -19', 'zstd', ['-19', '-T1'], ['-d'], 'stdout'),
    ('zstd --ultra -22 --long=27', 'zstd', ['--ultra', '-22', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('xz -6', 'xz', ['-6', '-T1'], ['-d'], 'stdout'),
    ('xz -9e', 'xz', ['-9e', '-T1'], ['-d'], 'stdout'),
    ('xz 9e dict=256MiB', 'xz', ['--lzma2=preset=9e,dict=256MiB', '-T1'], ['-d'], 'stdout'),
    ('lz4 -1', 'lz4', ['-1'], ['-d'], 'stdout'),
    ('lz4 -9', 'lz4', ['-9'], ['-d'], 'stdout'),
    ('lz4 -12', 'lz4', ['-12'], ['-d'], 'stdout'),
    ('brotli -q5 -w24', 'brotli', ['-q', '5', '-w', '24'], ['-d'], 'stdout'),
    ('brotli -q9 -w24', 'brotli', ['-q', '9', '-w', '24'], ['-d'], 'stdout'),
    ('brotli -q11 -w24', 'brotli', ['-q', '11', '-w', '24'], ['-d'], 'stdout'),
    ('brotli -q11 --large_window=28', 'brotli', ['-q', '11', '--large_window=28'], ['-d', '--large_window=28'],
     'stdout'),
    ('bzip3 -b16', 'bzip3', ['-e', '-b', '16', '-j', '1'], ['-d', '-j', '1'], 'stdout'),
    ('bzip3 -b256', 'bzip3', ['-e', '-b', '256', '-j', '1'], ['-d', '-j', '1'], 'stdout'),
    ('7z PPMd o8 mem1g', '7zz', ['-m0=PPMd:mem=1g:o=8'], [], '7z'),
    ('7z PPMd o32 mem1g', '7zz', ['-m0=PPMd:mem=1g:o=32'], [], '7z'),
    ('zpaq -m3', 'zpaq', ['-m3'], [], 'zpaq'),
    ('zpaq -m4', 'zpaq', ['-m4'], [], 'zpaq'),
    ('zpaq -m5', 'zpaq', ['-m5'], [], 'zpaq'),
]
# Follow-up set (DEV-066b, fixed before its run): what the main run could not answer. bzip3 (the
# mirror was unreachable), PPMd (the 7-Zip binary was looked for under the wrong name; here it is
# 7za, the standalone 7-Zip in Ubuntu's 7zip package), and zstd's fastest levels next to lz4 -1.
# Anchors from the main set are measured again so the fronts are computed within one run, and
# their compressed bytes can be compared with the main run.
FOLLOWUP = [
    ('zstd --fast=4 --long=27', 'zstd', ['--fast=4', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd --fast=1 --long=27', 'zstd', ['--fast=1', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    ('zstd -1 --long=27', 'zstd', ['-1', '--long=27', '-T1'], ['-d', '--long=27'], 'stdout'),
    CELLS[0],   # zstd -3 --long=27
    CELLS[1],   # zstd -9 --long=27
    CELLS[3],   # zstd -15 --long=27
    CELLS[5],   # zstd -19 --long=27
    CELLS[8],   # xz -6
    CELLS[9],   # xz -9e
    CELLS[11],  # lz4 -1
    CELLS[18],  # bzip3 -b16
    CELLS[19],  # bzip3 -b256
    ('7z PPMd o8 mem1g', '7za', ['-m0=PPMd:mem=1g:o=8'], [], '7z'),
    ('7z PPMd o32 mem1g', '7za', ['-m0=PPMd:mem=1g:o=32'], [], '7z'),
]
# T3 set (DEV-069, fixed before its run): zstd's fastest levels without --long, against lz4 -1.
# DEV-066b measured them only with --long=27, which may have widened the gap. Two long anchors
# from the earlier runs show what long costs and must reproduce their earlier bytes.
T3 = [
    ('zstd --fast=4', 'zstd', ['--fast=4', '-T1'], ['-d'], 'stdout'),
    ('zstd --fast=1', 'zstd', ['--fast=1', '-T1'], ['-d'], 'stdout'),
    ('zstd -1', 'zstd', ['-1', '-T1'], ['-d'], 'stdout'),
    ('zstd -3', 'zstd', ['-3', '-T1'], ['-d'], 'stdout'),
    CELLS[11],    # lz4 -1
    FOLLOWUP[2],  # zstd -1 --long=27
    CELLS[0],     # zstd -3 --long=27
]
CELL_SETS = {'main': CELLS, 'followup': FOLLOWUP, 't3': T3}
ANCHORS = ('zstd', 'xz')


class Stopped(Exception):
    pass


def sha_file(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def build_stream(tree, out):
    root = Path(tree).resolve(strict=True)
    rel = sorted((p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file() and not p.is_symlink()),
                 key=lambda s: s.encode('utf-8'))
    seen, h, kept, size = set(), hashlib.sha256(), 0, 0
    with open(out, 'wb') as f:
        for r in rel:
            data = (root / r).read_bytes()
            d = hashlib.sha256(data).digest()
            if d in seen:
                continue
            seen.add(d)
            f.write(data)
            h.update(data)
            kept += 1
            size += len(data)
    return dict(files=len(rel), kept=kept, bytes=size, sha256=h.hexdigest())


def run(argv, env, stdout_path=None, digest=False, cwd=None):
    """One pinned process. Returns wall seconds, max RSS bytes and (digest) the SHA256 of stdout."""
    t = time.perf_counter()
    with tempfile.TemporaryFile() as err:
        out = open(stdout_path, 'wb') if stdout_path else subprocess.PIPE if digest else subprocess.DEVNULL
        p = subprocess.Popen(PIN + list(map(str, argv)), stdout=out, stderr=err, cwd=cwd, env=env)
        killed = threading.Event()

        def stop():
            killed.set()
            p.kill()
        timer = threading.Timer(HARD_LIMIT_S, stop)
        timer.start()
        h = None
        try:
            if digest:
                h = hashlib.sha256()
                while chunk := p.stdout.read(1 << 20):
                    h.update(chunk)
                p.stdout.close()
            _, status, usage = os.wait4(p.pid, 0)
        finally:
            timer.cancel()
        p.returncode = rc = os.waitstatus_to_exitcode(status)
        if stdout_path:
            out.close()
        wall = time.perf_counter() - t
        if killed.is_set():
            raise Stopped('stopped by the hard limit')
        if rc != 0:
            err.seek(0)
            raise RuntimeError(f'{Path(str(argv[0])).name} exit {rc}: ' + err.read().decode(errors='replace')[-400:])
    return dict(wall_s=round(wall, 3), maxrss=usage.ru_maxrss * 1024, sha256=h.hexdigest() if h else None)


def repeat(step):
    """Run step() once; if it took < REPEAT_BELOW_S, twice more. Returns the list of results."""
    first = step()
    runs = [first]
    if first['wall_s'] < REPEAT_BELOW_S:
        runs += [step(), step()]
    return runs


def scan(tools_json, stream, work, raw, cell_set='main'):
    cells = CELL_SETS[cell_set]
    tools = json.loads(Path(tools_json).read_text())
    stream = Path(stream).resolve(strict=True)
    work = Path(work)
    if work.exists() and any(work.iterdir()):
        raise SystemExit('work dir must be empty')
    work.mkdir(parents=True, exist_ok=True)
    want = sha_file(stream)
    size = stream.stat().st_size
    out = open(raw, 'a', encoding='utf-8')

    def emit(**row):
        out.write(json.dumps(row) + '\n')
        out.flush()
        print(json.dumps(row), flush=True)

    emit(event='start', stream_bytes=size, stream_sha256=want, cell_set=cell_set, cells=[c[0] for c in cells],
         tools=tools, hard_limit_s=HARD_LIMIT_S, repeat_below_s=REPEAT_BELOW_S, pin=PIN)
    for cell, tool, cargs, dargs, kind in cells:
        info = tools.get(tool)
        if not info or not info.get('path'):
            emit(cell=cell, tool=tool, status='skipped: tool missing', reason=(info or {}).get('error'))
            continue
        exe = info['path']
        env = dict(os.environ, LC_ALL='C.UTF-8')
        env.pop('LD_LIBRARY_PATH', None)  # each tool gets exactly its own library path, or none
        if info.get('ld_library_path'):
            env['LD_LIBRARY_PATH'] = info['ld_library_path']
        d = work / 'cell'
        d.mkdir()
        arc = d / ('a.zpaq' if kind == 'zpaq' else 'a.7z' if kind == '7z' else 'a.out')

        def compress():
            if arc.exists():
                arc.unlink()  # 7zz a / zpaq a would update an existing archive
            if kind == 'stdout':
                r = run([exe, *cargs, '-c', stream], env, stdout_path=arc)
            elif kind == '7z':
                r = run([exe, 'a', '-t7z', '-mmt1', '-bd', '-bso0', '-bsp0', *cargs, arc, stream], env)
            else:
                r = run([exe, 'a', arc, stream.name, *cargs, '-t1'], env, cwd=stream.parent)
            return dict(r, bytes=arc.stat().st_size, sha256=sha_file(arc))

        def decompress():
            if kind == 'stdout':
                return run([exe, *dargs, '-c', arc], env, digest=True)
            if kind == '7z':
                return run([exe, 'e', '-so', '-bd', arc], env, digest=True)
            x = d / 'x'
            if x.exists():
                shutil.rmtree(x)
            x.mkdir()
            r = run([exe, 'x', arc, '-t1'], env, cwd=x)
            got = x / stream.name
            r['sha256'] = sha_file(got) if got.is_file() else None
            shutil.rmtree(x)
            return r

        try:
            cr = repeat(compress)
            if len({r['sha256'] for r in cr}) != 1:
                raise RuntimeError('compressed bytes differ between repeats')
            emit(cell=cell, tool=tool, op='compress', status='ok', bytes=cr[0]['bytes'],
                 wall_s=statistics.median(r['wall_s'] for r in cr), runs=[r['wall_s'] for r in cr],
                 maxrss=max(r['maxrss'] for r in cr), archive_sha256=cr[0]['sha256'])
            dr = repeat(decompress)
            ok = all(r['sha256'] == want for r in dr)
            emit(cell=cell, tool=tool, op='decompress', status='ok' if ok else 'failed: output differs',
                 wall_s=statistics.median(r['wall_s'] for r in dr), runs=[r['wall_s'] for r in dr],
                 maxrss=max(r['maxrss'] for r in dr))
        except Stopped as e:
            emit(cell=cell, tool=tool, status=str(e))
        except (RuntimeError, OSError) as e:
            emit(cell=cell, tool=tool, status='failed', error=str(e)[-600:])
        shutil.rmtree(d)
    emit(event='done')


def analyse(raw, summary):
    rows = [json.loads(l) for l in Path(raw).read_text(encoding='utf-8').splitlines() if l.strip()]
    start = next(r for r in rows if r.get('event') == 'start')
    cells = {}
    notes = {}
    for r in rows:
        if 'cell' not in r:
            continue
        if r.get('op') and r['status'] == 'ok':
            cells.setdefault(r['cell'], dict(tool=r['tool']))[r['op']] = r
        elif not r.get('op') or r['status'] != 'ok':
            notes[r['cell']] = r['status']
    done = {c: v for c, v in cells.items() if 'compress' in v and 'decompress' in v}
    table = []
    for c, v in done.items():
        table.append(dict(cell=c, tool=v['tool'], anchor=v['tool'] in ANCHORS, bytes=v['compress']['bytes'],
                          ratio=round(start['stream_bytes'] / v['compress']['bytes'], 3),
                          compress_s=v['compress']['wall_s'], decompress_s=v['decompress']['wall_s'],
                          compress_mib_s=round(start['stream_bytes'] / 2**20 / v['compress']['wall_s'], 2),
                          decompress_mib_s=round(start['stream_bytes'] / 2**20 / v['decompress']['wall_s'], 2),
                          compress_maxrss=v['compress']['maxrss'], decompress_maxrss=v['decompress']['maxrss']))

    def front(axis):
        on = set()
        for a in table:
            beaten = any(b is not a and b['bytes'] <= a['bytes'] and b[axis] <= a[axis]
                         and (b['bytes'] < a['bytes'] or b[axis] < a[axis]) for b in table)
            if not beaten:
                on.add(a['cell'])
        return on
    fc, fd = front('compress_s'), front('decompress_s')
    for t in table:
        t['front_compress'] = t['cell'] in fc
        t['front_decompress'] = t['cell'] in fd
        t['worth_a_look'] = not t['anchor'] and (t['front_compress'] or t['front_decompress'])
    table.sort(key=lambda t: t['bytes'])
    Path(summary).write_text(json.dumps(dict(stream_bytes=start['stream_bytes'], table=table, not_measured=notes),
                                        indent=1) + '\n', encoding='utf-8')
    print(f"{'cell':32} {'bytes':>12} {'ratio':>6} {'comp s':>9} {'dec s':>8} {'comp RSS MiB':>12}  front")
    for t in table:
        mark = ('C' if t['front_compress'] else '-') + ('D' if t['front_decompress'] else '-')
        print(f"{t['cell']:32} {t['bytes']:>12} {t['ratio']:>6} {t['compress_s']:>9} {t['decompress_s']:>8} "
              f"{t['compress_maxrss'] // 2**20:>12}  {mark}{'  <- worth a look' if t['worth_a_look'] else ''}")
    for c, s in notes.items():
        print(f'{c}: {s}')


def main():
    a = sys.argv[1:]
    if a[:1] == ['stream'] and len(a) == 3:
        print(json.dumps(build_stream(a[1], a[2])))
    elif a[:1] == ['run'] and len(a) in (5, 6) and (len(a) == 5 or a[5] in CELL_SETS):
        scan(*a[1:])
    elif a[:1] == ['analyse'] and len(a) == 3:
        analyse(*a[1:])
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main()
