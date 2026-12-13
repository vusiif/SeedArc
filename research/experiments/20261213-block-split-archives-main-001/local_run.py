# SPDX-License-Identifier: GPL-3.0-or-later
"""Whole-archive bytes of LZMA2 block split (research/ideas/lzma2-block-split-r0.md section 2
item 2), local part of research/experiments/20261213-block-split-archives-main-001.

    local_run.py --pack seedarc_block_pack --cli seedarc --data DIR --work DIR --out raw.jsonl
                 [--parallel 3]

DIR holds the dup-local-dev-r1 pools (cargo, npm, rustup); the trees are cargo, rustup and `all`
(the three pools as one input). Every configuration is packed with --jobs 1 --block-threads 1
(the bytes do not depend on either; times are measured on India, not here), then verified with
the product CLI, hashed and deleted. Only tree names, sizes and hashes are written, no paths.
"""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path
import subprocess
import threading
import time

SMALLEST = 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup'
SMALLER = 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup'
WHOLE128 = 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-whole/dedup'
# (label, recipe, block MiB); 0 = one block, the recipe's own meaning.
CONFIGS = [('smallest', SMALLEST, 0), ('smallest', SMALLEST, 512), ('smallest', SMALLEST, 256),
           ('smallest', SMALLEST, 128), ('smaller', SMALLER, 0), ('smaller', SMALLER, 128),
           ('whole-d128', WHOLE128, 0), ('whole-d128', WHOLE128, 256)]
lock = threading.Lock()


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def run_tree(a, name, inputs, out):
    for label, recipe, block in CONFIGS:
        archive = a.work / f'{name}-{label}-b{block}.sarc'
        archive.unlink(missing_ok=True)
        t0 = time.monotonic()
        p = subprocess.run([str(a.pack), *map(str, inputs), '-o', str(archive), '--recipe', recipe,
                            '--block-mib', str(block), '--jobs', '1', '--block-threads', '1'],
                           capture_output=True, text=True)
        row = dict(kind='pack', tree=name, label=label, recipe=recipe, block_mib=block, exit=p.returncode,
                   wall_s=round(time.monotonic() - t0, 2), stderr=p.stderr[-300:])
        if p.returncode == 0:
            row.update(json.loads(p.stdout.strip().splitlines()[-1]))
            row['archive_sha256'] = sha(archive)
            v = subprocess.run([str(a.cli), 'verify', str(archive)], capture_output=True, text=True)
            row['verify_exit'] = v.returncode
            row['verify'] = v.stdout.strip().splitlines()[-1] if v.stdout.strip() else v.stderr[-200:]
        archive.unlink(missing_ok=True)
        with lock:
            out.write(json.dumps(row, sort_keys=True) + '\n')
            out.flush()
            print(name, label, block, row.get('archive_bytes'), row.get('verify_exit'), flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pack', type=Path, required=True)
    ap.add_argument('--cli', type=Path, required=True)
    ap.add_argument('--data', type=Path, required=True)
    ap.add_argument('--work', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--parallel', type=int, default=3)
    a = ap.parse_args()
    a.work.mkdir(parents=True, exist_ok=True)
    trees = {'cargo': [a.data / 'cargo'], 'rustup': [a.data / 'rustup'], 'all': [a.data]}
    with open(a.out, 'a', encoding='utf-8') as out:
        out.write(json.dumps(dict(kind='start', configs=CONFIGS, trees=sorted(trees),
                                  pack_sha256=sha(a.pack), cli_sha256=sha(a.cli))) + '\n')
        with concurrent.futures.ThreadPoolExecutor(a.parallel) as ex:
            for f in [ex.submit(run_tree, a, n, i, out) for n, i in trees.items()]:
                f.result()
        out.write(json.dumps(dict(kind='end')) + '\n')


if __name__ == '__main__':
    main()
