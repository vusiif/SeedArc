# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r2: one-time evaluation set for the five tiers and the constraint rules after tier-fix-r1.

Plan: research/ideas/holdout-r2.md. A copy of holdout_r1.py (left unchanged as r1's evidence) with
these changes, decided by the user on 2026-12-08: the ordering salt is "holdout-r2"; memory
snapshots and hibernation / page files are never taken. On 2026-12-09, after the first build and
before any compression run, the user widened the large input ("large need not be one file; a
folder or unpacked .tar.xz is fine") and had foundry library folders excluded; so revision 2 of
this script replaces the single large pool with three (large-file, large-unpacked, large-folder) and
never takes layout files, files named after the foundry, or files marked confidential under an NDA.
Sources are the same folders as r1 (user: same sources). Their locations and the excluded folders
are private, so they live in the ignored research/local/holdout-r2/sources.json; metadata.json
records only that file's SHA256. Content of r1 is excluded through its manifests.

sources.json: {"bases": {"<label>": "<absolute dir>", ...},
               "exclude": ["<label>/<path below the base>", ...]}
A root is a direct child of a base. A group is '<label>/<root>/<child>': a direct child of a root
(directory or file); a file directly in a base is its own group. Excluded paths are pruned with
their subtree, and an exclude entry that matches nothing is an error.

Rules (fixed before any compression run):
  * regular files only, never following symlinks or junctions; empty files are skipped; memory
    snapshots, dumps and hibernation / page files (SNAPSHOT suffixes and SYSTEM_FILES names) are
    skipped before any pool is filled; so are restricted names: layout files (LAYOUT suffixes, also
    with .gz) and any path matching FOUNDRY or PRIVATE (NearLink work, kept on this PC by the user);
  * class of a file: MEDIA suffix -> media; FONT suffix -> redundant; otherwise the first 8 KiB are
    read: "confidential" together with "non-disclosure" or the word "NDA" (any case) -> restricted,
    never taken; no NUL byte and valid UTF-8 (a character cut at the end allowed) -> text, else
    binary;
  * the three large pools are filled first, in this order:
    - large-file: single files of 1 GiB .. 8 GiB whose suffix is not MEDIA, ordered by
      sha256("holdout-r2:large-file:<path>"), taken while the pool stays <= 8 GiB;
    - large-unpacked: .tar.xz / .txz files whose uncompressed size (xz --robot -l) is 1 GiB .. 4 GiB,
      ordered by sha256("holdout-r2:large-unpacked:<path>"), taken while the pool stays <= 4 GiB;
      each is unpacked (regular members only, tarfile filter 'data'; links, empty and refused members
      skipped) to unpacked-<12-hex alias>/ and its members go through the same restricted checks;
    - large-folder: groups of 100 .. 50 000 files totalling 1 GiB .. 4 GiB (every class), ordered by
      sha256("holdout-r2:large-folder:<group>"), taken whole while the pool stays <= 4 GiB; a group
      holding a large-file or large-unpacked source is not a candidate;
  * pools text, binary, media, redundant: files of that class, 1 B .. 128 MiB, cap 512 MiB per pool;
    groups ordered by sha256("holdout-r2:<pool>:<group>"); a group with more than 50 000 files or
    more than 64 GiB (before classing) is skipped unread; so is a group taken by large-folder; a
    large-unpacked source is never taken; a group whose class bytes do not fit in what is left of
    the cap is skipped; otherwise all its files of that class are taken;
  * content whose SHA256 appears in any manifest under research/datasets (every dev, holdout and test
    set) is dropped after selection; so are unreadable files;
  * every path passes seedarc_path_check (ADR-0005) and a casefold() collision filter; the whole set
    passes the production manifest check (--manifest).
Tree layout: <pool>/<base label>/<path below the base>. Files are copied (copy2) to the ignored
research/local/holdout-r2/files/ and checked by SHA256. Committed manifests carry only an id, size,
SHA256 and a 12-hex group alias, never paths or names.

  python -I -B research/scripts/holdout_r2.py --path-check <seedarc_path_check>
  python -I -B research/scripts/holdout_r2.py --check
"""
import argparse
import codecs
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[2]
NAME = 'holdout-r2'
LOCAL = ROOT / 'research/local' / NAME
FILES = LOCAL / 'files'
SOURCES = LOCAL / 'sources.json'
META = ROOT / 'research/datasets' / NAME
KiB, MiB, GiB = 1024, 1024 ** 2, 1024 ** 3
POOL_CAP = 512 * MiB
FILE_MAX = 128 * MiB
LARGE = {'large-file': (1 * GiB, 8 * GiB, 8 * GiB), 'large-unpacked': (1 * GiB, 4 * GiB, 4 * GiB),
         'large-folder': (1 * GiB, 4 * GiB, 4 * GiB)}  # (min, max, pool cap)
FOLDER_MIN_FILES = 100
GROUP_MAX_FILES, GROUP_MAX_BYTES = 50_000, 64 * GiB
SNIFF = 8 * KiB
POOLS = ['text', 'binary', 'media', 'redundant']
ALL_POOLS = POOLS + list(LARGE)
UNPACK = LOCAL / 'unpacked'
LAYOUT = {'.gds', '.gds2', '.gdsii', '.oas', '.oasis'}
FOUNDRY = re.compile(r'tsmc|tcbn\d|tphn\d|tpdn\d|ts[1-9]n\d\d', re.I)
NDA_WORD = re.compile(rb'\bnda\b')
PRIVATE = re.compile(r'星闪|nearlink|sparklink', re.I)  # user 2026-12-09: never leaves this PC
MEDIA = {'.mkv', '.mp4', '.rmvb', '.mov', '.avi', '.webm', '.flac', '.mp3', '.ogg', '.m4a', '.aac', '.opus',
         '.jpg', '.jpeg', '.png', '.gif', '.webp', '.heic', '.zip', '.zipx', '.7z', '.rar', '.gz', '.tgz',
         '.xz', '.txz', '.zst', '.lz4', '.bz2', '.cab', '.apk', '.jar', '.nupkg', '.whl', '.crate', '.docx',
         '.pptx', '.xlsx', '.pack', '.woff', '.woff2'}
FONT = {'.ttf', '.ttc', '.otf'}
SNAPSHOT = {'.vmem', '.vmss', '.vmsn', '.dmp', '.hdmp', '.mdmp'}
SYSTEM_FILES = {'hiberfil.sys', 'pagefile.sys', 'swapfile.sys'}
HEX64 = re.compile(r'\b[0-9a-f]{64}\b')


def sha_file(path):
    with open(path, 'rb') as s:
        return hashlib.file_digest(s, 'sha256').hexdigest()


def key(*parts):
    return hashlib.sha256(':'.join((NAME,) + parts).encode()).hexdigest()


def walk(base, label, exclude, hits):
    """(rel, path) of regular files under base, never following symlinks or junctions; excluded
    paths ('<label>/<path>') are pruned with their subtree and counted in hits."""
    stack = [(base, label)]
    while stack:
        d, drel = stack.pop()
        try:
            it = list(os.scandir(d))
        except OSError:
            continue
        for e in it:
            p = Path(e.path)
            rel = drel + '/' + e.name
            if rel in exclude:
                hits[rel] += 1
                continue
            try:
                if e.is_symlink() or p.is_junction():
                    continue
                if e.is_dir(follow_symlinks=False):
                    stack.append((p, rel))
                elif e.is_file(follow_symlinks=False):
                    yield rel, p
            except OSError:
                continue


def load_sources():
    cfg = json.loads(SOURCES.read_text(encoding='utf-8'))
    bases = {label: Path(p) for label, p in cfg['bases'].items()}
    exclude = set(cfg['exclude'])
    for label, p in bases.items():
        if not p.is_dir():
            raise SystemExit(f'missing base {label}')
    return bases, exclude, hashlib.sha256(SOURCES.read_bytes()).hexdigest()


def restricted_name(rel):
    name = rel.lower()
    stem = name[:-3] if name.endswith('.gz') else name
    return os.path.splitext(stem)[1] in LAYOUT or FOUNDRY.search(rel) is not None \
        or PRIVATE.search(rel) is not None


def enumerate_files(bases, exclude):
    """All files as (rel, src, size, group); rel is '<label>/<path below base>'."""
    rows, excluded_hits, snapshots, restricted = [], defaultdict(int), 0, 0
    for label, base in bases.items():
        for rel, p in walk(base, label, exclude, excluded_hits):
            if p.suffix.lower() in SNAPSHOT or p.name.lower() in SYSTEM_FILES:
                snapshots += 1
                continue
            if restricted_name(rel):
                restricted += 1
                continue
            try:
                n = p.stat().st_size
            except OSError:
                continue
            rows.append(dict(rel=rel, src=p, size=n, group='/'.join(rel.split('/')[:3])))
    missing = sorted(x for x in exclude if not excluded_hits.get(x))
    if missing:
        raise SystemExit(f'{len(missing)} exclude entries match nothing; fix sources.json')
    return rows, dict(exclude_entries_matched=len(excluded_hits), snapshots_skipped=snapshots,
                      restricted_names_skipped=restricted)


def classify(row):
    suffix = row['src'].suffix.lower()
    if suffix in MEDIA:
        return 'media'
    if suffix in FONT:
        return 'redundant'
    try:
        with open(row['src'], 'rb') as s:
            head = s.read(SNIFF)
    except OSError:
        return None
    low = head.lower()
    if b'confidential' in low and (b'non-disclosure' in low or NDA_WORD.search(low)):
        return 'restricted'
    if b'\x00' in head:
        return 'binary'
    try:
        codecs.getincrementaldecoder('utf-8')().decode(head, final=False)
    except UnicodeDecodeError:
        return 'binary'
    return 'text'


def known_hashes():
    found, files = set(), []
    for f in sorted((ROOT / 'research/datasets').rglob('*')):
        if f.is_file() and f.suffix in ('.tsv', '.json') and NAME not in f.parts:
            files.append(f.relative_to(ROOT).as_posix())
            found |= set(HEX64.findall(f.read_text(encoding='utf-8')))
    if not files:
        raise SystemExit('no dataset manifests found')
    return found, files


def class_of(r):
    if 'class' not in r:
        r['class'] = classify(r)
    return r['class']


def xz_size(path):
    """Uncompressed bytes of an .xz file from its index, or None."""
    out = subprocess.run(['xz', '--robot', '-l', str(path)], capture_output=True, text=True)
    for line in out.stdout.splitlines():
        if line.startswith('totals\t') and out.returncode == 0:
            return int(line.split('\t')[4])
    return None


def unpack(src, dest):
    """Regular, non-empty members of a .tar.xz extracted under dest: [(member path, file, size)], skipped."""
    out, skipped = [], 0
    with tarfile.open(src, 'r:xz') as tf:
        for m in tf:
            parts = [x for x in m.name.split('/') if x not in ('', '.')]
            if not m.isfile() or m.size == 0 or not parts:
                skipped += 1
                continue
            try:
                tf.extract(m, dest, filter='data')
            except (tarfile.FilterError, OSError):
                skipped += 1
                continue
            p = dest.joinpath(*parts)
            if not p.is_file() or p.stat().st_size != m.size:
                skipped += 1
                continue
            out.append(('/'.join(parts), p, m.size))
    return out, skipped


def select_large(rows, by_group, stats):
    chosen, used_src, used_groups = [], set(), set()
    lo, hi, cap = LARGE['large-file']
    cand = [r for r in rows if lo <= r['size'] <= hi and r['src'].suffix.lower() not in MEDIA]
    total = picked = restricted = 0
    for r in sorted(cand, key=lambda r: key('large-file', r['rel'])):
        if total + r['size'] > cap:
            continue
        if class_of(r) in ('restricted', None):
            restricted += 1
            continue
        chosen.append(dict(r, pool='large-file'))
        used_src.add(r['rel'])
        total += r['size']
        picked += 1
    stats['large-file'] = dict(candidates=len(cand), files_taken=picked, restricted=restricted,
                               selected_bytes=total)

    lo, hi, cap = LARGE['large-unpacked']
    packs = [r for r in rows if r['src'].name.lower().endswith(('.tar.xz', '.txz'))]
    cand = []
    for r in packs:
        n = xz_size(r['src'])
        if n is not None and lo <= n <= hi:
            cand.append((r, n))
    total = picked = restricted = skipped = 0
    for r, n in sorted(cand, key=lambda x: key('large-unpacked', x[0]['rel'])):
        if total + n > cap:
            continue
        alias = key('large-unpacked', r['rel'])[:12]
        members, s = unpack(r['src'], UNPACK / alias)
        skipped += s
        for name, p, size in members:
            m = dict(rel=f'unpacked-{alias}/{name}', src=p, size=size, group=f'unpacked/{alias}')
            if restricted_name(m['rel']) or class_of(m) in ('restricted', None):
                restricted += 1
                continue
            chosen.append(dict(m, pool='large-unpacked'))
            total += size
        used_src.add(r['rel'])
        picked += 1
    stats['large-unpacked'] = dict(packs_seen=len(packs), candidates=len(cand), packs_taken=picked,
                                   members_skipped=skipped, restricted=restricted, selected_bytes=total)

    lo, hi, cap = LARGE['large-folder']
    cand = []
    for g, members in by_group.items():
        size = sum(r['size'] for r in members)
        if FOLDER_MIN_FILES <= len(members) <= GROUP_MAX_FILES and lo <= size <= hi \
                and not any(r['rel'] in used_src for r in members):
            cand.append((g, size))
    total = picked = restricted = 0
    for g, size in sorted(cand, key=lambda x: key('large-folder', x[0])):
        if total + size > cap:
            continue
        for r in by_group[g]:
            if r['size'] < 1 or class_of(r) in ('restricted', None):
                restricted += r['size'] >= 1
                continue
            chosen.append(dict(r, pool='large-folder'))
            total += r['size']
        used_groups.add(g)
        picked += 1
    stats['large-folder'] = dict(candidates=len(cand), groups_taken=picked, restricted=restricted,
                                 selected_bytes=total)
    return chosen, used_src, used_groups


def select(rows, report):
    by_group = defaultdict(list)
    for r in rows:
        by_group[r['group']].append(r)
    stats = {}
    chosen, used_src, used_groups = select_large(rows, by_group, stats)
    for pool in POOLS:
        total, taken, skipped_big, skipped_fit = 0, 0, 0, 0
        for g in sorted(by_group, key=lambda g: key(pool, g)):
            members = by_group[g]
            if g in used_groups:
                continue
            if len(members) > GROUP_MAX_FILES or sum(r['size'] for r in members) > GROUP_MAX_BYTES:
                skipped_big += 1
                continue
            part = []
            for r in members:
                if 1 <= r['size'] <= FILE_MAX and r['rel'] not in used_src:
                    if class_of(r) == pool:
                        part.append(r)
            size = sum(r['size'] for r in part)
            if not part:
                continue
            if total + size > POOL_CAP:
                skipped_fit += 1
                continue
            for r in part:
                chosen.append(dict(r, pool=pool))
            total += size
            taken += 1
        stats[pool] = dict(groups_taken=taken, groups_skipped_too_big=skipped_big,
                           groups_skipped_no_fit=skipped_fit, selected_bytes=total)
    stats['restricted_content_seen'] = sum(1 for r in rows if r.get('class') == 'restricted')
    report['selection'] = stats
    return chosen


def path_verdicts(tool, paths, manifest=False):
    data = ''.join(p + '\n' for p in paths).encode('utf-8')
    out = subprocess.run([tool] + (['--manifest'] if manifest else []), input=data, capture_output=True,
                         check=True).stdout.decode('utf-8')
    if manifest:
        return out.strip()
    return {line.split('\t', 1)[1]: line.split('\t', 1)[0] for line in out.splitlines() if line}


def casefold_drop(rows):
    keys = defaultdict(set)
    for r in rows:
        parts = r['tree'].split('/')
        for i in range(1, len(parts) + 1):
            keys['/'.join(parts[:i]).casefold()].add('/'.join(parts[:i]))
    bad = {k for k, v in keys.items() if len(v) > 1}
    keep = [r for r in rows if not any('/'.join(r['tree'].split('/')[:i]).casefold() in bad
                                       for i in range(1, len(r['tree'].split('/')) + 1))]
    return keep, len(rows) - len(keep)


def pool_stats(rows):
    seen, dup = set(), 0
    suffix = defaultdict(int)
    for r in sorted(rows, key=lambda r: r['tree']):
        if r['sha'] in seen:
            dup += r['size']
        seen.add(r['sha'])
        suffix[r['src'].suffix.lower() or '(none)'] += r['size']
    top = sorted(suffix.items(), key=lambda kv: -kv[1])[:10]
    return dict(files=len(rows), bytes=sum(r['size'] for r in rows), distinct_contents=len(seen),
                duplicate_bytes=dup, largest_file=max((r['size'] for r in rows), default=0),
                groups=len({r['group'] for r in rows}), top_suffixes_by_bytes=dict(top))


def build(tool):
    if FILES.exists() or META.exists() or UNPACK.exists():
        raise SystemExit('refuse to overwrite an existing dataset build')
    if not shutil.which('xz'):
        raise SystemExit('xz not found on PATH')
    bases, exclude, sources_sha = load_sources()
    report = dict(dataset=NAME, scope='one-time holdout; evaluate once (research/ideas/holdout-r2.md)',
                  rules=__doc__, sources_json_sha256=sources_sha, base_labels=sorted(bases),
                  exclude_entries=len(exclude), pool_cap=POOL_CAP, file_max=FILE_MAX,
                  large={p: dict(min=a, max=b, cap=c) for p, (a, b, c) in LARGE.items()},
                  folder_min_files=FOLDER_MIN_FILES, layout_suffixes=sorted(LAYOUT),
                  foundry_pattern=FOUNDRY.pattern, private_pattern_count=len(PRIVATE.pattern.split('|')),
                  group_limits=dict(files=GROUP_MAX_FILES, bytes=GROUP_MAX_BYTES), sniff_bytes=SNIFF,
                  media_suffixes=sorted(MEDIA), font_suffixes=sorted(FONT),
                  snapshot_suffixes=sorted(SNAPSHOT), system_files=sorted(SYSTEM_FILES))
    rows, enum = enumerate_files(bases, exclude)
    report['enumeration'] = dict(enum, files=len(rows), bytes=sum(r['size'] for r in rows))
    print(f'enumerated {len(rows)} files', file=sys.stderr, flush=True)
    chosen = select(rows, report)
    print(f'selected {len(chosen)} files', file=sys.stderr, flush=True)
    known, known_files = known_hashes()
    report['known_manifests'] = known_files
    drops = defaultdict(lambda: defaultdict(int))
    clean = []
    for r in chosen:
        try:
            r['sha'] = sha_file(r['src'])
        except OSError:
            drops[r['pool']]['unreadable'] += 1
            continue
        if r['sha'] in known:
            drops[r['pool']]['known_content'] += 1
            continue
        r['tree'] = f"{r['pool']}/{r['rel']}"
        clean.append(r)
    verdicts = path_verdicts(tool, [r['tree'] for r in clean])
    for r in clean:
        if verdicts.get(r['tree']) != 'ok':
            drops[r['pool']]['path_rejected'] += 1
    clean = [r for r in clean if verdicts.get(r['tree']) == 'ok']
    clean, n_case = casefold_drop(clean)
    report['dropped'] = {p: dict(v) for p, v in sorted(drops.items())}
    report['casefold_dropped'] = n_case
    check = path_verdicts(tool, [r['tree'] for r in clean], manifest=True)
    report['manifest_check'] = check
    if not check.startswith('ok'):
        raise SystemExit('manifest check failed: ' + check)
    clean.sort(key=lambda r: r['tree'])
    report['pools'] = {p: pool_stats([r for r in clean if r['pool'] == p]) for p in ALL_POOLS}
    report['all'] = pool_stats(clean)
    for r in clean:
        dst = FILES / r['tree']
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(r['src'], dst)
        if dst.stat().st_size != r['size'] or sha_file(dst) != r['sha']:
            raise SystemExit('copy changed ' + r['tree'])
    if UNPACK.exists():
        shutil.rmtree(UNPACK)  # staging only; the taken members were copied and checked above
    META.mkdir(parents=True)
    local_lines = []
    for pool in ALL_POOLS:
        lines = []
        for i, r in enumerate(x for x in clean if x['pool'] == pool):
            fid = f'{pool}-{i:06d}'
            lines.append(f"{fid}\t{r['size']}\t{r['sha']}\t{key(r['group'])[:12]}\n")
            local_lines.append(f"{fid}\t{r['tree']}\t{r['size']}\t{r['sha']}\t{r['src']}\n")
        text = ''.join(lines)
        (META / f'{pool}.tsv').write_text(text, encoding='utf-8', newline='\n')
        report['pools'][pool]['manifest_sha256'] = hashlib.sha256(text.encode()).hexdigest()
    (LOCAL / 'local-manifest.tsv').write_text(''.join(local_lines), encoding='utf-8', newline='\n')
    (META / 'metadata.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n',
                                        encoding='utf-8', newline='\n')
    print(json.dumps({k: report[k] for k in ['enumeration', 'selection', 'dropped', 'pools']}, indent=1))


def check():
    known, _ = known_hashes()
    local = {}
    for line in (LOCAL / 'local-manifest.tsv').read_text(encoding='utf-8').splitlines():
        fid, tree, size, digest, _src = line.split('\t')
        local[fid] = (tree, int(size), digest)
    n = 0
    for pool in ALL_POOLS:
        for line in (META / f'{pool}.tsv').read_text(encoding='utf-8').splitlines():
            fid, size, digest, _alias = line.split('\t')
            tree, lsize, ldigest = local[fid]
            if digest in known:
                raise SystemExit('known content in ' + fid)
            p = FILES / tree
            if (int(size), digest) != (lsize, ldigest) or not p.is_file() or p.stat().st_size != lsize \
                    or sha_file(p) != digest:
                raise SystemExit('local copy differs: ' + fid)
            n += 1
    extra = sum(1 for p in FILES.rglob('*') if p.is_file()) - n
    if extra or n != len(local):
        raise SystemExit(f'{extra} files not in the manifests')
    print(f'ok: {n} files, no content shared with other datasets')


if __name__ == '__main__':
    a = argparse.ArgumentParser()
    a.add_argument('--path-check')
    a.add_argument('--check', action='store_true')
    a = a.parse_args()
    if a.check:
        check()
    elif a.path_check:
        build(str(Path(a.path_check).resolve(strict=True)))
    else:
        sys.exit('usage: --path-check TOOL | --check')
