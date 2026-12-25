# SPDX-License-Identifier: GPL-3.0-or-later
"""Where the axes should start for given files, from a sample instead of whole archives.

    python -X utf8 start_by_files.py <raw-in1.jsonl> <raw-us2.jsonl> > results.jsonl

Re-reads the measurements of AXIS-001. A habit x says: the fastest point whose archive is at most
x larger than medium's. Compared with the point the whole archives give: one place for all files;
the share of packed files alone; the sample. Constants come from India, there without the tree.
Criteria: research/experiments/20261225-start-by-files-main-001/record.md.
"""
import collections
import json
import math
import statistics
import sys

POINTS = ["zstd-6", "zstd-9", "zstd-12", "faster", "lzma2-5", "lzma2-7", "medium"]
HABITS = (.03, .07, .15, .25)


def load(path):
    trees, full, sample = {}, {}, {}
    for line in open(path, encoding="utf-8"):
        r = json.loads(line)
        if r["kind"] == "tree":
            trees[r["tree"]] = r
        elif r["kind"] in ("full", "sample") and r["exit"] == 0:
            into = full if r["kind"] == "full" else sample
            old = into.get((r["tree"], r["point"]))
            into[r["tree"], r["point"]] = (r["bytes"], min(r["wall_s"], old[1] if old else math.inf))
    return trees, full, sample


def main():
    india, us = load(sys.argv[1]), load(sys.argv[2])

    def probe(run, t, p):
        """The plain files packed as the sample was, before the factor of the point."""
        got = run[2].get((t, "fastest" if p.startswith("zstd") or p == "faster" else "lzma2-5"))
        return run[0][t]["plain_bytes"] * got[0] / run[0][t]["sample_bytes"] if got else 0

    def constants(known):
        trees, full, _ = india
        packed = {t: trees[t]["bytes"] - trees[t]["plain_bytes"] for t in known}
        useful = [t for t in known if trees[t]["plain_bytes"] > .1 * packed[t]]
        factor = {p: statistics.median((full[t, p][0] - packed[t]) / probe(india, t, p) for t in useful)
                  for p in POINTS}
        ratio = statistics.median((full[t, "medium"][0] - packed[t]) / trees[t]["plain_bytes"] for t in useful)
        grows = {p: statistics.median((full[t, p][0] - packed[t]) / (full[t, "medium"][0] - packed[t])
                                      for t in useful) for p in POINTS}
        mean = {p: math.exp(statistics.fmean(math.log(full[t, p][0] / full[t, "medium"][0]) for t in known))
                for p in POINTS}
        return factor, ratio, grows, mean

    def first(size, x):
        return next(i for i, p in enumerate(POINTS) if size[p] <= (1 + x) * size["medium"] + 1e-9)

    totals = collections.defaultdict(list)
    for place, run in (("india", india), ("us", us)):
        for t, tree in run[0].items():
            factor, ratio, grows, mean = constants([k for k in india[0] if place == "us" or k != t])
            packed, plain = tree["bytes"] - tree["plain_bytes"], tree["plain_bytes"]
            sizes = {"fixed": mean, "share": {p: packed + plain * ratio * grows[p] for p in POINTS},
                     "sample": {p: packed + min(plain, probe(run, t, p) * factor[p]) for p in POINTS}}
            true = {p: run[1][t, p][0] for p in POINTS}
            for x in HABITS:
                right = first(true, x)
                for way, size in sizes.items():
                    i = first(size, x)
                    larger = true[POINTS[i]] / true["medium"] - 1
                    slower = run[1][t, POINTS[i]][1] / run[1][t, POINTS[right]][1]
                    row = {"place": place, "tree": t, "habit": x, "way": way, "right": POINTS[right],
                           "chosen": POINTS[i], "steps": i - right, "larger": round(larger, 3),
                           "slower": round(slower, 2),
                           "ok": abs(i - right) <= 1 or (larger <= x + .01 and slower <= 1.25),
                           "broken": larger > x + .05}
                    totals[place, way].append(row)
                    print(json.dumps(row))
    for (place, way), rows in totals.items():
        n = len(rows)
        print(json.dumps({"total": place, "way": way, "cases": n, "ok": sum(r["ok"] for r in rows),
                          "exact": sum(r["steps"] == 0 for r in rows), "broken": sum(r["broken"] for r in rows),
                          "mean_steps": round(sum(abs(r["steps"]) for r in rows) / n, 2),
                          "slower": round(math.exp(sum(math.log(r["slower"]) for r in rows) / n), 2)}))


if __name__ == "__main__":
    main()
