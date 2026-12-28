#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the SeedArc subsets of Brunsli and Brotli into third_party/ (ADR-0038).

Usage: python -I vendor.py <extracted brunsli directory> <extracted brotli directory> [--check]

Kept of each: LICENSE, c/common, c/dec, c/enc and c/include, less Brunsli's C interface (UNUSED).
Never kept: tests, tools, the language bindings and the build files. Files are copied byte for byte, except those that carry SeedArc
patches (PATCHED): the script never overwrites them, so an upgrade has to replay patches/ by hand.
--check copies nothing and reports which files differ. Both modes list files here that upstream does
not have (printed only, never deleted).
"""
import hashlib
import sys
from pathlib import Path

THIRD_PARTY = Path(__file__).resolve().parent.parent
FOLDERS = ("c/common", "c/dec", "c/enc", "c/include")
SUFFIXES = {".c", ".cc", ".h"}
OWN = {"vendor.py", "UPSTREAM.md"}
UNUSED = {
    "brunsli": {"c/dec/decode.cc", "c/enc/encode.cc", "c/include/brunsli/decode.h",
                "c/include/brunsli/encode.h"},
    "brotli": set(),
}
PATCHED = {
    "brunsli": {"c/dec/brunsli_decode.cc", "c/enc/ans_encode.cc", "c/enc/brunsli_encode.cc",
                "c/enc/histogram_encode.cc", "c/enc/histogram_encode.h", "c/enc/write_bits.cc",
                "c/enc/write_bits.h"},
    "brotli": set(),
}


def copy(name: str, source: Path, check: bool) -> bool:
    here = THIRD_PARTY / name
    files = ["LICENSE"] + sorted(
        p.relative_to(source).as_posix() for folder in FOLDERS
        for p in (source / folder).rglob("*") if p.is_file() and p.suffix in SUFFIXES
        and p.relative_to(source).as_posix() not in UNUSED[name])
    lines, differ = [], 0
    for rel in files:
        data = (source / rel).read_bytes()
        lines.append(f"{hashlib.sha256(data).hexdigest()}  {rel}")
        target = here / rel
        if rel in PATCHED[name] and target.is_file():
            continue
        if target.is_file() and target.read_bytes() == data:
            continue
        differ += 1
        if check:
            print(f"differs: {name}/{rel}")
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    extra = [p.relative_to(here).as_posix() for p in sorted(here.rglob("*")) if p.is_file()
             and p.name not in OWN and "patches" not in p.relative_to(here).parts
             and p.relative_to(here).as_posix() not in files]
    for rel in extra:
        print(f"not in upstream: {name}/{rel}")
    listing = hashlib.sha256("\n".join(lines).encode()).hexdigest()
    print(f"{name}: {len(files)} files, {differ} {'differ' if check else 'written'}, "
          f"{len(PATCHED[name])} patched, {len(extra)} extra; upstream listing sha256 {listing}")
    return not extra and not (check and differ)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    check = "--check" in sys.argv[3:]
    good = [copy(name, Path(arg), check) for name, arg in zip(("brunsli", "brotli"), sys.argv[1:3])]
    return 0 if all(good) else 1


if __name__ == "__main__":
    sys.exit(main())
