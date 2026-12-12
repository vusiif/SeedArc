# SPDX-License-Identifier: GPL-3.0-or-later
"""Golden samples of the frozen SeedArc format version 1 (ADR-0017 item 6).

Each case is a small synthetic tree, built here byte for byte from fixed rules, packed by the CLI
with fixed recipes (never tier names: the tier table is not frozen, ADR-0013). tests/golden/v1/
holds, per case, the archive (<case>.sarc) and the manifest of its tree (<case>.manifest.tsv);
SHA256SUMS lists every archive's hash.

    golden.py decode    CLI GOLDEN_DIR WORK   every archive has its recorded hash, extracts and
                                              equals its manifest (permanent: a failure breaks
                                              the freeze promise)
    golden.py reproduce CLI GOLDEN_DIR WORK   building each tree again and packing it writes the
                                              recorded bytes (holds on builds with the library
                                              versions bound to mapping revision 4, ADR-0017
                                              item 1)
    golden.py make      CLI GOLDEN_DIR WORK   writes the samples of cases SHA256SUMS does not list
                                              yet; existing samples are never rewritten

Trees use whole-second-plus-100 ns modification times (NTFS keeps 100 ns) between 1901-12-14 and
2262 (ext4 and the archive's int64 nanoseconds), NFC paths and no links. Everything WORK holds is created in a fresh run directory and removed afterwards.
"""
import hashlib
import json
import os
import secrets
import shutil
import subprocess
import sys
import unicodedata
from pathlib import Path

MIB = 1 << 20
FRAME = 16 * MIB  # the smallest frame limit, so split cases stay small
T0 = 1_577_934_245_000_000_000  # 2020-01-02 03:04:05 UTC, in ns
NONCANONICAL = 74_472  # mapping revision 4: Seed + N names the same recipe (ADR-0015)


# --- deterministic content -------------------------------------------------------------------

def stream(label, n):
    """n bytes of SHA-256 counter output: incompressible, fixed for a label."""
    out = bytearray()
    i = 0
    while len(out) < n:
        out += hashlib.sha256(f'{label}/{i}'.encode()).digest()
        i += 1
    return bytes(out[:n])


def text(label, n):
    """n bytes of text lines: compressible, fixed for a label."""
    words = ['seed', 'archive', 'frame', 'recipe', 'golden', 'sample', 'version', 'frozen']
    out = bytearray()
    i = 0
    while len(out) < n:
        h = hashlib.sha256(f'{label}/{i}'.encode()).digest()
        out += (f'{label} line {i}: ' + ' '.join(words[b % 8] for b in h[:9]) + '\n').encode()
        i += 1
    return bytes(out[:n])


def blocks(label, n):
    """n bytes of 64 KiB blocks, each 1 KiB of random bytes repeated and numbered: compresses to
    almost nothing in every frame, but no two 64 KiB blocks are equal."""
    base = stream(label, 1024) * 64
    out = bytearray()
    i = 0
    while len(out) < n:
        out += i.to_bytes(8, 'little') + base[8:]
        i += 1
    return bytes(out[:n])


# --- trees: name -> list of (path, bytes, mtime ns); a path ending in '/' is an empty dir ------

def tree_mixed():
    return [('docs/readme.txt', text('readme', 40_000), T0),
            ('docs/notes.txt', text('notes', 25_000), T0 + 100),
            ('bin/random.bin', stream('random', 12_000), T0 + 1_000_000_000),
            ('bin/copy.bin', stream('random', 12_000), T0 + 2_000_000_000),  # alias with dedup
            ('src/main.c', text('main.c', 12_000), T0 + 3_000_000_300),
            ('top.txt', text('top', 3_000), T0)]


def tree_split():
    return [('exact', blocks('exact', FRAME), T0),
            ('plus-one', blocks('plus-one', FRAME + 1), T0),
            ('several', blocks('several', 3 * FRAME + 5), T0),
            ('small.txt', text('small', 2_000), T0)]


