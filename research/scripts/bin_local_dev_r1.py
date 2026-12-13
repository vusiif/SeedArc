# SPDX-License-Identifier: GPL-3.0-or-later
"""bin-local-dev-r1: local dev set of x86 machine code, for the executable-filter (BCJ) and
frame-order studies of the smallest tier (research/ideas/smallest-order-filter-r0.md).

Why: dup-local-dev-r1 has only about 35 MB of x86-64 executables (rustup), too little to judge a
filter. The user asked for a binary dev set first (2026-12-13, "先补二进制数据集").

Sources: the user's Music, Desktop and Downloads folders, which the user allowed as local test data
(2026-12-04). Not the E: drive. Locations and excluded folders are private and live in the ignored
research/local/bin-local-dev-r1/sources.json (same shape as holdout-r2's); metadata.json records
only its SHA256. The excludes start from holdout-r2's (minus its E: entries) and add the SeedArc
GUI checkout.

Rules (fixed before any compression measurement on this set):
  * regular files only, never following symlinks or junctions; 4 KiB .. 64 MiB; restricted names
    (layout suffixes, foundry names, NearLink work: the holdout-r2 patterns) are never read;
  * groups are '<label>/<root>/<child>' as in holdout-r2. Every group that gave any file to
    holdout-r1 or holdout-r2 is skipped whole, so this dev set and those holdouts share no group;
  * class from the first 64 KiB (only for files whose suffix can hold code, CODE_SUFFIXES, or that
    have no suffix):
    - image: PE (MZ, PE\\0\\0) for x86-64 / i386; ELF executable or shared object for x86-64 / i386;
      thin Mach-O for x86-64;
    - object: COFF object (.obj, machine x86-64 / i386, also bigobj); ELF relocatable for x86-64 /
      i386; ar archives (!<arch>) named .lib / .a / .rlib;
    - other architectures (ARM, AArch64, ...) are counted, never taken;
    - "confidential" together with "non-disclosure" or the word NDA in the first 64 KiB: restricted;
  * packed check, on the whole file: zlib level 1 output / input > 0.90 -> packed, never taken
    (installers, self-extracting archives, UPX). Measured only for files of a group that is
    being taken;
  * pools image and object, cap 256 MiB each. Groups in order of sha256("bin-local-dev-r1:<pool>:
    <group>"); a group gives at most 32 MiB to a pool: its files of that class in order of
    sha256("bin-local-dev-r1:file:<path>"), skipping a file that does not fit; a group with more
    than 50 000 files is skipped unread; filling stops at the cap (a file that does not fit is
    skipped, later groups are still tried);
  * content whose SHA256 appears in any manifest under research/datasets is dropped after
    selection (no refill);
  * every path passes seedarc_path_check (ADR-0005) and a casefold() collision filter; the whole set
    passes the production manifest check (--manifest).
Tree layout: <pool>/<base label>/<path below the base>. Files are copied (copy2) to the ignored
research/local/bin-local-dev-r1/files/ and checked by SHA256. Committed manifests carry only an id,
size, SHA256, a 12-hex group alias and the class detail (pe-x64, elf-x64, coff-x64, ar, ...),
never paths or names.

  python -I -B research/scripts/bin_local_dev_r1.py --path-check <seedarc_path_check>
  python -I -B research/scripts/bin_local_dev_r1.py --check
"""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
NAME = 'bin-local-dev-r1'
LOCAL = ROOT / 'research/local' / NAME
FILES = LOCAL / 'files'
SOURCES = LOCAL / 'sources.json'
META = ROOT / 'research/datasets' / NAME
HOLDOUTS = [ROOT / 'research/local/holdout-r1/local-manifest.tsv',
            ROOT / 'research/local/holdout-r2/local-manifest.tsv']
