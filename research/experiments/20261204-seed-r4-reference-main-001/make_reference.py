# SPDX-License-Identifier: GPL-3.0-or-later
"""Seed mapping revision 4 (ADR-0015): MSVC reference hashes of the research tool's recipe-pack
for the DEV-059 cases that research.core_identity checks (the cases and fixtures of
research/tools/check_core_identity.cmake, section 1).

usage: make_reference.py TOOL WORK OUT_JSON
  TOOL      seedarc_append4_study executable
  WORK      new, empty working directory (fixtures and archives go there)
  OUT_JSON  where to write {case: sha256}
"""
from pathlib import Path
import hashlib
import json
import subprocess
import sys

CASES = [
    ("big-9e-sdk-whole", "big", "solid/lzma2-9e-sdk/g1-r0/frame-whole"),
    ("big-9e-sdk-whole-dedup", "big", "solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup"),
    ("big-6-sdk-16MiB-j1", "big", "solid/lzma2-6-sdk/g1-r0/frame-16MiB"),
    ("big-6-sdk-16MiB-j2", "big", "solid/lzma2-6-sdk/g1-r0/frame-16MiB"),
    ("big-9e-liblzma-whole", "big", "solid/lzma2-9e/g1-r0/frame-whole"),
    ("far-1-sdk", "far", "solid/lzma2-1-sdk/g1-r0/frame-whole"),
    ("far-1-dict128-sdk", "far", "solid/lzma2-1-dict128MiB-sdk/g1-r0/frame-whole"),
    ("far-1-dict128-liblzma", "far", "solid/lzma2-1-dict128MiB/g1-r0/frame-whole"),
    ("small-9e-sdk-g2", "small/all", "solid/lzma2-9e-sdk/g2-r0/frame-whole"),
    ("small-first-9-sdk", "small/first", "solid/lzma2-9-sdk/g1-r0/frame-whole"),
]


def main():
    tool, work, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    work.mkdir(parents=False, exist_ok=False)
    tools = Path(__file__).resolve().parents[2] / "tools"
    py = [sys.executable, "-I", "-B"]
    subprocess.run(py + [str(tools / "recipe_fixture.py"), "big", str(work / "big")], check=True)
    subprocess.run(py + [str(tools / "recipe_fixture.py"), "far", str(work / "far")], check=True)
    subprocess.run(py + [str(tools / "bounded_fixture.py"), str(work / "small")], check=True)
    hashes = {}
    for name, tree, recipe in CASES:
        archive = work / f"{name}.sadx"
        subprocess.run([str(tool), "--jobs", "1", "recipe-pack", "seed", recipe, str(work / tree), str(archive)],
                       check=True, stdout=subprocess.DEVNULL)
        hashes[name] = hashlib.sha256(archive.read_bytes()).hexdigest()
        archive.unlink()
    out.write_text(json.dumps(hashes, indent=1, sort_keys=True) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