def tree_misc():
    return [('empty-file', b'', T0),
            ('hollow/', None, None),
            ('a/b/c/deep-empty/', None, None),
            ('Grüße.txt', text('gruesse', 1_500), T0 + 123_456_700),
            ('种子/说明.txt', text('zhongzi', 1_800), T0 + 100),
            ('種/ü-ä-ö.bin', stream('umlaut', 900), 4_102_444_800_000_000_000),  # 2100-01-01
            ('alias/one.txt', text('same', 5_000), T0),
            ('alias/two.txt', text('same', 5_000), T0 + 700),
            ('zero-time.txt', text('epoch', 300), 0)]


def tree_gen0():
    return [('base/a.txt', text('gen0-a', 20_000), T0),
            ('base/b.bin', stream('gen0-b', 6_000), T0),
            ('base/empty/', None, None)]


def tree_gen1():
    return [('more/c.txt', text('gen1-c', 15_000), T0 + 86_400_000_000_000),
            ('more/a-again.txt', text('gen0-a', 20_000), T0 + 86_400_000_000_000)]


def tree_gen2():
    return [('last/d.txt', text('gen2-d', 9_000), T0 + 2 * 86_400_000_000_000)]


def tree_seed():
    return [('s/one.txt', text('seed-one', 30_000), T0),
            ('s/two.bin', stream('seed-two', 4_000), T0)]


S = 1_000_000_000


def tree_grouped():
    """Every grouping rule sees several keys here (more than k, so the 'other' group is used):
    top-level names, one- and two-level directories, upper-case and missing extensions, a dot
    file, sizes on both sides of the 1 KiB / 16 KiB edges, and two directory keys with the same
    byte count (the tie goes by key). Times before 1970 (REV-002 3.3 item 9), down to 100 ns
    before the epoch."""
    return [('top.TXT', text('g-top', 3_000), T0),
            ('.profile', text('g-profile', 500), -100),
            ('Makefile', text('g-make', 800), -14_182_940 * S),           # 1969-07-20 20:17:40
            # 1950-01-01. Not earlier than 1901-12-14: ext4 stores no earlier time and clamps it
            # without an error, so the tree would differ on Linux.
            ('lib/core/a.c', text('g-a', 20_000), -631_152_000 * S),
            ('lib/core/b.H', text('g-b', 1_024), T0 + 100),
            ('lib/util/c.c', text('g-c', 1_025), -1 * S + 900),
            ('lib/x.c', text('g-x', 16_384), T0),
            ('app/ui/d.js', text('g-d', 16_385), T0),
            ('app/ui/e.JS', stream('g-e', 9_000), -86_400 * S),            # 1969-12-31
            ('data/blob.bin', stream('g-blob', 30_000), T0),
            ('data/more/blob2.bin', stream('g-blob2', 30_000), T0),
            ('empty-dir/', None, None)]


TREES = {f.__name__[5:]: f for f in (tree_mixed, tree_split, tree_misc, tree_gen0, tree_gen1,
                                     tree_gen2, tree_seed, tree_grouped)}

# --- cases ------------------------------------------------------------------------------------
# steps: ('compress', tree, recipe) | ('append', tree, recipe) | ('consolidate', recipe)
# recipes: the five tiers of ADR-0013 amendment 3 as recipes, so later tier changes cannot move
# these archives. 'also' lists other recipe spellings that must write the same bytes.

