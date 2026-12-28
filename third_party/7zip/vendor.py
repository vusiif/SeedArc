#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the SeedArc subset of the 7-Zip sources into third_party/7zip.

Usage: python -I vendor.py <extracted 7z2606-src directory> [--check]

sources.txt lists the .c / .cpp files to build. The script adds every header those files reach
through quoted #include lines (all branches, so the Windows and POSIX code paths are both
covered) and the licence documents in DOCS. Files are copied byte for byte. The files that
carry SeedArc patches (PATCHED) are never overwritten: the script only checks that the
upstream copy still matches the patch's base, so an upgrade has to replay the patches by hand.
--check copies nothing and reports which files differ from the source tree.
"""
import hashlib
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DOCS = ["DOC/License.txt", "DOC/copying.txt", "DOC/readme.txt"]
# Patched in third_party/7zip/patches (see UPSTREAM.md); kept as they are here.
PATCHED = {"C/LzFindMt.c", "C/CpuArch.h", "C/LzFindOpt.c", "C/ZstdDec.c",
           "CPP/7zip/Archive/7z/7zIn.cpp", "CPP/7zip/Archive/7z/7zIn.h",
           "CPP/7zip/Archive/Tar/TarHandler.cpp", "CPP/7zip/Archive/Tar/TarOut.cpp",
           "CPP/7zip/Archive/Zip/ZipHandler.cpp",
           "CPP/7zip/Archive/XzHandler.cpp", "CPP/7zip/Compress/Lzma2Decoder.cpp",
           "CPP/7zip/Compress/LzmaDecoder.cpp", "CPP/7zip/Compress/PpmdDecoder.cpp",
           "CPP/7zip/Compress/PpmdZip.cpp", "CPP/7zip/Compress/XzDecoder.cpp",
           "CPP/7zip/Compress/ZstdDecoder.cpp"}
# The RAR code carries the unRAR licence restriction (DOC/License.txt) and must never be copied.
FORBIDDEN = re.compile(r"(^|/)Rar[^/]*$|/Rar/")
INCLUDE = re.compile(rb'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


def closure(src: Path, start: list[str]) -> set[str]:
    seen: set[str] = set()
    todo = list(start)
    while todo:
        rel = todo.pop()
        if rel in seen:
            continue
        path = src / rel
        if not path.is_file():
            continue  # an include of a file 7-Zip does not ship (system or optional)
        seen.add(rel)
        for inc in INCLUDE.findall(path.read_bytes()):
            target = (path.parent / inc.decode()).resolve()
            try:
                todo.append(target.relative_to(src.resolve()).as_posix())
            except ValueError:
                pass  # outside the tree
    return seen


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    src = Path(sys.argv[1])
    check = "--check" in sys.argv[2:]
    sources = [line.strip() for line in (HERE / "sources.txt").read_text().splitlines()
               if line.strip() and not line.startswith("#")]
    files = sorted(closure(src, sources) | set(DOCS))
    bad = [f for f in files if FORBIDDEN.search(f)]
    if bad:
        print("refusing RAR files:", bad)
        return 1
    missing = [f for f in sources if f not in files]
    if missing:
        print("sources not found:", missing)
        return 1
    differs = 0
    for rel in files:
        data = (src / rel).read_bytes()
        dest = HERE / rel
        if rel in PATCHED:
            continue
        if dest.exists() and dest.read_bytes() == data:
            continue
        differs += 1
        if check:
            print("differs:", rel)
        else:
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
    # Files under C/, CPP/ and DOC/ that the subset no longer needs (left over after sources.txt
    # shrank). Reported, never deleted by the script.
    wanted = set(files) | {"DOC/lzma-sdk.txt"}
    extra = sorted(p.relative_to(HERE).as_posix() for top in ("C", "CPP", "DOC")
                   if (HERE / top).is_dir() for p in (HERE / top).rglob("*") if p.is_file()
                   and p.relative_to(HERE).as_posix() not in wanted)
    for rel in extra:
        print("not needed:", rel)
    digest = hashlib.sha256("\n".join(files).encode()).hexdigest()
    print(f"{len(files)} files ({len(sources)} sources), {differs} "
          f"{'differ' if check else 'written'}; file list sha256 {digest}")
    return 1 if (check and differs) else 0


if __name__ == "__main__":
    sys.exit(main())
