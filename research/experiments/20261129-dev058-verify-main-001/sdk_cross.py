# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-059: cross-toolchain byte check for recipes with the LZMA SDK encoder (ADR-0012).

Builds the deterministic fixtures of check_solid_recipe / check_bounded_solid, packs them with a
fixed list of recipes (SDK and two liblzma controls), verifies each archive against its tree and
writes {case: sha256} as JSON. Run with the MSVC tool for the reference and with the Linux tool on
the other machine; the two JSON files must be equal.

usage: sdk_cross.py TOOL TOOLS_SOURCE_DIR WORK_DIR OUT_JSON
"""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

tool, tools_dir, work, out = Path(sys.argv[1]).resolve(strict=True),Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4])
work.mkdir(parents=True, exist_ok=False)


def run(*args):
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    if done.returncode != 0:
        raise SystemExit(f'{args}: exit {done.returncode}\n{done.stdout}\n{done.stderr}')


run(sys.executable, '-I', '-B', tools_dir / 'recipe_fixture.py', 'big', work / 'big')
run(sys.executable, '-I', '-B', tools_dir / 'recipe_fixture.py', 'far', work / 'far')
run(sys.executable, '-I', '-B', tools_dir / 'bounded_fixture.py', work / 'small')

# (case, tree, recipe, jobs)
cases = [
    ('big-9e-sdk-whole', 'big', 'solid/lzma2-9e-sdk/g1-r0/frame-whole', '1'),
    ('big-9e-sdk-whole-dedup', 'big', 'solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup', '1'),
    ('big-6-sdk-16MiB-j1', 'big', 'solid/lzma2-6-sdk/g1-r0/frame-16MiB', '1'),
    ('big-6-sdk-16MiB-j2', 'big', 'solid/lzma2-6-sdk/g1-r0/frame-16MiB', '2'),
    ('big-9e-liblzma-whole', 'big', 'solid/lzma2-9e/g1-r0/frame-whole', '1'),
    ('far-1-sdk', 'far', 'solid/lzma2-1-sdk/g1-r0/frame-whole', '1'),
    ('far-1-dict128-sdk', 'far', 'solid/lzma2-1-dict128MiB-sdk/g1-r0/frame-whole', '1'),
    ('far-1-dict128-liblzma', 'far', 'solid/lzma2-1-dict128MiB/g1-r0/frame-whole', '1'),
    ('small-9e-sdk-g2', 'small/all', 'solid/lzma2-9e-sdk/g2-r0/frame-whole', '1'),
    ('small-first-9-sdk', 'small/first', 'solid/lzma2-9-sdk/g1-r0/frame-whole', '1'),
]
hashes = {}
for case, tree, recipe, jobs in cases:
    archive = work / f'{case}.sadx'
    run(tool, '--jobs', jobs, 'recipe-pack', 'seed', recipe, work / tree, archive)
    run(tool, 'verify', archive, work / tree)
    hashes[case] = hashlib.sha256(archive.read_bytes()).hexdigest()

# recipe-append keeps the SDK encoder: first -> first + added
appended = work / 'small-append-9-sdk.sadx'
run(tool, 'recipe-append', work / 'small-first-9-sdk.sadx', work / 'small/added', appended)
run(tool, 'verify', appended, work / 'small/all')
hashes['small-append-9-sdk'] = hashlib.sha256(appended.read_bytes()).hexdigest()

if hashes['big-6-sdk-16MiB-j1'] != hashes['big-6-sdk-16MiB-j2']:
    raise SystemExit('frame workers changed the bytes')
out.write_text(json.dumps(hashes, indent=1, sort_keys=True) + '\n', encoding='utf-8')
print(f'{len(hashes)} archives packed and verified')
