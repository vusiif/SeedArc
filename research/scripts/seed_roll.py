# SPDX-License-Identifier: GPL-3.0-or-later
"""How many whole-tree trials until the best score is near? Same data and score as seed_score.py.

    python -X utf8 seed_roll.py <raw.jsonl>

"random" tries recipes in random order (mean over all orders). "ordered" tries them by their mean
loss on the trees of other kinds. Prints the mean loss, and the share of cases within 1 %, after k.
"""
import collections
import itertools
import json
import math
import re
import sys

from seed_score import MEMORY, PACK, UNPACK, short


def main():
    runs = collections.defaultdict(list)
    for line in open(sys.argv[1], encoding="utf-8"):
        r = json.loads(line)
        if r["kind"] == "eval":
            runs[r["tree"], short(r["recipe"])].append(r)
    trees, recipes = sorted({t for t, _ in runs}), sorted({r for _, r in runs})
    kind = {t: re.match("[a-z]+", t)[0] for t in trees}
    facts = {k: [math.log(f) for f in (v[0]["bytes"], min(x["compress"]["wall_s"] for x in v),
                                       min(x["verify_wall_s"] for x in v),
                                       min(x["compress"]["maxrss_bytes"] for x in v))]
             for k, v in runs.items()}
    n, out = len(recipes), {k: collections.defaultdict(list) for k in range(1, len(recipes) + 1)}
    for w in itertools.product((1,), PACK, UNPACK, MEMORY):
        cost = {k: sum(a * b for a, b in zip(w, f)) for k, f in facts.items()}
        loss = {(t, r): cost[t, r] - min(cost[t, x] for x in recipes) for t in trees for r in recipes}
        for t in trees:
            others = [o for o in trees if kind[o] != kind[t]]
            order = sorted(recipes, key=lambda r: sum(loss[o, r] for o in others))
            ranked = sorted(loss[t, r] for r in recipes)
            for k in out:
                least = min(loss[t, r] for r in order[:k])
                # Chance that the i-th best is the best of k drawn without replacement.
                chance = [math.comb(n - 1 - i, k - 1) / math.comb(n, k) for i in range(n)]
                out[k]["ordered"].append(least)
                out[k]["ordered_1pc"].append(least < .01)
                out[k]["random"].append(sum(c * x for c, x in zip(chance, ranked)))
                out[k]["random_1pc"].append(sum(c for c, x in zip(chance, ranked) if x < .01))
    for k, row in out.items():
        print(json.dumps({"tries": k} | {a: round(sum(v) / len(v), 5) for a, v in row.items()}))


if __name__ == "__main__":
    main()
