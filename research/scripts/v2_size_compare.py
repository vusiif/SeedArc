# SPDX-License-Identifier: GPL-3.0-or-later
"""Whole-archive size of format version 2 against version 1, packed by the real program.

    python -X utf8 v2_size_compare.py <seedarc> <work> <out.jsonl> <name>=<tree> ...

For every tree and tier: version 1, and version 2 with front tables off and on. At the fastest tier
also the default, a round trip of both version 2 archives, and ten one-file appends. One JSON line
per archive; an archive is deleted once measured. No times: the machine may be busy.
"""
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys

TIERS = ("fastest", "medium", "smallest")
VARIANTS = {
    "v1": [],
    "v2-off": ["--format", "sarc2", "--front-tables", "off"],
    "v2-on": ["--format", "sarc2", "--front-tables", "on"],
    "v2-default": ["--format", "sarc2"],
}


def run(*args):
    done = subprocess.run([str(a) for a in args], capture_output=True, encoding="utf-8")
    if done.returncode != 0:
        sys.exit(f"{args}: exit {done.returncode}: {done.stderr}")
    return done.stdout


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def tree(root):
    return {p.relative_to(root).as_posix(): (p.stat().st_mtime_ns // 100, digest(p))
            for p in root.rglob("*") if p.is_file()}


def main():
    seedarc, work, out = (pathlib.Path(a) for a in sys.argv[1:4])
    work.mkdir(parents=True)  # never an existing directory
    with open(out, "x", encoding="utf-8", newline="\n") as log:
        def note(**row):
            log.write(json.dumps(row) + "\n")
            log.flush()

        for name, root in (a.split("=", 1) for a in sys.argv[4:]):
            root = pathlib.Path(root)
            for tier in TIERS:
                for variant, options in VARIANTS.items():
                    if variant == "v2-default" and tier != "fastest":
                        continue
                    archive = work / f"{name}-{tier}-{variant}.sarc"
                    run(seedarc, "compress", root, "-o", archive, "--tier", tier, "--jobs", 2,
                        *options)
                    d = json.loads(run(seedarc, "describe", archive))
                    g = d["generations"][0]
                    note(tree=name, tier=tier, variant=variant, bytes=archive.stat().st_size,
                         files=d["files"], frames=d["frames"], raw_bytes=d["raw_bytes"],
                         front_tables=g.get("front_tables"),
                         fingerprint=g.get("content_fingerprint"), sha256=digest(archive))
                    run(seedarc, "verify", archive, "--jobs", 2)
                    if tier == "fastest" and variant in ("v2-off", "v2-on"):
                        back = work / "back"
                        run(seedarc, "extract", archive, "-o", back, "--jobs", 2)
                        if tree(root) != tree(back):
                            sys.exit(f"{archive}: the tree came back different")
                        note(tree=name, tier=tier, variant=variant, round_trip=True)
                        shutil.rmtree(back)
                    if tier == "fastest" and variant != "v2-default":
                        now = archive
                        for i in range(10):
                            one = work / f"added-{i}.txt"
                            one.write_text(f"added file {i}\n" * 20, encoding="ascii")
                            grown = work / f"grown-{i}.sarc"
                            run(seedarc, "append", now, one, "-o", grown, *options[2:])
                            now.unlink()
                            one.unlink()
                            now = grown
                        note(tree=name, tier=tier, variant=variant, appends=10,
                             bytes=now.stat().st_size)
                        run(seedarc, "verify", now, "--jobs", 2)
                        now.unlink()
                    else:
                        archive.unlink()


main()