KiB, MiB = 1024, 1024 ** 2
POOLS = ['image', 'object']
POOL_CAP = 256 * MiB
GROUP_CAP = 32 * MiB
FILE_MIN, FILE_MAX = 4 * KiB, 64 * MiB
GROUP_MAX_FILES = 50_000
SNIFF = 64 * KiB
PACKED_RATIO = 0.90
CODE_SUFFIXES = {'.exe', '.dll', '.sys', '.so', '.dylib', '.node', '.pyd', '.ocx', '.efi', '.elf', '.bin',
                 '.o', '.obj', '.lib', '.a', '.rlib', '.drv', '.cpl', '.scr', '.mui', '.out', '.x86_64'}
AR_SUFFIXES = {'.lib', '.a', '.rlib'}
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


def restricted_name(rel):
    name = rel.lower()
    stem = name[:-3] if name.endswith('.gz') else name
    return os.path.splitext(stem)[1] in LAYOUT or FOUNDRY.search(rel) is not None \
        or PRIVATE.search(rel) is not None


def holdout_groups():
    groups = set()
    for m in HOLDOUTS:
        for line in m.read_text(encoding='utf-8').splitlines():
            tree = line.split('\t')[1]
            parts = tree.split('/')[1:]  # drop the pool
            if parts and not parts[0].startswith('unpacked-'):
                groups.add('/'.join(parts[:3]))
    return groups


def u16(b, at):
    return int.from_bytes(b[at:at + 2], 'little') if len(b) >= at + 2 else None


def u32(b, at):
    return int.from_bytes(b[at:at + 4], 'little') if len(b) >= at + 4 else None


def sniff(head, suffix):
    """(class, detail): class in image / object / foreign / restricted / None."""
    low = head.lower()
    if b'confidential' in low and (b'non-disclosure' in low or NDA_WORD.search(low)):
        return 'restricted', ''
    if head[:2] == b'MZ':
        off = u32(head, 0x3c)
        if off is not None and head[off:off + 4] == b'PE\0\0':
            m = u16(head, off + 4)
            return ('image', 'pe-' + PE_MACHINES[m]) if m in PE_MACHINES else ('foreign', f'pe-{m:04x}')
        return None, ''
    if head[:4] == b'\x7fELF' and len(head) >= 20:
        etype, m = u16(head, 16), u16(head, 18)
        if m not in ELF_MACHINES:
            return 'foreign', f'elf-{m}'
        if etype in (2, 3):
            return 'image', 'elf-' + ELF_MACHINES[m]
        if etype == 1:
            return 'object', 'elfrel-' + ELF_MACHINES[m]
        return None, ''
    if head[:4] == b'\xcf\xfa\xed\xfe':
        cpu = u32(head, 4)
        return ('image', 'macho-x64') if cpu == 0x01000007 else ('foreign', f'macho-{cpu:08x}')
    if head[:8] == b'!<arch>\n':
        return ('object', 'ar') if suffix in AR_SUFFIXES else (None, '')
    if suffix == '.obj':
        m = u16(head, 0)
        if m in PE_MACHINES:
            return 'object', 'coff-' + PE_MACHINES[m]
        if head[:4] == b'\0\0\xff\xff' and u16(head, 6) in PE_MACHINES:  # bigobj
            return 'object', 'coff-' + PE_MACHINES[u16(head, 6)]
    return None, ''


def classify(r):
    if 'class' not in r:
        suffix = r['src'].suffix.lower()
        if suffix and suffix not in CODE_SUFFIXES:
            r['class'], r['detail'] = None, ''
        else:
            try:
                with open(r['src'], 'rb') as s:
                    head = s.read(SNIFF)
            except OSError:
                head = b''
            r['class'], r['detail'] = sniff(head, suffix)
    return r['class']


