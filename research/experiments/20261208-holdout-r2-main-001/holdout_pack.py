# SPDX-License-Identifier: GPL-3.0-or-later
"""Packs the holdout-r2 local copies for the server (20261208-holdout-r2-main-001). Local only.

    python -I -B holdout_pack.py

A copy of the r1 packer (left unchanged) with the seven r2 pools. Reads
research/local/holdout-r2/local-manifest.tsv and files/, writes to research/local/holdout-r2/upload/:
  <pool>.tar.zst   regular files of one pool, members '<pool>/<path>' in manifest order, owner 0/0,
                   mode and mtime kept (PAX, UTF-8 names), zstd level 10;
  manifest.tsv     '<tree path>\t<size>\t<sha256>' for every file (names stay off Git: this file
                   goes only to the server);
  index.json       per pool: tar SHA256 / bytes / files / raw bytes, and the manifest's SHA256.
Each tar is then read back and every member checked against the manifest before index.json is written.
The upload directory must not exist yet.
"""
import hashlib
import json
from pathlib import Path
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[3]
LOCAL = ROOT / 'research/local/holdout-r2'
UP = LOCAL / 'upload'
POOLS = ['text', 'binary', 'media', 'redundant', 'large-file', 'large-unpacked', 'large-folder']
LEVEL = 10


def sha(path):
    with open(path, 'rb') as s:
        return hashlib.file_digest(s, 'sha256').hexdigest()


def main():
    if UP.exists():
        sys.exit('upload/ exists; refuse to overwrite')
    UP.mkdir()
    rows = []
    for line in (LOCAL / 'local-manifest.tsv').read_text(encoding='utf-8').splitlines():
        _fid, tree, size, digest, _src = line.split('\t')
        rows.append((tree, int(size), digest))
    text = ''.join(f'{t}\t{n}\t{d}\n' for t, n, d in rows)
    (UP / 'manifest.tsv').write_text(text, encoding='utf-8', newline='\n')
    index = dict(dataset='holdout-r2', zstd_level=LEVEL, manifest_sha256=sha(UP / 'manifest.tsv'), pools={})
    for pool in POOLS:
        mine = [r for r in rows if r[0].startswith(pool + '/')]
        out = UP / f'{pool}.tar.zst'
        with tarfile.open(out, 'w:zst', level=LEVEL, format=tarfile.PAX_FORMAT) as tar:
            for tree, _n, _d in mine:
                info = tar.gettarinfo(LOCAL / 'files' / tree, arcname=tree)
                if not info.isfile():
                    sys.exit('not a regular file: ' + tree)
                info.uid = info.gid = 0
                info.uname = info.gname = ''
                with open(LOCAL / 'files' / tree, 'rb') as s:
                    tar.addfile(info, s)
        want = {t: (n, d) for t, n, d in mine}
        seen = 0
        with tarfile.open(out, 'r:zst') as tar:
            for m in tar:
                if not m.isfile() or m.name not in want:
                    sys.exit(f'{pool}: unexpected member')
                h = hashlib.file_digest(tar.extractfile(m), 'sha256').hexdigest()
                if (m.size, h) != want[m.name]:
                    sys.exit(f'{pool}: member differs')
                seen += 1
        if seen != len(want):
            sys.exit(f'{pool}: {seen} members, manifest {len(want)}')
        index['pools'][pool] = dict(tar=out.name, tar_bytes=out.stat().st_size, tar_sha256=sha(out),
                                    files=len(mine), raw_bytes=sum(n for _t, n, _d in mine))
        print(pool, index['pools'][pool]['tar_bytes'], flush=True)
    (UP / 'index.json').write_text(json.dumps(index, indent=1) + '\n', encoding='utf-8', newline='\n')
    print(json.dumps(index, indent=1))


if __name__ == '__main__':
    main()
