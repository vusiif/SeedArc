# SPDX-License-Identifier: GPL-3.0-or-later
"""sevenzip-levels-r1 driver (research/ideas/sevenzip-levels-r1.md): 7-Zip -mx=1/3/5/7/9 against
the five SeedArc tiers on prepared trees. Linux only (os.wait4).

India round of 2026-12-12 (research/experiments/20261212-sevenzip-levels-india-main-001): copied
from 20261208-sevenzip-levels-main-001 with one change. SeedArc gained parallel verify / extract
(DES-003) whose default is still 1 thread, so `--decode-jobs J` passes `--jobs J` to `seedarc
verify` and `seedarc extract` in groups A and C; group B (single-threaded) passes `--jobs 1`.

    run.py --seedarc BIN --sevenzip 7zz --work DIR --out raw.jsonl [--reps 3] [--groups A,B,C]
           NAME=TREE ...

Groups (plan §3): A = both tools, default threads, --reps times, round-robin by repetition then
tree, the two tools alternating inside each pair (which tool goes first flips every repetition);
B = both tools single-threaded, once; C = 7-Zip -mx=5/7/9 -mf=off on the `all` and `rustup` trees,
once. Every archive: pack (wall, CPU, peak RSS from wait4), full archive bytes, a test / verify
pass (same measurements), and the method the tool reports (`7zz l -slt`, `seedarc describe`).
Group A repetition 1 also extracts every archive and compares it file by file (SHA-256) with the
tree. This process never holds file data beyond 1 MiB: hashing runs in a child, and a `/bin/true`
row records the peak-RSS floor that a child inherits (tier-fix-r1 run 1).
Output: one JSON line per archive, paths replaced by <tree> and <work>; no file names.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

PAIRS = [('1', 'fastest'), ('3', 'faster'), ('5', 'medium'), ('7', 'smaller'), ('9', 'smallest')]
FILTER_OFF_LEVELS = ('5', '7', '9')
FILTER_OFF_TREES = ('all', 'rustup')


def hash_tree(root):
    """Child mode: {relative path: [size, sha256]} for every regular file, plus empty directories."""
    root = Path(root)
    files, empty = {}, []
    for dirpath, dirnames, filenames in os.walk(root):
        d = Path(dirpath)
        if not dirnames and not filenames and d != root:
            empty.append(d.relative_to(root).as_posix())
        for name in filenames:
            p = d / name
            if p.is_symlink() or not p.is_file():
                raise ValueError('not a regular file: ' + p.relative_to(root).as_posix())
            h = hashlib.sha256()
            with open(p, 'rb') as f:
                for block in iter(lambda: f.read(1 << 20), b''):
                    h.update(block)
            files[p.relative_to(root).as_posix()] = [p.stat().st_size, h.hexdigest()]
    return dict(files=files, empty_dirs=sorted(empty))


def child_hash(root):
    out = subprocess.run([sys.executable, '-I', '-B', __file__, '--hash-tree', str(root)],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def timed(argv, cwd=None):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd)
    out = proc.stdout.read()  # read before wait4 so a chatty tool cannot block on a full pipe
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.monotonic() - t0
    return dict(wall_s=round(wall, 3), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status),
                output=out.decode(errors='replace')[-2000:])


def remove(path):
    path = Path(path)
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists() or path.is_symlink():
        path.unlink()


def sevenzip_methods(sz, archive):
    text = subprocess.run([str(sz), 'l', '-slt', str(archive)], capture_output=True, text=True).stdout
    methods, blocks, solid = set(), None, None
    for line in text.splitlines():
        key, _, value = line.partition(' = ')
        if key == 'Method' and value:
            methods.add(value)
        elif key == 'Blocks':
            blocks = int(value)
        elif key == 'Solid':
            solid = value
    return dict(methods=sorted(methods), blocks=blocks, solid=solid)


def seedarc_described(sa, archive):
    proc = subprocess.run([str(sa), 'describe', str(archive)], capture_output=True, text=True)
    if proc.returncode:
        return None
    d = json.loads(proc.stdout)
    return {k: d.get(k) for k in ('recipe', 'frames', 'trailer_level', 'format_version', 'experimental')}


def compare_extract(dest, want):
    got = hash_tree_child_or_none(dest)
    if got is None:
        return dict(tree_equal=False, why='extract tree unreadable')
    same_files = got['files'] == want['files']
    same_dirs = got['empty_dirs'] == want['empty_dirs']
    return dict(tree_equal=same_files and same_dirs, files_equal=same_files, empty_dirs_equal=same_dirs,
                files=len(got['files']))


def hash_tree_child_or_none(root):
    try:
        return child_hash(root)
    except (subprocess.CalledProcessError, json.JSONDecodeError):
        return None


def scrub(text, work, trees):
    text = text.replace(str(work), '<work>')
    for path in trees.values():
        text = text.replace(str(path), '<tree>')
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seedarc', required=True)
    ap.add_argument('--sevenzip', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--reps', type=int, default=3)
    ap.add_argument('--groups', default='A,B,C')
    ap.add_argument('--decode-jobs')
    ap.add_argument('--progress')
    ap.add_argument('trees', nargs='+')
    a = ap.parse_args()
    sa, sz = Path(a.seedarc).resolve(), Path(a.sevenzip).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    trees = {}
    for spec in a.trees:
        name, _, path = spec.partition('=')
        trees[name] = Path(path).resolve()
    groups = set(a.groups.split(','))
    out = open(a.out, 'a')
    started = time.monotonic()

    def emit(row):
        for key in ('pack', 'test', 'extract'):
            if key in row and 'output' in row[key]:
                row[key]['output'] = scrub(row[key]['output'], work, trees)
        out.write(json.dumps(row, sort_keys=True) + '\n')
        out.flush()

    def note(phase):
        if a.progress:
            Path(a.progress).write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))

    version = subprocess.run([str(sz), 'i'], capture_output=True, text=True).stdout.splitlines()
    emit(dict(kind='start', sevenzip_version=next((l for l in version if '7-Zip' in l), None),
              seedarc_version=subprocess.run([str(sa), '--version'], capture_output=True, text=True).stdout.strip(),
              trees=sorted(trees), reps=a.reps, groups=sorted(groups), decode_jobs=a.decode_jobs, cpus=os.cpu_count(),
              affinity=len(os.sched_getaffinity(0))))
    emit(dict(kind='floor', **timed(['/bin/true'])))

    # Manifests (also warm the page cache, plan §4).
    manifests = {}
    for name, root in trees.items():
        note('hash ' + name)
        t0 = time.monotonic()
        manifests[name] = child_hash(root)
        m = manifests[name]
        emit(dict(kind='tree', tree=name, files=len(m['files']), bytes=sum(v[0] for v in m['files'].values()),
                  empty_dirs=len(m['empty_dirs']), hash_s=round(time.monotonic() - t0, 1),
                  sha256_of_list=hashlib.sha256(json.dumps(m, sort_keys=True).encode()).hexdigest()))

    def one(group, rep, tree, tool, level, extra, check_extract):
        root = trees[tree]
        label = f'{group}-{rep}-{tree}-{tool}-{level}' + ('-' + '-'.join(x.strip('-') for x in extra) if extra else '')
        note(label)
        archive = work / ('pack.7z' if tool == '7z' else 'pack.sarc')
        dest = work / 'x'
        remove(archive)
        remove(dest)
        decode = ['--jobs', '1'] if '--jobs' in extra else (['--jobs', a.decode_jobs] if a.decode_jobs else [])
        if tool == '7z':
            pack = timed([sz, 'a', '-t7z', '-bd', '-y', f'-mx={level}', *extra, archive, '.'], cwd=root)
        else:
            pack = timed([sa, 'compress', root, '-o', archive, '--tier', level, *extra])
        row = dict(kind='pack', group=group, rep=rep, tree=tree, tool=tool, level=level, args=extra, pack=pack)
        if pack['exit'] == 0 and archive.exists():
            row['archive_bytes'] = archive.stat().st_size
            if tool == '7z':
                row['method'] = sevenzip_methods(sz, archive)
                row['test'] = timed([sz, 't', '-bd', archive])
            else:
                row['method'] = seedarc_described(sa, archive)
                row['test'] = timed([sa, 'verify', archive, *decode])
            if check_extract:
                dest.mkdir()
                if tool == '7z':
                    row['extract'] = timed([sz, 'x', '-bd', '-y', f'-o{dest}', archive])
                else:
                    remove(dest)  # seedarc extract creates the output directory itself
                    row['extract'] = timed([sa, 'extract', archive, '-o', dest, *decode])
                if row['extract']['exit'] == 0:
                    row['extract_check'] = compare_extract(dest, manifests[tree])
        emit(row)
        remove(archive)
        remove(dest)

    if 'A' in groups:
        for rep in range(1, a.reps + 1):
            for tree in trees:
                for sz_level, tier in PAIRS:
                    order = [('7z', sz_level), ('sa', tier)]
                    if rep % 2 == 0:
                        order.reverse()
                    for tool, level in order:
                        one('A', rep, tree, tool, level, [], rep == 1)
    if 'B' in groups:
        for tree in trees:
            for sz_level, tier in PAIRS:
                one('B', 1, tree, '7z', sz_level, ['-mmt=1'], False)
                one('B', 1, tree, 'sa', tier, ['--jobs', '1'], False)
    if 'C' in groups:
        for tree in trees:
            if tree in FILTER_OFF_TREES:
                for level in FILTER_OFF_LEVELS:
                    one('C', 1, tree, '7z', level, ['-mf=off'], False)
    note('done')
    out.close()


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--hash-tree':
        print(json.dumps(hash_tree(sys.argv[2])))
    else:
        main()
