# SPDX-License-Identifier: GPL-3.0-or-later
"""perceived-speed-r1 driver (research/ideas/perceived-speed-r1.md): how long a user waits to list,
preview one file and extract everything, SeedArc against 7-Zip. Linux only (os.wait4).

    run.py --seedarc BIN --sevenzip 7zz --work DIR --out raw.jsonl [--reps 5] [--progress F]
           --big NAME=TREE ... --many NAME=TREE ...

Big trees (plan §4: cargo, rustup) are packed with the five SeedArc tiers, `smallest` constrained
to 32 MiB frames (--max-extract), and 7-Zip -mx=1/5/9. Many-file trees are packed with SeedArc
`medium` and 7-Zip -mx=5 only, for the listing growth (H3). Packing happens once, before the
repetitions, and is not the subject here (its time is still recorded).

Each repetition (plan §6.4: repetition -> tree -> archive -> tool) measures, for every archive:
  list:     `seedarc list` and `seedarc describe` (stdout to /dev/null), or `7zz l`;
  preview:  every sample of the archive (below) extracted alone into a fresh directory,
            `seedarc extract A -o D PATH` or `7zz e A -oD -- PATH`; the file is checked by size
            and SHA-256 against the tree;
  full:     `cat A` (stdout to /dev/null), `seedarc verify` / `7zz t`, `seedarc extract` / `7zz x`.
Repetition 1 also compares every fully extracted tree with the source, file by file (SHA-256).

Samples (plan §6.2), from `seedarc list` of each SeedArc archive, deterministic: the first, middle
and last frame that hold small files; in each, the first, middle and last small file in index
order (small = 1 B .. 64 KiB, one frame, not an alias); plus the largest file, one split file
(the first in index order that spans more than one frame) and one empty file (the first). 7-Zip
archives preview the samples of their paired tier (1 <-> fastest, 5 <-> medium, 9 <-> smallest).
Paths with characters 7-Zip treats as wildcards (* ?) are not sampled.

Output: one JSON line per measurement, paths replaced by <tree> and <work>; sample paths are
replaced by their SHA-256 (the sample list with real paths is written to --samples, which stays
on the server side of the results, see the record).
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

KiB, MiB = 1 << 10, 1 << 20
SMALL_MAX = 64 * KiB
SA_TIERS = ['fastest', 'faster', 'medium', 'smaller', 'smallest']
SZ_LEVELS = {'1': 'fastest', '5': 'medium', '9': 'smallest'}
CONSTRAINED = ('smallest-z32', ['--tier', 'smallest', '--max-extract', str(32 * MiB)])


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
                for block in iter(lambda: f.read(MiB), b''):
                    h.update(block)
            files[p.relative_to(root).as_posix()] = [p.stat().st_size, h.hexdigest()]
    return dict(files=files, empty_dirs=sorted(empty))


def child_hash(root):
    out = subprocess.run([sys.executable, '-I', '-B', __file__, '--hash-tree', str(root)],
                         capture_output=True, text=True, check=True)
    return json.loads(out.stdout)


def timed(argv, cwd=None, quiet=False):
    """Wall, CPU and peak RSS of one child. quiet: stdout to /dev/null (plan §6.1), stderr kept."""
    t0 = time.monotonic()
    if quiet:
        proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, cwd=cwd)
        out = proc.stderr.read()
    else:
        proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd)
        out = proc.stdout.read()
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.monotonic() - t0
    return dict(wall_s=round(wall, 4), user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                maxrss_bytes=usage.ru_maxrss * 1024, exit=os.waitstatus_to_exitcode(status),
                output=out.decode(errors='replace')[-1000:])


def remove(path):
    path = Path(path)
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists() or path.is_symlink():
        path.unlink()


def file_sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(MiB), b''):
            h.update(block)
    return h.hexdigest()


def parse_list(text):
    """`seedarc list` output -> [{path, size, first, last, decode, alias}] in index order."""
    rows = []
    lines = text.splitlines()
    if not lines or not lines[0].startswith('size\t'):
        raise ValueError('unexpected list header')
    for line in lines[1:]:
        cols = line.split('\t')
        if len(cols) != 7:
            break  # the summary line
        size, _mtime, _gen, frames, decode, alias, path = cols
        if size == '-':
            continue  # an empty directory
        first, _, last = frames.partition('-')
        rows.append(dict(path=path, size=int(size), first=int(first), last=int(last or first),
                         decode=int(decode), alias=alias == 'yes'))
    return rows


def pick_samples(rows):
    ok = [r for r in rows if '*' not in r['path'] and '?' not in r['path']]
    small = [r for r in ok if 0 < r['size'] <= SMALL_MAX and r['first'] == r['last'] and not r['alias']]
    by_frame = {}
    for r in small:
        by_frame.setdefault(r['first'], []).append(r)
    frames = sorted(by_frame)
    chosen = []
    names = {1: ['only'], 2: ['first', 'last'], 3: ['first', 'middle', 'last']}
    if frames:
        idx = sorted({0, len(frames) // 2, len(frames) - 1})
        for fpos, i in zip(names[len(idx)], idx):
            files = by_frame[frames[i]]
            places = {}
            for ppos, j in (('head', 0), ('mid', len(files) // 2), ('tail', len(files) - 1)):
                places.setdefault(j, ppos)  # one file per index: with 1 or 2 files some positions coincide
            for j, ppos in places.items():
                chosen.append(dict(kind='small', frame=frames[i], frame_pos=fpos, pos=ppos, **files[j]))
    real = [r for r in ok if not r['alias']]
    if real:
        big = max(real, key=lambda r: (r['size'], -rows.index(r)))
        chosen.append(dict(kind='largest', frame=big['first'], frame_pos=None, pos=None, **big))
    split = next((r for r in real if r['last'] > r['first']), None)
    if split:
        chosen.append(dict(kind='split', frame=split['first'], frame_pos=None, pos=None, **split))
    empty = next((r for r in ok if r['size'] == 0), None)
    if empty:
        chosen.append(dict(kind='empty', frame=empty['first'], frame_pos=None, pos=None, **empty))
    seen, out = set(), []
    for s in chosen:  # a file can be picked twice (e.g. the largest is also a split file)
        key = (s['kind'], s['path'])
        if key not in seen:
            seen.add(key)
            out.append(s)
    return out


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
    ap.add_argument('--samples', required=True)
    ap.add_argument('--reps', type=int, default=5)
    ap.add_argument('--progress')
    ap.add_argument('--big', action='append', default=[])
    ap.add_argument('--many', action='append', default=[])
    a = ap.parse_args()
    sa, sz = Path(a.seedarc).resolve(), Path(a.sevenzip).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    trees, kinds = {}, {}
    for kind, specs in (('big', a.big), ('many', a.many)):
        for spec in specs:
            name, _, path = spec.partition('=')
            trees[name] = Path(path).resolve()
            kinds[name] = kind
    out = open(a.out, 'a')
    started = time.monotonic()

    def emit(row):
        for v in row.values():
            if isinstance(v, dict) and 'output' in v:
                v['output'] = scrub(v['output'], work, trees)
        out.write(json.dumps(row, sort_keys=True) + '\n')
        out.flush()

    def note(phase):
        if a.progress:
            Path(a.progress).write_text(json.dumps(dict(phase=phase, elapsed_s=round(time.monotonic() - started))))

    version = subprocess.run([str(sz), 'i'], capture_output=True, text=True).stdout.splitlines()
    emit(dict(kind='start', sevenzip_version=next((l for l in version if '7-Zip' in l), None),
              seedarc_version=subprocess.run([str(sa), '--version'], capture_output=True, text=True).stdout.strip(),
              trees=sorted(trees), reps=a.reps, cpus=os.cpu_count(), affinity=len(os.sched_getaffinity(0))))
    emit(dict(kind='floor', run=timed(['/bin/true'])))

    manifests = {}
    for name, root in trees.items():
        note('hash ' + name)
        m = manifests[name] = child_hash(root)
        emit(dict(kind='tree', tree=name, tree_kind=kinds[name], files=len(m['files']),
                  bytes=sum(v[0] for v in m['files'].values()), empty_dirs=len(m['empty_dirs']),
                  sha256_of_list=hashlib.sha256(json.dumps(m, sort_keys=True).encode()).hexdigest()))

    # Pack once.
    archives = []  # dicts: tree, tool, level, path, samples
    adir = work / 'archives'
    adir.mkdir(exist_ok=True)
    for tree, root in trees.items():
        if kinds[tree] == 'big':
            specs = [('sa', t, ['--tier', t]) for t in SA_TIERS] + [('sa', CONSTRAINED[0], CONSTRAINED[1])] + \
                    [('7z', l, []) for l in SZ_LEVELS]
        else:
            specs = [('sa', 'medium', ['--tier', 'medium']), ('7z', '5', [])]
        for tool, level, args in specs:
            note(f'pack {tree} {tool} {level}')
            path = adir / f'{tree}-{tool}-{level}.{"7z" if tool == "7z" else "sarc"}'
            remove(path)
            if tool == '7z':
                pack = timed([sz, 'a', '-t7z', '-bd', '-y', f'-mx={level}', path, '.'], cwd=root)
            else:
                pack = timed([sa, 'compress', root, '-o', path, *args])
            row = dict(kind='pack', tree=tree, tool=tool, level=level, pack=pack)
            if pack['exit'] != 0 or not path.exists():
                emit(row)
                raise RuntimeError(f'pack failed: {tree} {tool} {level}')
            row['archive_bytes'] = path.stat().st_size
            if tool == 'sa':
                d = json.loads(subprocess.run([str(sa), 'describe', str(path)], capture_output=True, text=True,
                                              check=True).stdout)
                row['method'] = {k: d.get(k) for k in ('recipe', 'frames', 'format_version', 'experimental')}
            else:
                text = subprocess.run([str(sz), 'l', '-slt', str(path)], capture_output=True, text=True).stdout
                row['method'] = dict(blocks=next((int(l.split(' = ')[1]) for l in text.splitlines()
                                                  if l.startswith('Blocks = ')), None),
                                     methods=sorted({l.split(' = ', 1)[1] for l in text.splitlines()
                                                     if l.startswith('Method = ') and ' = ' in l}))
            emit(row)
            archives.append(dict(tree=tree, tool=tool, level=level, path=path, samples=[]))

    # Samples from the SeedArc lists; 7-Zip archives take their paired tier's.
    sample_doc = []
    for arc in archives:
        if arc['tool'] == 'sa' and kinds[arc['tree']] == 'big':
            text = subprocess.run([str(sa), 'list', str(arc['path'])], capture_output=True, text=True,
                                  check=True).stdout
            arc['samples'] = pick_samples(parse_list(text))
    for arc in archives:
        if arc['tool'] == '7z' and kinds[arc['tree']] == 'big':
            pair = next(x for x in archives if x['tree'] == arc['tree'] and x['tool'] == 'sa'
                        and x['level'] == SZ_LEVELS[arc['level']])
            arc['samples'] = pair['samples']
    for arc in archives:
        for s in arc['samples']:
            s['id'] = hashlib.sha256(s['path'].encode()).hexdigest()[:16]
            want = manifests[arc['tree']]['files'].get(s['path'])
            if want is None or want[0] != s['size']:
                raise ValueError('sample not in the tree: ' + s['id'])
        sample_doc.append(dict(tree=arc['tree'], tool=arc['tool'], level=arc['level'], samples=arc['samples']))
        emit(dict(kind='samples', tree=arc['tree'], tool=arc['tool'], level=arc['level'],
                  samples=[{k: v for k, v in s.items() if k != 'path'} for s in arc['samples']]))
    Path(a.samples).write_text(json.dumps(sample_doc, indent=1) + '\n')

    dest = work / 'x'
    for rep in range(1, a.reps + 1):
        for tree in trees:
            for arc in (x for x in archives if x['tree'] == tree):
                tool, level, path = arc['tool'], arc['level'], arc['path']
                base = dict(rep=rep, tree=tree, tool=tool, level=level)
                note(f'rep {rep} {tree} {tool} {level}')
                # 1. List.
                if tool == 'sa':
                    emit(dict(base, kind='list', op='list', run=timed([sa, 'list', path], quiet=True)))
                    emit(dict(base, kind='list', op='describe', run=timed([sa, 'describe', path], quiet=True)))
                else:
                    emit(dict(base, kind='list', op='list', run=timed([sz, 'l', path], quiet=True)))
                if kinds[tree] != 'big':
                    continue
                # 2. Preview.
                for s in arc['samples']:
                    remove(dest)
                    if tool == 'sa':
                        r = timed([sa, 'extract', path, '-o', dest, s['path']])
                    else:
                        dest.mkdir()
                        r = timed([sz, 'e', '-bd', '-y', f'-o{dest}', path, '--', s['path']])
                    got = dest / (s['path'] if tool == 'sa' else Path(s['path']).name)
                    want = manifests[tree]['files'][s['path']]
                    ok = r['exit'] == 0 and got.is_file() and got.stat().st_size == want[0] and file_sha(got) == want[1]
                    emit(dict(base, kind='preview', sample=s['id'], sample_kind=s['kind'], frame=s['frame'],
                              frame_pos=s['frame_pos'], pos=s['pos'], size=s['size'], decode=s['decode'],
                              run=r, ok=ok))
                    remove(dest)
                # 3. Full: read, test, extract.
                emit(dict(base, kind='full', op='read', run=timed(['cat', path], quiet=True)))
                emit(dict(base, kind='full', op='test',
                          run=timed([sa, 'verify', path] if tool == 'sa' else [sz, 't', '-bd', path], quiet=True)))
                remove(dest)
                if tool == 'sa':
                    r = timed([sa, 'extract', path, '-o', dest], quiet=True)
                else:
                    dest.mkdir()
                    r = timed([sz, 'x', '-bd', '-y', f'-o{dest}', path], quiet=True)
                row = dict(base, kind='full', op='extract', run=r)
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
