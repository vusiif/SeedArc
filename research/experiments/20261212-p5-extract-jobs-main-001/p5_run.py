# SPDX-License-Identifier: GPL-3.0-or-later
"""DES-003 P5 driver (research/ideas/parallel-extract.md §9.2): how `seedarc verify` and
`seedarc extract` scale with --jobs on the real CLI. Linux only (os.wait4).

    p5_run.py --seedarc BIN --sevenzip 7zz --work DIR --out raw.jsonl [--reps 5]
              [--jobs 1,2,4,auto] [--progress F] --tree NAME=ROOT:TIER,TIER ...

Every tree is packed once per listed tier with the default options (pack time recorded, not the
subject), plus 7-Zip -mx=5 as the reference. Then, for each repetition, tree, archive and jobs
value: `seedarc verify A --jobs J` and `seedarc extract A -o D --jobs J` (stdout to /dev/null),
and for the 7-Zip archive `7zz t` and `7zz x` once per repetition (its default threads). The
order of the jobs values rotates by one every repetition so slow drift does not favour one value.
Repetition 1 compares every extracted tree with the source, file by file (SHA-256), in a child.
Output: one JSON line per measurement, paths replaced by <tree> and <work>.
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

MiB = 1 << 20


def hash_tree(root):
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
                for block in iter(lambda: f.read(MiB), b''):
                    h.update(block)
            files[p.relative_to(root).as_posix()] = [p.stat().st_size, h.hexdigest()]
    return dict(files=files, empty_dirs=sorted(empty))


def child_hash(root):
    out = subprocess.run([sys.executable, '-I', '-B', __file__, '--hash-tree', str(root)],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def timed(argv, cwd=None):
    """Wall, CPU and peak RSS of one child; stdout to /dev/null, stderr kept."""
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, cwd=cwd)
    err = proc.stderr.read()
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.monotonic() - t0
    return dict(wall_s=round(wall, 4), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status),
                output=err.decode(errors='replace')[-1000:])


def remove(path):
    path = Path(path)
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists() or path.is_symlink():
        path.unlink()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--seedarc', required=True)
    ap.add_argument('--sevenzip', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--reps', type=int, default=5)
    ap.add_argument('--jobs', default='1,2,4,auto')
    ap.add_argument('--progress')
    ap.add_argument('--tree', action='append', required=True)
    a = ap.parse_args()
    sa, sz = Path(a.seedarc).resolve(), Path(a.sevenzip).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    jobs = a.jobs.split(',')
    trees, tiers = {}, {}
    for spec in a.tree:
        name, _, rest = spec.partition('=')
        root, _, tier_list = rest.rpartition(':')
        trees[name] = Path(root).resolve()
        tiers[name] = tier_list.split(',')
    out = open(a.out, 'a')
    started = time.monotonic()

    def emit(row):
        for v in row.values():
            if isinstance(v, dict) and 'output' in v:
                text = v['output'].replace(str(work), '<work>')
                for path in trees.values():
                    text = text.replace(str(path), '<tree>')
                v['output'] = text
        out.write(json.dumps(row, sort_keys=True) + '\n')
        out.flush()

    def note(phase):
        if a.progress:
            Path(a.progress).write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))

    version = subprocess.run([str(sz), 'i'], capture_output=True, text=True).stdout.splitlines()
    emit(dict(kind='start', sevenzip_version=next((l for l in version if '7-Zip' in l), None),
              seedarc_version=subprocess.run([str(sa), '--version'], capture_output=True, text=True).stdout.strip(),
              trees={k: tiers[k] for k in trees}, reps=a.reps, jobs=jobs, cpus=os.cpu_count(),
              affinity=len(os.sched_getaffinity(0)),
              mem_available=next(l for l in Path('/proc/meminfo').read_text().splitlines()
                                 if l.startswith('MemAvailable'))))
    emit(dict(kind='floor', run=timed(['/bin/true'])))

    manifests = {}
    for name, root in trees.items():
        note('hash ' + name)
        m = manifests[name] = child_hash(root)
        emit(dict(kind='tree', tree=name, files=len(m['files']), bytes=sum(v[0] for v in m['files'].values()),
                  empty_dirs=len(m['empty_dirs']),
                  sha256_of_list=hashlib.sha256(json.dumps(m, sort_keys=True).encode()).hexdigest()))

    archives = []
    adir = work / 'archives'
    adir.mkdir(exist_ok=True)
    for tree, root in trees.items():
        for tool, level in [('sa', t) for t in tiers[tree]] + [('7z', '5')]:
            note(f'pack {tree} {tool} {level}')
            path = adir / f'{tree}-{tool}-{level}.{"7z" if tool == "7z" else "sarc"}'
            remove(path)
            if tool == '7z':
                pack = timed([sz, 'a', '-t7z', '-bd', '-y', f'-mx={level}', path, '.'], cwd=root)
            else:
                pack = timed([sa, 'compress', root, '-o', path, '--tier', level])
            row = dict(kind='pack', tree=tree, tool=tool, level=level, pack=pack)
            if pack['exit'] != 0 or not path.exists():
                emit(row)
                raise RuntimeError(f'pack failed: {tree} {tool} {level}')
            row['archive_bytes'] = path.stat().st_size
            if tool == 'sa':
                d = json.loads(subprocess.run([str(sa), 'describe', str(path)], capture_output=True, text=True,
                                              check=True).stdout)
                row['method'] = {k: d.get(k) for k in ('recipe', 'frames', 'format_version')}
            emit(row)
            archives.append(dict(tree=tree, tool=tool, level=level, path=path))

    dest = work / 'x'
    for rep in range(1, a.reps + 1):
        shift = (rep - 1) % len(jobs)
        order = jobs[shift:] + jobs[:shift]
        for tree in trees:
            for arc in (x for x in archives if x['tree'] == tree):
                tool, level, path = arc['tool'], arc['level'], arc['path']
                for j in (order if tool == 'sa' else ['default']):
                    base = dict(rep=rep, tree=tree, tool=tool, level=level, jobs=j)
                    note(f'rep {rep} {tree} {tool} {level} jobs {j}')
                    if tool == 'sa':
                        test = timed([sa, 'verify', path, '--jobs', j])
                    else:
                        test = timed([sz, 't', '-bd', path])
                    emit(dict(base, kind='verify', run=test))
                    remove(dest)
                    if tool == 'sa':
                        r = timed([sa, 'extract', path, '-o', dest, '--jobs', j])
                    else:
                        dest.mkdir()
                        r = timed([sz, 'x', '-bd', '-y', f'-o{dest}', path])
                    row = dict(base, kind='extract', run=r)
                    if rep == 1 and r['exit'] == 0:
                        got = child_hash(dest)
                        want = manifests[tree]
                        row['check'] = dict(files_equal=got['files'] == want['files'],
                                            empty_dirs_equal=got['empty_dirs'] == want['empty_dirs'],
                                            files=len(got['files']))
                    emit(row)
                    remove(dest)
    note('done')
    out.close()


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--hash-tree':
        print(json.dumps(hash_tree(sys.argv[2])))
    else:
        main()
