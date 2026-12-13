# SPDX-License-Identifier: GPL-3.0-or-later
"""holdout-r3: one-time evaluation set for the five tiers of seed mapping revision 5 (ADR-0019,
every tier with the per-file x86 filter). Plan and pre-registered verdicts:
research/ideas/holdout-r3.md. Built from bin_local_dev_r1.py (enumeration, group skipping, checks)
and holdout_r2.py (classes); both scripts stay unchanged as evidence of their sets.

Sources: the user's Music, Desktop and Downloads folders (local test data, user 2026-12-04), with
the excludes of bin-local-dev-r1. Locations and excludes are private and live in the ignored
research/local/holdout-r3/sources.json; metadata.json records only its SHA256. Local only: the set
is never uploaded.

Rules (fixed before any compression measurement on this set):
  * regular files only, never following symlinks or junctions; empty files skipped; memory
    snapshots, dumps and hibernation / page files skipped; restricted names (layout suffixes,
    foundry names, NearLink work: the holdout-r2 patterns) are never read;
  * groups are '<label>/<root>/<child>' as in holdout-r2. Every group that gave any file to
    holdout-r1, holdout-r2 or bin-local-dev-r1 is skipped whole;
  * class, in this order:
    - restricted: "confidential" together with "non-disclosure" or the word NDA in the first 8 KiB;
      never taken;
    - image: larger than 4096 bytes and the first 4096 bytes classify as an x86 image by the rule of
      ADR-0019 item 1 (the rule of core/codec/x86_filter.cpp): PE whose header pointer leaves its 6
      signature and machine bytes inside the 4096, machine 0x8664 / 0x014c; ELF type 2 / 3, machine
      62 / 3; Mach-O 0xfeedfacf little-endian with cputype 0x01000007. Packed files and installers
      are not excluded;
    - media: MEDIA suffix; redundant: FONT suffix (both lists as holdout-r2);
    - text: no NUL byte in the first 8 KiB and valid UTF-8 (a character cut at the end allowed);
    - binary: everything else.
    So no file outside the image pool is one the x86 rule filters;
  * pools image, text, binary, media, redundant: cap 512 MiB each; files 1 B .. 128 MiB (image:
    4097 B .. 128 MiB). Groups in order of sha256("holdout-r3:<pool>:<group>"); a group gives at
    most 64 MiB to a pool, its files of that class in order of sha256("holdout-r3:file:<path>"),
    skipping a file that does not fit; a group with more than 50 000 files is skipped unread;
    filling stops when less than 1 MiB of the cap is left (later groups are tried until then);
  * content whose SHA256 appears in any manifest under research/datasets is dropped after
    selection (no refill); so are unreadable files;
  * every path passes seedarc_path_check (ADR-0005) and a casefold() collision filter; the whole set
    passes the production manifest check (--manifest).
Tree layout: <pool>/<base label>/<path below the base>. Files are copied (copy2) to the ignored
research/local/holdout-r3/files/ and checked by SHA256. Committed manifests carry only an id, size,
SHA256, a 12-hex group alias and, for images, the class detail (pe-x64, elf-x86, ...).

  python -I -B research/scripts/holdout_r3.py --path-check <seedarc_path_check>
  python -I -B research/scripts/holdout_r3.py --check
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
NAME = 'holdout-r3'
LOCAL = ROOT / 'research/local' / NAME
FILES = LOCAL / 'files'
SOURCES = LOCAL / 'sources.json'
META = ROOT / 'research/datasets' / NAME
USED = [ROOT / 'research/local/holdout-r1/local-manifest.tsv',
        ROOT / 'research/local/holdout-r2/local-manifest.tsv',
        ROOT / 'research/local/bin-local-dev-r1/local-manifest.tsv']
KiB, MiB = 1024, 1024 ** 2
POOLS = ['image', 'text', 'binary', 'media', 'redundant']
POOL_CAP = 512 * MiB
GROUP_CAP = 64 * MiB
FILE_MAX = 128 * MiB
HEAD = 4096  # ADR-0019: x86_head_bytes
GROUP_MAX_FILES = 50_000
SNIFF = 8 * KiB
MEDIA = {'.mkv', '.mp4', '.rmvb', '.mov', '.avi', '.webm', '.flac', '.mp3', '.ogg', '.m4a', '.aac', '.opus',
         '.jpg', '.jpeg', '.png', '.gif', '.webp', '.heic', '.zip', '.zipx', '.7z', '.rar', '.gz', '.tgz',
         '.xz', '.txz', '.zst', '.lz4', '.bz2', '.cab', '.apk', '.jar', '.nupkg', '.whl', '.crate', '.docx',
         '.pptx', '.xlsx', '.pack', '.woff', '.woff2'}
FONT = {'.ttf', '.ttc', '.otf'}
SNAPSHOT = {'.vmem', '.vmss', '.vmsn', '.dmp', '.hdmp', '.mdmp'}
SYSTEM_FILES = {'hiberfil.sys', 'pagefile.sys', 'swapfile.sys'}
LAYOUT = {'.gds', '.gds2', '.gdsii', '.oas', '.oasis'}
FOUNDRY = re.compile(r'tsmc|tcbn\d|tphn\d|tpdn\d|ts[1-9]n\d\d', re.I)
NDA_WORD = re.compile(rb'\bnda\b')
PRIVATE = re.compile(r'星闪|nearlink|sparklink', re.I)  # user 2026-12-09: never leaves this PC
HEX64 = re.compile(r'\b[0-9a-f]{64}\b')
PE_MACHINES = {0x8664: 'x64', 0x14c: 'x86'}
ELF_MACHINES = {62: 'x64', 3: 'x86'}


def sha_file(path):
    with open(path, 'rb') as s:
        return hashlib.file_digest(s, 'sha256').hexdigest()


def key(*parts):
    return hashlib.sha256(':'.join((NAME,) + parts).encode()).hexdigest()


def walk(base, label, exclude, hits):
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
    for label, p in bases.items():
        if not p.is_dir():
            raise SystemExit(f'missing base {label}')
    return bases, set(cfg['exclude']), hashlib.sha256(SOURCES.read_bytes()).hexdigest()


def skipped_name(rel):
    name = rel.lower()
    base = name.rsplit('/', 1)[-1]
    stem = name[:-3] if name.endswith('.gz') else name
    return (os.path.splitext(name)[1] in SNAPSHOT or base in SYSTEM_FILES
            or os.path.splitext(stem)[1] in LAYOUT or FOUNDRY.search(rel) is not None
            or PRIVATE.search(rel) is not None)


def used_groups():
    groups = set()
    for m in USED:
        for line in m.read_text(encoding='utf-8').splitlines():
            parts = line.split('\t')[1].split('/')[1:]  # drop the pool
            if parts and not parts[0].startswith('unpacked-'):
                groups.add('/'.join(parts[:3]))
    return groups


def u16(b, at):
    return int.from_bytes(b[at:at + 2], 'little') if len(b) >= at + 2 else None


def u32(b, at):
    return int.from_bytes(b[at:at + 4], 'little') if len(b) >= at + 4 else None


def x86_image(head):
    """The ADR-0019 rule on the first 4096 bytes: '' when not an x86 image, else the detail."""
    if head[:2] == b'MZ':
        if len(head) < 0x40:
            return ''
        off = u32(head, 0x3c)
        if off <= len(head) - 6 and head[off:off + 4] == b'PE\0\0' and u16(head, off + 4) in PE_MACHINES:
            return 'pe-' + PE_MACHINES[u16(head, off + 4)]
        return ''
    if head[:4] == b'\x7fELF' and len(head) >= 20:
        if u16(head, 16) in (2, 3) and u16(head, 18) in ELF_MACHINES:
            return 'elf-' + ELF_MACHINES[u16(head, 18)]
        return ''
    if head[:4] == b'\xcf\xfa\xed\xfe' and len(head) >= 8 and u32(head, 4) == 0x01000007:
        return 'macho-x64'
    return ''


def classify(r):
    if 'class' in r:
        return r['class']
    r['detail'] = ''
    try:
        with open(r['src'], 'rb') as s:
            head = s.read(SNIFF)
    except OSError:
        r['class'] = None
        return None
    low = head.lower()
    suffix = r['src'].suffix.lower()
    if b'confidential' in low and (b'non-disclosure' in low or NDA_WORD.search(low)):
        r['class'] = 'restricted'
    elif r['size'] > HEAD and (detail := x86_image(head[:HEAD])):
        r['class'], r['detail'] = 'image', detail
    elif suffix in MEDIA:
        r['class'] = 'media'
    elif suffix in FONT:
        r['class'] = 'redundant'
    elif b'\x00' in head:
        r['class'] = 'binary'
    else:
        try:
            codecs.getincrementaldecoder('utf-8')().decode(head, final=False)
            r['class'] = 'text'
        except UnicodeDecodeError:
            r['class'] = 'binary'
    return r['class']


def known_hashes():
    found, files = set(), []
    for f in sorted((ROOT / 'research/datasets').rglob('*')):
        if f.is_file() and f.suffix in ('.tsv', '.json') and NAME not in f.parts:
            files.append(f.relative_to(ROOT).as_posix())
            found |= set(HEX64.findall(f.read_text(encoding='utf-8')))
    if not files:
        raise SystemExit('no dataset manifests found')
    return found, files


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
    suffix, detail = defaultdict(int), defaultdict(int)
    for r in sorted(rows, key=lambda r: r['tree']):
        if r['sha'] in seen:
            dup += r['size']
        seen.add(r['sha'])
        suffix[r['src'].suffix.lower() or '(none)'] += r['size']
        if r['detail']:
            detail[r['detail']] += r['size']
    top = sorted(suffix.items(), key=lambda kv: -kv[1])[:10]
    return dict(files=len(rows), bytes=sum(r['size'] for r in rows), distinct_contents=len(seen),
                duplicate_bytes=dup, largest_file=max((r['size'] for r in rows), default=0),
                groups=len({r['group'] for r in rows}), top_suffixes_by_bytes=dict(top),
                bytes_by_class_detail=dict(sorted(detail.items())))


def select(rows, skip_groups, report):
    by_group = defaultdict(list)
    for r in rows:
        by_group[r['group']].append(r)
    stats = dict(groups_seen=len(by_group), groups_used_before=len(set(by_group) & skip_groups))
    chosen = []
    for pool in POOLS:
        low = HEAD + 1 if pool == 'image' else 1
        total, taken, too_many = 0, 0, 0
        for g in sorted(by_group, key=lambda g: key(pool, g)):
            if g in skip_groups:
                continue
            members = by_group[g]
            if len(members) > GROUP_MAX_FILES:
                too_many += 1
                continue
            got = 0
            for r in sorted(members, key=lambda r: key('file', r['rel'])):
                if not low <= r['size'] <= FILE_MAX or classify(r) != pool:
                    continue
                if got + r['size'] > GROUP_CAP or total + r['size'] > POOL_CAP:
                    continue
                chosen.append(dict(r, pool=pool))
                got += r['size']
                total += r['size']
            taken += got > 0
            if total >= POOL_CAP - MiB:
                break
        stats[pool] = dict(groups_taken=taken, groups_skipped_too_many_files=too_many, selected_bytes=total)
    stats['restricted_content_seen'] = sum(1 for r in rows if r.get('class') == 'restricted')
    report['selection'] = stats
    return chosen


def build(tool):
    if FILES.exists() or META.exists():
        raise SystemExit('refuse to overwrite an existing dataset build')
    bases, exclude, sources_sha = load_sources()
    report = dict(dataset=NAME, scope='one-time holdout (research/ideas/holdout-r3.md); never for tuning',
                  rules=__doc__, sources_json_sha256=sources_sha, base_labels=sorted(bases),
                  exclude_entries=len(exclude), pool_cap=POOL_CAP, group_cap=GROUP_CAP, file_max=FILE_MAX,
                  head_bytes=HEAD, sniff_bytes=SNIFF, media_suffixes=sorted(MEDIA), font_suffixes=sorted(FONT),
                  layout_suffixes=sorted(LAYOUT), foundry_pattern=FOUNDRY.pattern,
                  private_pattern_count=len(PRIVATE.pattern.split('|')),
                  used_before=[p.relative_to(ROOT).as_posix().replace('local-manifest.tsv', '') for p in USED])
    hits = defaultdict(int)
    rows, skipped = [], 0
    for label, base in bases.items():
        for rel, p in walk(base, label, exclude, hits):
            if skipped_name(rel):
                skipped += 1
                continue
            try:
                n = p.stat().st_size
            except OSError:
                continue
            if n > 0:
                rows.append(dict(rel=rel, src=p, size=n, group='/'.join(rel.split('/')[:3])))
    missing = sorted(x for x in exclude if not hits.get(x))
    if missing:
        raise SystemExit(f'{len(missing)} exclude entries match nothing; fix sources.json')
    report['enumeration'] = dict(files=len(rows), bytes=sum(r['size'] for r in rows),
                                 exclude_entries_matched=len(hits), names_skipped=skipped)
    print(f'enumerated {len(rows)} files', file=sys.stderr, flush=True)
    chosen = select(rows, used_groups(), report)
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
    report['pools'] = {p: pool_stats([r for r in clean if r['pool'] == p]) for p in POOLS}
    report['all'] = pool_stats(clean)
    for r in clean:
        dst = FILES / r['tree']
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(r['src'], dst)
        if dst.stat().st_size != r['size'] or sha_file(dst) != r['sha']:
            raise SystemExit('copy changed ' + r['tree'])
    META.mkdir(parents=True)
    local_lines = []
    for pool in POOLS:
        lines = []
        for i, r in enumerate(x for x in clean if x['pool'] == pool):
            fid = f'{pool}-{i:06d}'
            lines.append(f"{fid}\t{r['size']}\t{r['sha']}\t{key(r['group'])[:12]}\t{r['detail']}\n")
            local_lines.append(f"{fid}\t{r['tree']}\t{r['size']}\t{r['sha']}\t{r['src']}\n")
        text = ''.join(lines)
        (META / f'{pool}.tsv').write_text(text, encoding='utf-8', newline='\n')
        report['pools'][pool]['manifest_sha256'] = hashlib.sha256(text.encode()).hexdigest()
    (LOCAL / 'local-manifest.tsv').write_text(''.join(local_lines), encoding='utf-8', newline='\n')
    (META / 'metadata.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n',
                                        encoding='utf-8', newline='\n')
    print(json.dumps({k: report[k] for k in ['enumeration', 'selection', 'dropped', 'pools']},
                     ensure_ascii=False, indent=1))


def check():
    known, _ = known_hashes()
    local = {}
    for line in (LOCAL / 'local-manifest.tsv').read_text(encoding='utf-8').splitlines():
        fid, tree, size, digest, _src = line.split('\t')
        local[fid] = (tree, int(size), digest)
    used = used_groups()
    n = 0
    for pool in POOLS:
        for line in (META / f'{pool}.tsv').read_text(encoding='utf-8').splitlines():
            fid, size, digest, _alias, detail = line.split('\t')
            tree, lsize, ldigest = local[fid]
            if digest in known:
                raise SystemExit('known content in ' + fid)
            if '/'.join(tree.split('/')[1:4]) in used:
                raise SystemExit('used group in ' + fid)
            p = FILES / tree
            if (int(size), digest) != (lsize, ldigest) or not p.is_file() or p.stat().st_size != lsize \
                    or sha_file(p) != digest:
                raise SystemExit('local copy differs: ' + fid)
            with open(p, 'rb') as s:
                head = s.read(HEAD)
            is_image = lsize > HEAD and x86_image(head) != ''
            if is_image != (pool == 'image') or (pool == 'image' and x86_image(head) != detail):
                raise SystemExit('class differs: ' + fid)
            n += 1
    extra = sum(1 for p in FILES.rglob('*') if p.is_file()) - n
    if extra or n != len(local):
        raise SystemExit(f'{extra} files not in the manifests')
    print(f'ok: {n} files, no content shared with other datasets, no group used before, '
          'x86 images exactly in the image pool')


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
