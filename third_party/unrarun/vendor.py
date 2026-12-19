#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the SeedArc subset of unrarun into third_party/unrarun (ADR-0024).

Usage: python -I vendor.py <unrarun git repository> <commit> [--check]

Files are read from the commit itself (git cat-file), not from the working tree, so the copy is
byte for byte the pinned commit whatever state the checkout is in. Kept: CMakeLists.txt,
LICENSE, NOTICE, include/ and src/ without src/cli/. Never kept: the reference sources under
third_party/, tests/, build/ and .agents/. --check copies nothing and reports which files differ;
both modes print every file's SHA256 for UPSTREAM.md and list files here that the commit no
longer has (printed only, never deleted).
"""
import hashlib
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOP = {"CMakeLists.txt", "LICENSE", "NOTICE"}
OWN = {"vendor.py", "UPSTREAM.md"}


def wanted(path: str) -> bool:
    if path in TOP:
        return True
    if path.startswith("include/"):
        return True
    return path.startswith("src/") and not path.startswith("src/cli/")


def git(repo: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True).stdout


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    repo, commit = Path(sys.argv[1]), sys.argv[2]
    check = "--check" in sys.argv[3:]
    full = git(repo, "rev-parse", "--verify", commit + "^{commit}").decode().strip()
    names = [n for n in git(repo, "ls-tree", "-r", "--name-only", full).decode().splitlines()
             if wanted(n)]
    differ = 0
    lines = []
    for name in sorted(names):
        data = git(repo, "cat-file", "blob", f"{full}:{name}")
        target = HERE / name
        if check:
            if not target.is_file() or target.read_bytes() != data:
                print(f"differs: {name}")
                differ += 1
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        lines.append(f"{hashlib.sha256(data).hexdigest()}  {name}")
    extra = sorted(str(p.relative_to(HERE)).replace("\\", "/") for p in HERE.rglob("*")
                   if p.is_file() and p.name not in OWN and
                   str(p.relative_to(HERE)).replace("\\", "/") not in names)
    for name in extra:
        print(f"not in the commit: {name}")
    print("\n".join(lines))
    listing = hashlib.sha256("\n".join(lines).encode()).hexdigest()
    print(f"commit {full}: {len(names)} files, {differ} differ, {len(extra)} extra; "
          f"listing sha256 {listing}")
    return 1 if (differ or extra) else 0


if __name__ == "__main__":
    sys.exit(main())
