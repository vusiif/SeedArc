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
import struct
import sys
import tarfile
import zipfile
import zlib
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


def legacy_zip(entries, unicode_extra=False):
    """entries: list of (name as stored bytes, data or None for a directory), stored without the
    UTF-8 flag (zipfile itself only writes ASCII or UTF-8 with the flag): written under ASCII
    placeholders of the same length, which are then replaced in both headers. With
    unicode_extra, each name also gets an Info-ZIP Unicode Path field holding it as UTF-8 (the
    names must then be GBK)."""
    raw = io.BytesIO()
    swaps = []
    with zipfile.ZipFile(raw, "w", zipfile.ZIP_STORED) as z:
        for i, (name, data) in enumerate(entries):
            tail = b"/" if name.endswith(b"/") else b""
            stand_in = f"Q{i}".encode().ljust(len(name) - len(tail), b"q") + tail
            swaps.append((stand_in, name))
            info = zipfile.ZipInfo(stand_in.decode(), date_time=(2020, 1, 2, 3, 4, 6))
            info.create_system = 0  # MS-DOS: what Windows tools write for code page names
            if unicode_extra:
                text = name.decode("gbk").encode()
                body = b"\x01" + struct.pack("<I", zlib.crc32(name)) + text
                info.extra = struct.pack("<HH", 0x7075, len(body)) + body
            if data is None:
                info.external_attr = 0x10
                z.writestr(info, b"")
            else:
                info.external_attr = 0x20
                z.writestr(info, data)
    out = raw.getvalue()
    for stand_in, name in swaps:
        assert out.count(stand_in) == 2, stand_in
        out = out.replace(stand_in, name)
    return out


def vint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def rar5_block(kind, fields, extra=b"", data=b""):
    """One RAR 5 header (CRC32, size, type, flags, ...), then the data area."""
    flags = (1 if extra else 0) | (2 if data else 0)
    body = vint(kind) + vint(flags)
    if extra:
        body += vint(len(extra))
    if data:
        body += vint(len(data))
    body += fields + extra
    sized = vint(len(body)) + body
    return zlib.crc32(sized).to_bytes(4, "little") + sized + data


def rar5_bytes(members):
    """A store-only RAR 5 archive. members: (name, kind, data) with kind 'file', 'dir' or
    'symlink' (data: the link target). Unix host, fixed times; enough for the name and structure
    cases. Compressed, solid, encrypted and multi-volume archives come from WinRAR (README.md)."""
    out = bytearray(b"Rar!\x1a\x07\x01\x00")
    out += rar5_block(1, vint(0))  # main archive header, no archive flags
    for name, kind, data in members:
        raw = name.encode()
        extra = b""
        payload = data if kind == "file" else b""
        if kind == "symlink":
            target = data
            record = vint(5) + vint(1) + vint(0) + vint(len(target)) + target  # Unix symlink
            extra = vint(len(record)) + record
        file_flags = 0x0002 | (0x0001 if kind == "dir" else 0x0004)
        attributes = {"file": 0o100644, "dir": 0o040755, "symlink": 0o120777}[kind]
        fields = vint(file_flags) + vint(len(payload)) + vint(attributes)
        fields += MTIME.to_bytes(4, "little")
        if kind != "dir":
            fields += zlib.crc32(payload).to_bytes(4, "little")
        fields += vint(0) + vint(1) + vint(len(raw)) + raw  # store, Unix host
        out += rar5_block(2, fields, extra, payload)
    out += rar5_block(5, vint(0))  # end of archive
    return bytes(out)


def rar4_block(kind, flags, fields, data=b""):
    """One RAR 4 header (CRC16, type, flags, size, fields), then the data area."""
    rest = struct.pack("<BHH", kind, flags, 7 + len(fields)) + fields
    return struct.pack("<H", zlib.crc32(rest) & 0xFFFF) + rest + data


