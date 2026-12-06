# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r1: one-time evaluation set for the five tiers and the constraint rules.

Plan: research/ideas/holdout-r1.md. Sources are the user's own folders (choice 2026-12-06). Their
locations and the excluded folders are private, so they live in the ignored
research/local/holdout-r1/sources.json; metadata.json records only that file's SHA256.

sources.json: {"bases": {"<label>": "<absolute dir>", ...},
               "exclude": ["<label>/<path below the base>", ...]}
A root is a direct child of a base. A group is '<label>/<root>/<child>': a direct child of a root
(directory or file); a file directly in a base is its own group. Excluded paths are pruned with
their subtree, and an exclude entry that matches nothing is an error.

Rules (fixed before any compression run):
  * regular files only, never following symlinks or junctions; empty files are skipped;
  * class of a file: MEDIA suffix -> media; FONT suffix -> redundant; otherwise the first 8 KiB are
    read: no NUL byte and valid UTF-8 (a character cut at the end allowed) -> text, else binary;
  * pools text, binary, media, redundant: files of that class, 1 B .. 128 MiB, cap 512 MiB per pool;
    groups ordered by sha256("holdout-r1:<pool>:<group>"); a group with more than 50 000 files or
    more than 64 GiB (before classing) is skipped unread; a group whose class bytes do not fit in
    what is left of the cap is skipped; otherwise all its files of that class are taken;
  * pool large: files of 1 GiB .. 2 GiB whose suffix is not MEDIA, ordered by
    sha256("holdout-r1:large:<path>"), taken while the pool stays <= 2 GiB;
  * content whose SHA256 appears in any manifest under research/datasets (every dev, holdout and test
    set) is dropped after selection; so are unreadable files;
  * every path passes seedarc_path_check (ADR-0005) and a casefold() collision filter; the whole set
    passes the production manifest check (--manifest).
Tree layout: <pool>/<base label>/<path below the base>. Files are copied (copy2) to the ignored
research/local/holdout-r1/files/ and checked by SHA256. Committed manifests carry only an id, size,
SHA256 and a 12-hex group alias, never paths or names.

  python -I -B research/scripts/holdout_r1.py --path-check <seedarc_path_check>
  python -I -B research/scripts/holdout_r1.py --check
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

ROOT = Path(__file__).resolve().parents[2]
NAME = 'holdout-r1'
LOCAL = ROOT / 'research/local' / NAME
FILES = LOCAL / 'files'
SOURCES = LOCAL / 'sources.json'
META = ROOT / 'research/datasets' / NAME
KiB, MiB, GiB = 1024, 1024 ** 2, 1024 ** 3
POOL_CAP = 512 * MiB
FILE_MAX = 128 * MiB
LARGE_MIN, LARGE_MAX, LARGE_CAP = 1 * GiB, 2 * GiB, 2 * GiB
GROUP_MAX_FILES, GROUP_MAX_BYTES = 50_000, 64 * GiB
SNIFF = 8 * KiB
POOLS = ['text', 'binary', 'media', 'redundant']
MEDIA = {'.mkv', '.mp4', '.rmvb', '.mov', '.avi', '.webm', '.flac', '.mp3', '.ogg', '.m4a', '.aac', '.opus',
         '.jpg', '.jpeg', '.png', '.gif', '.webp', '.heic', '.zip', '.zipx', '.7z', '.rar', '.gz', '.tgz',
         '.xz', '.txz', '.zst', '.lz4', '.bz2', '.cab', '.apk', '.jar', '.nupkg', '.whl', '.crate', '.docx',
         '.pptx', '.xlsx', '.pack', '.woff', '.woff2'}
FONT = {'.ttf', '.ttc', '.otf'}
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


def enumerate_files(bases, exclude):
    """All files as (rel, src, size, group); rel is '<label>/<path below base>'."""
    rows, excluded_hits = [], defaultdict(int)
    for label, base in bases.items():
        for rel, p in walk(base, label, exclude, excluded_hits):
            try:
                n = p.stat().st_size
            except OSError:
                continue
            rows.append(dict(rel=rel, src=p, size=n, group='/'.join(rel.split('/')[:3])))
    missing = sorted(x for x in exclude if not excluded_hits.get(x))
    if missing:
        raise SystemExit(f'{len(missing)} exclude entries match nothing; fix sources.json')
    return rows, dict(exclude_entries_matched=len(excluded_hits))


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


def select(rows, report):
    by_group = defaultdict(list)
    for r in rows:
        by_group[r['group']].append(r)
    chosen, stats = [], {}
    for pool in POOLS:
        total, taken, skipped_big, skipped_fit = 0, 0, 0, 0
        for g in sorted(by_group, key=lambda g: key(pool, g)):
            members = by_group[g]
            if len(members) > GROUP_MAX_FILES or sum(r['size'] for r in members) > GROUP_MAX_BYTES:
                skipped_big += 1
                continue
            part = []
            for r in members:
                if 1 <= r['size'] <= FILE_MAX:
                    if 'class' not in r:
                        r['class'] = classify(r)
                    if r['class'] == pool:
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
    total = 0
    large = [r for r in rows if LARGE_MIN <= r['size'] <= LARGE_MAX and r['src'].suffix.lower() not in MEDIA]
    picked = 0
    for r in sorted(large, key=lambda r: key('large', r['rel'])):
        if total + r['size'] <= LARGE_CAP:
            chosen.append(dict(r, pool='large'))
            total += r['size']
            picked += 1
    stats['large'] = dict(candidates=len(large), files_taken=picked, selected_bytes=total)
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
    if FILES.exists() or META.exists():
        raise SystemExit('refuse to overwrite an existing dataset build')
    bases, exclude, sources_sha = load_sources()
    report = dict(dataset=NAME, scope='one-time holdout; evaluate once (research/ideas/holdout-r1.md)',
                  rules=__doc__, sources_json_sha256=sources_sha, base_labels=sorted(bases),
                  exclude_entries=len(exclude), pool_cap=POOL_CAP, file_max=FILE_MAX,
                  large=dict(min=LARGE_MIN, max=LARGE_MAX, cap=LARGE_CAP),
                  group_limits=dict(files=GROUP_MAX_FILES, bytes=GROUP_MAX_BYTES), sniff_bytes=SNIFF,
                  media_suffixes=sorted(MEDIA), font_suffixes=sorted(FONT))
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
    report['pools'] = {p: pool_stats([r for r in clean if r['pool'] == p]) for p in POOLS + ['large']}
    report['all'] = pool_stats(clean)
    for r in clean:
        dst = FILES / r['tree']
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(r['src'], dst)
        if dst.stat().st_size != r['size'] or sha_file(dst) != r['sha']:
            raise SystemExit('copy changed ' + r['tree'])
    META.mkdir(parents=True)
    local_lines = []
    for pool in POOLS + ['large']:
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
    for pool in POOLS + ['large']:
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
