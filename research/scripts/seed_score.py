# SPDX-License-Identifier: GPL-3.0-or-later
"""How well can a weighted score choose a recipe? Re-reads the India rows of route A.

    python -X utf8 seed_score.py <raw.jsonl> > scores.jsonl

Cost of a recipe on a tree: ln(bytes) + a ln(pack s) + b ln(unpack s) + c ln(memory), lower is
better; differences read as "equivalent size". For every weight setting and tree, the loss against
the best of the 16 recipes there of: the best of the four measured tiers for these weights; one
recipe for all trees; the recipe of the three nearest trees by content features. The last three
are chosen without the trees of the same kind (first word of the name). One JSON line per setting.
"""
import collections
import itertools
import json
import math
import re
import sys

TIERS = {"smaller": "lzma2-9e-dict128MiB-sdk/256", "medium": "lzma2-9e-sdk/32",
         "faster": "zstd-15/32", "fastest": "zstd-3/32"}
PACK, UNPACK, MEMORY = (0, .02, .05, .1, .2, .5), (0, .02, .1), (0, .05)


def short(recipe):
    parts = recipe.split("/")
    return f"{parts[1]}/{re.search(r'frame-(\d+)', recipe)[1]}"


def main():
    runs, features = collections.defaultdict(list), {}
    for line in open(sys.argv[1], encoding="utf-8"):
        r = json.loads(line)
        if r["kind"] == "eval":
            runs[r["tree"], short(r["recipe"])].append(r)
        elif r["kind"] == "features":
            t0, t1, t2 = (r["features"][k] for k in ("tier0", "tier1a", "tier1b"))
            features[r["tree"]] = [
                t0["ext_bin_exec_ratio"], t0["ext_text_src_ratio"], t0["ext_compressed_media_ratio"],
                t1["dedup_ratio"], t2["probe_text_ratio"], t2["probe_utf8_cjk_ratio"],
                t2["probe_x86_ratio"], t2["probe_high_entropy_75_ratio"],
                t2["probe_weighted_entropy"] / 8, math.log2(t0["total_bytes"]) / 8]
    trees, recipes = sorted({t for t, _ in runs}), sorted({r for _, r in runs})
    facts = {k: [math.log(f) for f in (v[0]["bytes"], min(x["compress"]["wall_s"] for x in v),
                                       min(x["verify_wall_s"] for x in v),
                                       min(x["compress"]["maxrss_bytes"] for x in v))]
             for k, v in runs.items()}
    kind = {t: re.match("[a-z]+", t)[0] for t in trees}
    for w in itertools.product((1,), PACK, UNPACK, MEMORY):
        cost = {k: sum(a * b for a, b in zip(w, f)) for k, f in facts.items()}
        best = {t: min(cost[t, r] for r in recipes) for t in trees}
        loss = {k: v - best[k[0]] for k, v in cost.items()}

        def pick(among, near):
            return min(among, key=lambda r: sum(loss[t, r] for t in near))

        rows = {}
        for t in trees:
            others = [o for o in trees if kind[o] != kind[t]]
            near = sorted(others, key=lambda o: math.dist(features[o], features[t]))[:3]
            rows[t] = {"tier": loss[t, pick(TIERS.values(), others)],
                       "fixed": loss[t, pick(recipes, others)], "nearest": loss[t, pick(recipes, near)],
                       "medium": loss[t, TIERS["medium"]],
                       "best": min(recipes, key=lambda r: cost[t, r])}
        print(json.dumps({"pack": w[1], "unpack": w[2], "memory": w[3],
                          "fixed_recipe": pick(recipes, trees), "tier": pick(TIERS.values(), trees),
                          "trees": rows}))


if __name__ == "__main__":
    main()
