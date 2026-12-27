"""python -I analyze.py raw.jsonl > analysis.txt"""
import json
import sys

rows = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8")]
kind = lambda k: [r for r in rows if r["kind"] == k]
kept, steps = kind("kept"), kind("step")
separate = sum(r["separate"] for r in kept)
history = kept[-1]["history"]
print("installers      ", sum(r["installer_bytes"] for r in kind("version")))
print("separate .sarc  ", separate)
print("history         ", history, f"{history / separate:.1%} of separate")
print("all at once     ", kind("all_at_once")[0]["bytes"])
for r in kept:
    print(r["version"], "separate", r["separate"], "added", r["added"], f"{r['added'] / r['separate']:.1%}")
sizes = {r["version"]: r["bytes"] for r in kind("version")}
alone = patch = 0
for r in steps:
    a, p = (sum(c[k] for c in r["changed"]) for k in ("zstd_alone", "zstd_patch"))
    alone, patch = alone + a, patch + p
    print(r["old"], "->", r["new"], "same files", r["same_files"], f"same bytes {r['same_bytes'] / sizes[r['new']]:.1%}",
          "changed", len(r["changed"]), "new", len(r["new_files"]), "gone", len(r["gone_files"]), "zstd alone", a, "patch", p)
added = sum(r["added"] for r in kept[1:])
print("added in all", added, "changed files by zstd alone", alone, "patch", patch, f"patch/added {patch / added:.1%}")
for r in kind("taken_out"):
    print(r["version"], "same", r["same_files_and_times"], "packed again identical", r["packed_again_identical"])