def packed(r):
    if 'packed' not in r:
        try:
            c = zlib.compressobj(1)
            n = 0
            with open(r['src'], 'rb') as s:
                while chunk := s.read(4 * MiB):
                    n += len(c.compress(chunk))
            n += len(c.flush())
            r['zlib1'] = n / r['size']
        except OSError:
            r['zlib1'] = None
        r['packed'] = r['zlib1'] is None or r['zlib1'] > PACKED_RATIO
    return r['packed']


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
    stats = dict(groups_seen=len(by_group), groups_shared_with_holdouts=len(set(by_group) & skip_groups))
    chosen, foreign = [], defaultdict(int)
    for pool in POOLS:
        total, taken, too_many, packed_files = 0, 0, 0, 0
        for g in sorted(by_group, key=lambda g: key(pool, g)):
            if g in skip_groups:
                continue
            members = by_group[g]
            if len(members) > GROUP_MAX_FILES:
                too_many += 1
                continue
            got = 0
            for r in sorted(members, key=lambda r: key('file', r['rel'])):
                if not FILE_MIN <= r['size'] <= FILE_MAX or classify(r) != pool:
                    continue
                if got + r['size'] > GROUP_CAP or total + r['size'] > POOL_CAP:
                    continue
                if packed(r):
                    packed_files += 1
                    continue
                chosen.append(dict(r, pool=pool))
                got += r['size']
                total += r['size']
            taken += got > 0
            if total >= POOL_CAP - FILE_MIN:
                break
        stats[pool] = dict(groups_taken=taken, groups_skipped_too_many_files=too_many,
                           packed_skipped=packed_files, selected_bytes=total)
    for r in rows:
        if r.get('class') == 'foreign':
            foreign[r['detail']] += r['size']
    stats['foreign_arch_bytes_seen'] = dict(sorted(foreign.items()))
    stats['restricted_content_seen'] = sum(1 for r in rows if r.get('class') == 'restricted')
    report['selection'] = stats
    return chosen


def build(tool):
    if FILES.exists() or META.exists():
        raise SystemExit('refuse to overwrite an existing dataset build')
    bases, exclude, sources_sha = load_sources()
    report = dict(dataset=NAME, scope='local dev set (tuning allowed); never a holdout',
                  rules=__doc__, sources_json_sha256=sources_sha, base_labels=sorted(bases),
                  exclude_entries=len(exclude), pool_cap=POOL_CAP, group_cap=GROUP_CAP,
                  file_min=FILE_MIN, file_max=FILE_MAX, sniff_bytes=SNIFF, packed_ratio=PACKED_RATIO,
                  code_suffixes=sorted(CODE_SUFFIXES), layout_suffixes=sorted(LAYOUT),
                  foundry_pattern=FOUNDRY.pattern, private_pattern_count=len(PRIVATE.pattern.split('|')))
    hits = defaultdict(int)
    rows, restricted = [], 0
    for label, base in bases.items():
        for rel, p in walk(base, label, exclude, hits):
            if restricted_name(rel):
                restricted += 1
                continue
            try:
                n = p.stat().st_size
            except OSError:
                continue
            rows.append(dict(rel=rel, src=p, size=n, group='/'.join(rel.split('/')[:3])))
    missing = sorted(x for x in exclude if not hits.get(x))
    if missing:
        raise SystemExit(f'{len(missing)} exclude entries match nothing; fix sources.json')
    report['enumeration'] = dict(files=len(rows), bytes=sum(r['size'] for r in rows),
                                 exclude_entries_matched=len(hits), restricted_names_skipped=restricted)
    print(f'enumerated {len(rows)} files', file=sys.stderr, flush=True)
    chosen = select(rows, holdout_groups(), report)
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
    held = holdout_groups()
    n = 0
    for pool in POOLS:
        for line in (META / f'{pool}.tsv').read_text(encoding='utf-8').splitlines():
            fid, size, digest, _alias, _detail = line.split('\t')
            tree, lsize, ldigest = local[fid]
            if digest in known:
                raise SystemExit('known content in ' + fid)
            if '/'.join(tree.split('/')[1:4]) in held:
                raise SystemExit('holdout group in ' + fid)
            p = FILES / tree
            if (int(size), digest) != (lsize, ldigest) or not p.is_file() or p.stat().st_size != lsize \
                    or sha_file(p) != digest:
                raise SystemExit('local copy differs: ' + fid)
            n += 1
    extra = sum(1 for p in FILES.rglob('*') if p.is_file()) - n
    if extra or n != len(local):
        raise SystemExit(f'{extra} files not in the manifests')
    print(f'ok: {n} files, no content shared with other datasets, no holdout group')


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