CASES = {
    'tier-smallest': [('compress', 'mixed', 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup')],
    'tier-smaller': [('compress', 'mixed', 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup')],
    'tier-medium': [('compress', 'mixed', 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup')],
    'tier-faster': [('compress', 'mixed', 'solid/zstd-15/g1-r0/frame-32MiB/dedup')],
    'tier-fastest': [('compress', 'mixed', 'solid/zstd-3/g1-r0/frame-32MiB/dedup')],
    'split-frames': [('compress', 'split', 'solid/zstd-1/g1-r0/frame-16MiB')],
    'misc-paths': [('compress', 'misc', 'solid/zstd-3/g2-r0/frame-16MiB/dedup')],
    'generations': [('compress', 'gen0', 'solid/zstd-9/g1-r0/frame-32MiB/dedup'),
                    ('append', 'gen1', 'solid/zstd-9/g1-r0/frame-32MiB/dedup'),
                    ('append', 'gen2', 'solid/lzma2-6-sdk/g1-r0/frame-whole')],
    'consolidated': [('compress', 'gen0', 'solid/zstd-9/g1-r0/frame-32MiB/dedup'),
                     ('append', 'gen1', 'solid/zstd-9/g1-r0/frame-32MiB/dedup'),
                     ('append', 'gen2', 'solid/lzma2-6-sdk/g1-r0/frame-whole'),
                     ('consolidate', 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup')],
    'seed-canonical': [('compress', 'seed', '0xb54')],  # solid/zstd-9/g1-r0/frame-32MiB
    # Added 2026-12-12 (REV-002 3.3 item 9): the liblzma encoder (no -sdk) and grouping rules
    # 1-3, with times before 1970. The samples above were not rewritten.
    'liblzma-extreme': [('compress', 'mixed', 'solid/lzma2-9e/g1-r0/frame-32MiB/dedup')],
    'group-dir2': [('compress', 'grouped', 'solid/zstd-3/g3-r1/frame-16MiB/dedup')],
    'group-ext': [('compress', 'grouped', 'solid/zstd-3/g4-r2/frame-16MiB/dedup')],
    'group-size': [('compress', 'grouped', 'solid/lzma2-6/g3-r3/frame-16MiB/dedup')],
}
ALSO = {'seed-canonical': [hex(0xb54 + NONCANONICAL), 'solid/zstd-9/g1-r0/frame-32MiB']}


def case_trees(name):
    trees = []
    for step in CASES[name]:
        if step[0] != 'consolidate':
            trees.append(step[1])
    return trees


# --- helpers ----------------------------------------------------------------------------------

def build_tree(tree, root):
    root.mkdir(parents=True)
    for path, data, mtime in TREES[tree]():
        assert unicodedata.is_normalized('NFC', path)
        # NTFS keeps 100 ns; a finer time would be cut on Windows and kept on Linux, and the
        # two would write different archives.
        assert mtime is None or mtime % 100 == 0, path
        target = root / path
        if path.endswith('/'):
            target.mkdir(parents=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        os.utime(target, ns=(mtime, mtime))


def run(cli, *args):
    r = subprocess.run([cli, *map(str, args)], capture_output=True, text=True, encoding='utf-8')
    if r.returncode != 0:
        raise SystemExit(f'{cli} {" ".join(map(str, args))}: exit {r.returncode}\n{r.stdout}{r.stderr}')
    return r.stdout


def pack(cli, name, work, first_recipe=None):
    """Runs the case's steps in WORK and returns the final archive."""
    archive = None
    for i, step in enumerate(CASES[name]):
        out = work / f'{name}-{i}.sarc'
        if step[0] == 'consolidate':
            run(cli, 'consolidate', archive, '-o', out, '--recipe', step[1], '--jobs', '1')
        else:
            kind, tree, recipe = step
            if i == 0 and first_recipe:
                recipe = first_recipe
            src = work / f'{name}-tree{i}'
            build_tree(tree, src)
            if kind == 'compress':
                run(cli, 'compress', src, '-o', out, '--recipe', recipe, '--jobs', '1')
            else:
                run(cli, 'append', archive, src, '-o', out, '--recipe', recipe, '--jobs', '1')
        archive = out
    return archive


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while chunk := f.read(MIB):
            h.update(chunk)
    return h.hexdigest()


def manifest(root):
    """Sorted lines 'file<TAB>path<TAB>size<TAB>sha256<TAB>mtime_ns' and 'dir<TAB>path' for empty
    directories; paths are '/' separated, relative to ROOT."""
    lines = []
    for dirpath, dirnames, filenames in os.walk(root):
        d = Path(dirpath)
        rel = d.relative_to(root).as_posix()
        if d != root and not dirnames and not filenames:
            lines.append(f'dir\t{rel}')
        for f in filenames:
            p = d / f
            st = p.stat()
            lines.append(f'file\t{p.relative_to(root).as_posix()}\t{st.st_size}\t{sha256(p)}\t{st.st_mtime_ns}')
    return sorted(lines, key=lambda line: line.split('\t')[1].encode())


def expected_manifest(name):
    """The manifest the case's trees must extract to, from the tree rules alone."""
    lines = {}
    for tree in case_trees(name):
        for path, data, mtime in TREES[tree]():
            if path.endswith('/'):
                lines[path[:-1]] = f'dir\t{path[:-1]}'
            else:
                lines[path] = f'file\t{path}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\t{mtime}'
    return sorted(lines.values(), key=lambda line: line.split('\t')[1].encode())


def read_sums(golden):
    sums = {}
    for line in (golden / 'SHA256SUMS').read_text(encoding='utf-8').splitlines():
        digest, name = line.split('  ', 1)
        sums[name] = digest
    return sums


# --- commands ---------------------------------------------------------------------------------

def make(cli, golden, work):
    """Writes the cases SHA256SUMS does not list yet. A sample, once written, is never touched:
    every file is created exclusively, and SHA256SUMS only gains lines."""
    golden.mkdir(parents=True, exist_ok=True)
    sums_path = golden / 'SHA256SUMS'
    listed = read_sums(golden) if sums_path.exists() else {}
    stray = [n for n in listed if n[:-len('.sarc')] not in CASES]
    if stray:
        raise SystemExit(f'SHA256SUMS lists cases this script does not know: {stray}')
    added = []
    for name in CASES:
        if f'{name}.sarc' in listed:
            continue
        archive = pack(cli, name, work)
        with open(golden / f'{name}.sarc', 'xb') as out, open(archive, 'rb') as src:
            shutil.copyfileobj(src, out)
        lines = expected_manifest(name)
        with open(golden / f'{name}.manifest.tsv', 'x', encoding='utf-8', newline='\n') as out:
            out.write('\n'.join(lines) + '\n')
        added.append(f'{sha256(golden / f"{name}.sarc")}  {name}.sarc')
        print(f'{name}: {(golden / f"{name}.sarc").stat().st_size} B')
    if added:
        with open(sums_path, 'a', encoding='utf-8', newline='\n') as out:
            out.write('\n'.join(added) + '\n')
    else:
        print('every case already has its sample')


def decode(cli, golden, work):
    sums = read_sums(golden)
    if sorted(sums) != sorted(f'{n}.sarc' for n in CASES):
        raise SystemExit(f'SHA256SUMS lists {sorted(sums)}')
    failed = []
    for name in CASES:
        archive = golden / f'{name}.sarc'
        if sha256(archive) != sums[f'{name}.sarc']:
            failed.append(f'{name}: archive hash changed')
            continue
        described = json.loads(run(cli, 'describe', archive))
        if described['format_version'] != 1 or described['experimental']:
            failed.append(f'{name}: describe says {described}')
        run(cli, 'verify', archive)
        out = work / f'{name}-out'
        run(cli, 'extract', archive, '-o', out)
        want = (golden / f'{name}.manifest.tsv').read_text(encoding='utf-8').splitlines()
        if manifest(out) != want:
            failed.append(f'{name}: extracted tree differs from the manifest')
        if want != expected_manifest(name):
            failed.append(f'{name}: the manifest differs from the tree rules')
        print(f'{name}: decoded')
    return failed


def reproduce(cli, golden, work):
    sums = read_sums(golden)
    failed = []
    for name in CASES:
        spellings = [None] + ALSO.get(name, [])
        for i, spelling in enumerate(spellings):
            sub = work / f'{name}-{i}'
            sub.mkdir()
            got = sha256(pack(cli, name, sub, spelling))
            label = f'{name}' + (f' ({spelling})' if spelling else '')
            if got != sums[f'{name}.sarc']:
                failed.append(f'{label}: wrote {got}')
            print(f'{label}: {"same bytes" if got == sums[f"{name}.sarc"] else "DIFFERENT"}')
    return failed


def main():
    if len(sys.argv) != 5 or sys.argv[1] not in ('decode', 'reproduce', 'make'):
        raise SystemExit(__doc__)
    command, cli, golden, work = sys.argv[1], sys.argv[2], Path(sys.argv[3]), Path(sys.argv[4])
    work.mkdir(parents=True, exist_ok=True)
    run_dir = work / f'run-{secrets.token_hex(8)}'
    run_dir.mkdir()
    try:
        if command == 'make':
            make(cli, golden, run_dir)
            failed = []
        else:
            failed = (decode if command == 'decode' else reproduce)(cli, golden, run_dir)
    finally:
        if run_dir.is_dir() and not run_dir.is_symlink():
            shutil.rmtree(run_dir)
    for f in failed:
        print('FAIL', f)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
