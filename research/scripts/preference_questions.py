# SPDX-License-Identifier: GPL-3.0-or-later
"""Choice questions for fitting the seed score to what a person prefers. Needs numpy.

    python -X utf8 preference_questions.py <raw.jsonl> <template.html> <output directory>

Sizes and times are the India rows of route A (pack, verify), scaled to folders of 100 MB to 60 GB
and rounded as shown. Of random questions without a dominated option, whose options differ by 1.5
times in packing or twice in unpacking, those are taken that tell
most about the parameters of the score (expected information over samples from a wide prior).
Writes questions.json and page.html. 36 questions, 9 of them held out, and 4 asked twice.
"""
import collections
import json
import math
import pathlib
import random
import re
import sys

import numpy as np

SCALES = {"100 MB": 1e8, "1 GB": 1e9, "10 GB": 1e10, "60 GB": 6e10}
PAIRS, TRIPLES, NOISE = 4, 5, 0.03
rng = random.Random(20261225)
nrng = np.random.default_rng(20261225)


def shown_time(s):
    """Seconds as they are shown: whole seconds, then 5 s, then minutes."""
    if s < 60:
        return max(1, round(s))
    return 5 * round(s / 5) if s < 600 else 60 * round(s / 60)


def shown_size(b):
    return float(f"{b:.3g}")


def utility(options, p):
    """Of every option (rows) for every sample (columns); higher is better."""
    size, pack, unpack = (np.array([o[k] for o in options], float)[:, None] for k in range(3))

    def g(t):  # Box-Cox, scaled so that the weight is the elasticity at one minute
        base = 60 + p["t0"]
        return (((t + p["t0"]) / base) ** p["power"] - 1) / p["power"]
    return -(np.log(size) + p["a"] * g(pack) + p["b"] * g(unpack)) / NOISE


def shares(options, p):
    u = utility(options, p)
    e = np.exp(u - u.max(axis=0))
    return e / e.sum(axis=0)


def entropy(q):
    return -(q * np.log(np.maximum(q, 1e-300))).sum(axis=0)


def main():
    runs, total = collections.defaultdict(list), {}
    for line in open(sys.argv[1], encoding="utf-8"):
        r = json.loads(line)
        if r["kind"] == "eval":
            runs[r["tree"], r["recipe"]].append(r)
        elif r["kind"] == "features":
            total[r["tree"]] = r["features"]["tier0"]["total_bytes"]
    facts = collections.defaultdict(dict)
    for (tree, recipe), v in runs.items():
        facts[tree][recipe] = (v[0]["bytes"], min(x["compress"]["wall_s"] for x in v),
                               min(x["verify_wall_s"] for x in v))
    n = 4000
    a = np.exp(nrng.uniform(math.log(.01), math.log(.6), n))
    prior = {"a": a, "b": a * nrng.uniform(0, 1.5, n), "t0": np.exp(nrng.uniform(-.7, 3.4, n)),
             "power": nrng.uniform(.01, 1.2, n)}
    weight = np.full(n, 1 / n)
    chosen = []
    for scale, target in SCALES.items():
        for count, wanted in ((2, PAIRS), (3, TRIPLES)):
            pool = []
            for _ in range(1500):
                tree = rng.choice(sorted(facts))
                recipes = rng.sample(sorted(facts[tree]), count)
                f = target / total[tree]
                o = [(shown_size(s * f), shown_time(c * f), shown_time(d * f))
                     for s, c, d in (facts[tree][r] for r in recipes)]
                if any(all(x <= y for x, y in zip(p, q)) for p in o for q in o if p is not q):
                    continue
                if any(max(p[1], q[1]) < 1.5 * min(p[1], q[1]) and max(p[2], q[2]) < 2 * min(p[2], q[2])
                       for p in o for q in o if p is not q):
                    continue  # a difference nobody would feel
                q = shares(o, prior)
                gain = entropy(q @ weight) - (entropy(q) * weight).sum()
                pool.append((float(gain), tree, recipes, o))
            pool.sort(key=lambda x: -x[0])
            taken = []
            for g, tree, recipes, o in pool:
                used = sum(c["tree"] == tree for c in chosen + taken)
                near = any(all(abs(math.log(x / y)) < .25 for p, q in zip(sorted(o), sorted(t["options"]))
                               for x, y in zip(p, q)) for t in taken if len(t["options"]) == count)
                if used < 3 and not near:
                    taken.append({"tree": tree, "scale": scale, "input_bytes": int(target),
                                  "recipes": recipes, "options": o, "information": round(g, 3)})
                if len(taken) == wanted:
                    break
            assert len(taken) == wanted
            chosen += taken
    for scale in SCALES:  # held out: per size one with two options, and five more with three
        mine = [c for c in chosen if c["scale"] == scale]
        for size, k in ((2, 1), (3, 1)):
            for c in rng.sample([c for c in mine if len(c["options"]) == size], k):
                c["held_out"] = True
    rng.choice([c for c in chosen if not c.get("held_out") and len(c["options"]) == 3])["held_out"] = True
    rng.shuffle(chosen)
    for i, c in enumerate(chosen):
        c["same_as"] = None
        c.setdefault("held_out", False)
        c["id"] = i + 1
    again = []
    for c in [c for c in chosen[:18] if not c["held_out"]][:12:3]:
        order = list(range(len(c["options"])))[::-1]
        again.append({**c, "same_as": c["id"], "recipes": [c["recipes"][k] for k in order],
                      "options": [c["options"][k] for k in order]})
    for k, c in enumerate(again):
        chosen.insert(27 + 3 * k + k, c)
    for i, c in enumerate(chosen):
        c["position"] = i + 1
    out = pathlib.Path(sys.argv[3])
    text = json.dumps(chosen, ensure_ascii=False, indent=1)
    (out / "questions.json").write_text(text + "\n", encoding="utf-8", newline="\n")
    public = [{"n": c["input_bytes"], "o": c["options"]} for c in chosen]
    page = pathlib.Path(sys.argv[2]).read_text(encoding="utf-8")
    assert page.count("/*QUESTIONS*/[]") == 1
    page = page.replace("/*QUESTIONS*/[]", json.dumps(public, separators=(",", ":")))
    (out / "page.html").write_text(page, encoding="utf-8", newline="\n")
    print(len(chosen), "questions,", sum(c["held_out"] for c in chosen), "held out")
    for c in chosen:
        print(c["position"], c["scale"], c["same_as"] or "", "H" if c["held_out"] else "",
              c["information"], c["options"])


if __name__ == "__main__":
    main()