def rar4_bytes(members):
    """A store-only RAR 4 archive. members: (name, kind, data) as in rar5_bytes; a name given as
    bytes is stored as it is (no Unicode form), as old DOS and Windows versions did. RAR 4 has
    local times: 2020-01-02 03:04:04 wherever it is read."""
    dos_time = ((2020 - 1980) << 25 | 1 << 21 | 2 << 16) | (3 << 11 | 4 << 5 | 4 // 2)
    out = bytearray(b"Rar!\x1a\x07\x00")
    out += rar4_block(0x73, 0, bytes(6))  # main archive header
    for name, kind, data in members:
        flags = 0x8000 | (0x00E0 if kind == "dir" else 0)
        if isinstance(name, bytes):
            raw = name
        else:
            raw = name.replace("/", "\\").encode("ascii", "replace")
            if not name.isascii():  # then a NUL, the common high byte and the UTF-16 units
                flags |= 0x0200
                units = name.replace("/", "\\").encode("utf-16-le")
                raw += b"\0\0"
                for i in range(0, len(units), 8):
                    raw += b"\xaa" + units[i:i + 8]  # 0xAA: four units of two bytes each
        host, attributes = {"file": (2, 0x20), "dir": (2, 0x10), "symlink": (3, 0o120777)}[kind]
        out += rar4_block(0x74, flags, struct.pack(
            "<IIBIIBBHI", len(data), len(data), host, zlib.crc32(data), dos_time, 29, 0x30,
            len(raw), attributes) + raw, data)
    out += rar4_block(0x7B, 0x4000, b"")  # end of archive
    return bytes(out)


def xz_dict_prop(data, prop):
    """The xz stream `data` with its first block's LZMA2 dictionary byte set to `prop` (40: 4 GiB
    - 1), the block header CRC-32 recomputed. The data still decodes with its real, small window."""
    b = bytearray(data)
    h = 12  # after the stream header
    size = (b[h] + 1) * 4
    flags = b[h + 1]
    if flags & 0x03:
        sys.exit("xz_dict_prop: expected one filter")
    p = h + 2
    for bit in (0x40, 0x80):  # compressed and uncompressed size, when present
        if flags & bit:
            while b[p] & 0x80:
                p += 1
            p += 1
    if b[p] != 0x21 or b[p + 1] != 1:
        sys.exit("xz_dict_prop: expected LZMA2 with one property byte")
    b[p + 2] = prop
    b[h + size - 4:h + size] = struct.pack("<I", zlib.crc32(b[h:h + size - 4]))
    return bytes(b)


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
    # Names in legacy code pages (FMT-001): read as stored, guessed per archive. 乗 is 0x81 0x5C in
    # GBK, whose second byte is '\' in ASCII and must not split the name.
    gbk_names = ["中文目录/", "中文目录/说明文件.txt", "中文目录/乗.txt", "报告.txt"]
    files["gbk.zip"] = legacy_zip([(n.encode("gbk"), None if n.endswith("/") else n.encode())
                                   for n in gbk_names])
    files["big5.zip"] = legacy_zip([("繁體中文說明.txt".encode("big5"), b"big5\n")])
    files["sjis.zip"] = legacy_zip([("日本語のファイル.txt".encode("cp932"), b"sjis\n")])
    files["euckr.zip"] = legacy_zip([("한국어 문서.txt".encode("cp949"), b"euc-kr\n")])
    files["utf8-noflag.zip"] = legacy_zip([("naïve-中文.txt".encode(), b"utf-8\n")])
    files["izunicode.zip"] = legacy_zip([("统一码.txt".encode("gbk"), b"7075\n")], True)
    crc = bytearray(zip_bytes([("x.txt", b"checksum me\n" * 10)]))
    local = crc.index(b"PK\x03\x04")
    central = crc.index(b"PK\x01\x02")
    crc[local + 14] ^= 0xFF  # CRC-32 in the local header
    crc[central + 16] ^= 0xFF  # and in the central directory
    files["crc.zip"] = bytes(crc)
    # An xz that declares a 4 GiB dictionary (ADR-0023 D5: refused under the 1 GiB default).
    files["bigdict.xz"] = xz_dict_prop(lzma.compress(SINGLE), 40)
    files["trunc.tar.gz"] = files["tree.tar.gz"][: len(files["tree.tar.gz"]) // 2]
    bad_gz = bytearray(gz(SINGLE))
    bad_gz[-8] ^= 0xFF  # the CRC-32 in the gzip trailer
    files["crc.txt.gz"] = bytes(bad_gz)
    # RAR 5, store only (the compressed RAR fixtures come from WinRAR, see README.md).
    rar_tree = [("dir", "dir", b""), ("dir/sub", "dir", b""), ("dir/sub/empty", "dir", b"")]
    rar_tree += [(name, "file", data) for name, data in TREE.items()]
    files["store.rar"] = rar5_bytes(rar_tree + [("link", "symlink", b"a.txt")])
    files["dotdot.rar"] = rar5_bytes([("../evil.txt", "file", b"x\n")])
    files["case.rar"] = rar5_bytes([("A.txt", "file", b"1\n"), ("a.txt", "file", b"2\n")])
    files["reserved.rar"] = rar5_bytes([("con.txt", "file", b"1\n")])
    bad_rar = bytearray(rar5_bytes([("x.txt", "file", b"checksum me\n" * 10)]))
    bad_rar[bad_rar.index(b"checksum me")] ^= 0x20  # data only: the header CRCs still match
    files["crc.rar"] = bytes(bad_rar)
    # RAR 4, store only (the compressed ones come from old RAR versions, see README.md).
    files["store4.rar"] = rar4_bytes(rar_tree + [("link", "symlink", b"a.txt")])
    files["dotdot4.rar"] = rar4_bytes([("../evil.txt", "file", b"evil\n")])
    files["gbk4.rar"] = rar4_bytes(
        [(name.replace("/", "\\").encode("gbk"), "file", name.encode())
         for name in ("报告.txt", "中文目录/说明文件.txt", "中文目录/乗.txt")])
    crc4 = bytearray(rar4_bytes([("a.txt", "file", b"hello\n")]))
    crc4[crc4.index(b"hello\n")] ^= 1
    files["crc4.rar"] = bytes(crc4)
    # RAR 4 and RAR 1.4 signatures followed by filler: a damaged archive, an unsupported version.
    files["old4.rar"] = b"Rar!\x1a\x07\x00" + bytes(57)
    files["old14.rar"] = b"RE~^" + bytes(60)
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
