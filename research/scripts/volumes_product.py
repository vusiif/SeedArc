# SPDX-License-Identifier: GPL-3.0-or-later
"""Sizes of archives in volumes, and what extract --salvage saves with each volume missing.

    python volumes_product.py SEEDARC WORK OUT.jsonl name=tree ...

Packs every tree with two tiers into one file (with and without front tables) and into about ten
volumes, all with seedarc itself; joins the volumes; then takes each volume away in turn, salvages
the rest and compares every file saved with the tree. WORK must be empty; its contents are removed.
"""
import hashlib
import json
import math
import pathlib
import shutil
import subprocess
import sys

HEAD = 144
IDLE = getattr(subprocess, "IDLE_PRIORITY_CLASS", 0)


def run(*args, ok=(0,)):
    r = subprocess.run([str(a) for a in args], capture_output=True, creationflags=IDLE)
    if r.returncode not in ok:
        sys.exit(f"{args}: exit {r.returncode}: {r.stderr.decode('utf-8', 'replace')}")
    return r


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def tree_of(root):
    return {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}


def main():
    exe, work, out = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]), sys.argv[3]
    if any(work.iterdir()):
        sys.exit("WORK is not empty")
    for item in sys.argv[4:]:
        name, root = item.split("=", 1)
        files = {k: (p.stat().st_size, digest(p)) for k, p in tree_of(pathlib.Path(root)).items()}
        total = sum(size for size, _ in files.values())
        for tier in ("fastest", "medium"):
            pack = ("compress", root, "--format", "sarc2", "--tier", tier, "--jobs", 2)
            plain, tables = work / "plain.sarc", work / "tables.sarc"
            run(exe, *pack, "--front-tables", "off", "-o", plain)
            run(exe, *pack, "--front-tables", "on", "-o", tables)
            size = max(65536, math.ceil(tables.stat().st_size / 10) + HEAD)
            volumes = work / "set"
            volumes.mkdir()
            run(exe, *pack, "--volume-size", size, "-o", volumes / "v.sarc")
            parts = sorted(volumes.iterdir())
            run(exe, "join", parts[0], "-o", work / "joined.sarc")
            row = {"tree": name, "tier": tier, "files": len(files), "bytes": total,
                   "plain": plain.stat().st_size, "tables": tables.stat().st_size,
                   "volume_size": size, "volumes": len(parts),
                   "set": sum(p.stat().st_size for p in parts),
                   "join_same": digest(work / "joined.sarc") == digest(tables), "lost": []}
            for gone in parts:
                aside = work / "aside"
                gone.rename(aside)
                left = next(p for p in parts if p != gone)
                saved = work / "saved"
                r = run(exe, "extract", left, "-o", saved, "--salvage", "--jobs", 2, ok=(0, 1))
                got = tree_of(saved) if saved.exists() else {}
                wrong = [k for k, p in got.items()
                         if files.get(k) != (p.stat().st_size, digest(p))]
                bytes_saved = sum(files[k][0] for k in got if k in files)
                row["lost"].append({"exit": r.returncode, "files": len(files) - len(got),
                                    "bytes": total - bytes_saved, "wrong": len(wrong)})
                shutil.rmtree(saved, ignore_errors=True)
                aside.rename(gone)
            with open(out, "a", encoding="utf-8", newline="\n") as f:
                f.write(json.dumps(row) + "\n")
            for p in (plain, tables, work / "joined.sarc"):
                p.unlink()
            shutil.rmtree(volumes)


main()
