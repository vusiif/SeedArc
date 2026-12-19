#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the foreign-archive test fixtures (ADR-0023, FMT-001) into tests/foreign/fixtures.

Usage: python -I make_fixtures.py <fixtures directory> [--tree <directory>]

Everything here comes from the Python standard library (3.14+ for zstd) with fixed contents
and times, so the archives are the same on every run with the same library versions. The 7z
and encrypted zip fixtures need 7-Zip itself: --tree writes the source tree they are made from,
and README.md lists the commands. foreign_archive_tests.cpp knows what each fixture must give.
"""
import bz2
import gzip
import io
import lzma
import os
import random
import sys
import tarfile
import zipfile
from pathlib import Path

from compression import zstd

MTIME = 1577934245  # 2020-01-02 03:04:05 UTC
TREE = {
    "a.txt": b"hello\n",
    "dir/\u5b50.txt": "\u5b50\n".encode() * 1000,  # 子.txt
    "e\u0301.txt": b"nfd name\n",  # NFD; extraction gives NFC "é.txt"
}
EMPTY_DIRS = ["dir/sub/empty"]
SINGLE = b"one stream, no tar inside\n" * 100


def tar_bytes(members, prefix="", compress=None):
    """members: list of (name, kind, data) with kind 'file', 'dir', 'symlink' or 'hardlink'."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.PAX_FORMAT) as tar:
        for name, kind, data in members:
            info = tarfile.TarInfo(prefix + name)
            info.mtime = MTIME
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            if kind == "file":
                info.size = len(data)
                info.mode = 0o644
                tar.addfile(info, io.BytesIO(data))
            elif kind == "dir":
                info.type = tarfile.DIRTYPE
                info.mode = 0o755
                tar.addfile(info)
            else:
                info.type = tarfile.SYMTYPE if kind == "symlink" else tarfile.LNKTYPE
                info.linkname = data
                tar.addfile(info)
    return raw.getvalue()


def tree_members():
    members = [("", "dir", None)]  # "./" itself
    members += [("dir", "dir", None), ("dir/sub", "dir", None), ("dir/sub/empty", "dir", None)]
    members += [(name, "file", data) for name, data in TREE.items()]
    members.append(("link", "symlink", "a.txt"))
    members.append(("hard", "hardlink", "./a.txt"))
    return members


def zip_bytes(entries):
    """entries: list of (name, data or None for a directory)."""
    raw = io.BytesIO()
    with zipfile.ZipFile(raw, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 2, 3, 4, 6))
            info.create_system = 3  # Unix
            if data is None:
                info.external_attr = (0o40755 << 16) | 0x10
                z.writestr(info, b"")
            else:
                info.external_attr = 0o100644 << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                z.writestr(info, data)
    return raw.getvalue()


def gz(data):
    return gzip.compress(data, compresslevel=9, mtime=0)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    files = {}

    tree_tar = tar_bytes(tree_members(), prefix="./")
    files["tree.tar"] = tree_tar
    files["tree.tar.gz"] = gz(tree_tar)
    files["tree.tar.bz2"] = bz2.compress(tree_tar, 9)
    files["tree.tar.xz"] = lzma.compress(tree_tar, preset=6)
    files["tree.tar.zst"] = zstd.compress(tree_tar, level=10)
    files["tree.zip"] = zip_bytes([("dir/", None), ("dir/sub/", None), ("dir/sub/empty/", None)]
                                  + list(TREE.items()))
    files["single.txt.gz"] = gz(SINGLE)
    files["single.txt.bz2"] = bz2.compress(SINGLE, 9)
    files["single.txt.xz"] = lzma.compress(SINGLE)
    files["single.txt.zst"] = zstd.compress(SINGLE)

    # Refusals and edge cases.
    files["dotdot.tar"] = tar_bytes([("../evil.txt", "file", b"x\n")])
    files["absolute.tar"] = tar_bytes([("/abs.txt", "file", b"abs\n")])
    files["longname.tar"] = tar_bytes([("a" * 300 + ".txt", "file", b"long\n")])
    files["deep.tar"] = tar_bytes([("/".join(["d"] * 70) + "/f.txt", "file", b"deep\n")])
    files["filedir.tar"] = tar_bytes([("a", "file", b"f\n"), ("a/b", "file", b"g\n")])
    files["dup.zip"] = zip_bytes([("same.txt", b"1\n"), ("same.txt", b"2\n")])
    files["case.zip"] = zip_bytes([("A.txt", b"1\n"), ("a.txt", b"2\n")])
    files["reserved.zip"] = zip_bytes([("con.txt", b"1\n")])
    # A name in code page 437 without the UTF-8 flag (zipfile itself writes UTF-8 with the flag):
    # an ASCII name, then its X patched to 0x82 (é) in the local header and the central directory.
    files["cp437.zip"] = zip_bytes([("cafX.txt", b"1\n")]).replace(b"cafX.txt", b"caf\x82.txt")
    crc = bytearray(zip_bytes([("x.txt", b"checksum me\n" * 10)]))
    local = crc.index(b"PK\x03\x04")
    central = crc.index(b"PK\x01\x02")
    crc[local + 14] ^= 0xFF  # CRC-32 in the local header
    crc[central + 16] ^= 0xFF  # and in the central directory
    files["crc.zip"] = bytes(crc)
    files["trunc.tar.gz"] = files["tree.tar.gz"][: len(files["tree.tar.gz"]) // 2]
    bad_gz = bytearray(gz(SINGLE))
    bad_gz[-8] ^= 0xFF  # the CRC-32 in the gzip trailer
    files["crc.txt.gz"] = bytes(bad_gz)
    rng = random.Random(20261219)
    files["notarchive.bin"] = bytes(rng.randrange(256) for _ in range(4096))

    for name, data in sorted(files.items()):
        (out / name).write_bytes(data)
        print(f"{len(data):8d}  {name}")

    if "--tree" in sys.argv:
        tree = Path(sys.argv[sys.argv.index("--tree") + 1])
        for name, data in TREE.items():
            p = tree / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        for d in EMPTY_DIRS:
            (tree / d).mkdir(parents=True, exist_ok=True)
        for p in sorted(tree.rglob("*"), reverse=True):
            os.utime(p, (MTIME, MTIME))
        os.utime(tree, (MTIME, MTIME))
    return 0


if __name__ == "__main__":
    sys.exit(main())
