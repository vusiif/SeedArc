# SPDX-License-Identifier: GPL-3.0-or-later
"""Simulates people whose default place on the time / size axes follows their habit. Needs numpy.

    python -X utf8 default_offset_sim.py > results.jsonl
    python -X utf8 default_offset_sim.py median > results-median.jsonl

The second is the round after the first was seen: the place is the weighted median of the points
packed at. A drag weighs 1 (an end 0.5), a pack without one w0; all fade by g with every pack; the
start is medium with weight 1. Other chance events than in the first round.

Rules and criteria: research/experiments/20261225-default-offset-main-001/record.md. Every rule
sees the same people and the same chance events.
"""
import itertools
import json
import sys

import numpy as np

TIME = [.0351, .0563, .0857, .1610, .4743, .6306, .7553, 1, 1.5310, 1.8338, 2.8577]
AXIS = np.log(TIME)
MIDDLE = AXIS[1:-1]
PEOPLE = {"balanced": (7, 7), "small": (9, 9), "fast": (4, 4), "very fast": (2, 2), "changed": (9, 3)}
WORLDS = {"choose": (.25, .5, .5, .1), "lazy": (.25, .5, .2, .1), "fussy": (.25, .35, .8, .1),
          "fickle": (.4, .5, .5, .2)}  # spread, tolerance, chance to drag, whims
USERS, PACKS, CHANGE = 4000, 120, 60


def nearest(points, x):
    return points[np.abs(x[:, None] - points).argmin(axis=1)]


def median(x):
    """Of the drags needed; those who never got there count as infinite."""
    m = float(np.median(x))
    return m if np.isfinite(m) else None


def run(people, world, rule):
    spread, tolerance, drag, whims = WORLDS[world]
    k, k0, faster = rule
    rng = np.random.default_rng([len(people), *map(ord, people + world)])
    place, side = np.zeros(USERS), np.zeros(USERS)
    bad = np.zeros((PACKS, USERS), bool)
    drags = np.zeros(USERS)
    first = [np.full(USERS, np.inf), np.full(USERS, np.inf)]  # drags until content, from each start
    hurt = calm = 0
    after_whim = np.zeros(USERS, bool)
    for t in range(PACKS):
        late = int(t >= CHANGE)
        if t == CHANGE:
            drags[:] = 0
        true = AXIS[PEOPLE[people][late]]
        shown = nearest(MIDDLE, place)
        bad[t] = np.abs(shown - true) > tolerance
        first[late] = np.where(~bad[t] & np.isinf(first[late]), drags, first[late])
        if t != CHANGE:
            calm += after_whim.sum()
            hurt += (after_whim & bad[t]).sum()
        whim = rng.random(USERS) < whims
        ends = rng.random(USERS) < .5
        other = np.where(ends, AXIS[rng.integers(0, 2, USERS) * 10], AXIS[rng.integers(0, 11, USERS)])
        want = np.where(whim, other, true + rng.normal(0, spread, USERS))
        dragged = (np.abs(shown - want) > tolerance) & (rng.random(USERS) < drag)
        to = nearest(AXIS, want)
        end = (to == AXIS[0]) | (to == AXIS[-1])
        to = np.clip(to, MIDDLE[0], MIDDLE[-1])
        way = np.sign(to - place)
        step = np.where(faster & (way == side), max(k, min(.8, 2 * k)), k) * np.where(end & (k < 1), .5, 1)
        after_whim = whim & dragged & ~bad[t]
        place = np.where(dragged, place + step * (to - place), place + k0 * (shown - place))
        side = np.where(dragged, way, side)
        drags += dragged
    return {"bad": float(bad.mean()), "first": median(first[0]), "again": median(first[1]),
            "hurt": float(hurt / max(1, calm)), "drags": float(drags.mean())}


def run_median(people, world, rule):
    """As run(), for the second round; rule: w0, g, or None for the last point dragged to."""
    spread, tolerance, drag, whims = WORLDS[world]
    rng = np.random.default_rng([2, len(people), *map(ord, people + world)])
    weight = np.zeros((USERS, len(MIDDLE)))
    weight[:, 6] = 1  # medium
    bad = np.zeros((PACKS, USERS), bool)
    drags = np.zeros(USERS)
    first = [np.full(USERS, np.inf), np.full(USERS, np.inf)]
    hurt = calm = 0
    after_whim = np.zeros(USERS, bool)
    for t in range(PACKS):
        late = int(t >= CHANGE)
        if t == CHANGE:
            drags[:] = 0
        true = AXIS[PEOPLE[people][late]]
        at = (weight.cumsum(axis=1) >= weight.sum(axis=1, keepdims=True) / 2 - 1e-12).argmax(axis=1)
        shown = MIDDLE[at]
        bad[t] = np.abs(shown - true) > tolerance
        first[late] = np.where(~bad[t] & np.isinf(first[late]), drags, first[late])
        if t != CHANGE:
            calm += after_whim.sum()
            hurt += (after_whim & bad[t]).sum()
        whim = rng.random(USERS) < whims
        ends = rng.random(USERS) < .5
        other = np.where(ends, AXIS[rng.integers(0, 2, USERS) * 10], AXIS[rng.integers(0, 11, USERS)])
        want = np.where(whim, other, true + rng.normal(0, spread, USERS))
        dragged = (np.abs(shown - want) > tolerance) & (rng.random(USERS) < drag)
        to = np.abs(want[:, None] - AXIS).argmin(axis=1)
        end = (to == 0) | (to == 10)
        to = np.clip(to, 1, 9) - 1
        after_whim = whim & dragged & ~bad[t]
        if rule is None:
            weight[dragged] = 0
            weight[dragged, to[dragged]] = 1
        else:
            weight *= rule[1]
            rows = np.arange(USERS)
            weight[rows, np.where(dragged, to, at)] += np.where(dragged, np.where(end, .5, 1), rule[0])
        drags += dragged
    return {"bad": float(bad.mean()), "first": median(first[0]), "again": median(first[1]),
            "hurt": float(hurt / max(1, calm)), "drags": float(drags.mean())}


def summary(world, rule, runner=run):
    r = {p: runner(p, world, rule) for p in PEOPLE}
    names = {"k": rule[0], "k0": rule[1], "faster": rule[2]} if runner is run else (
        {"w0": rule[0], "g": rule[1]} if rule else {})
    return {"world": world, **names,
            "bad": round(np.mean([v["bad"] for v in r.values()]) * 100, 2),
            "bad_by": {p: round(v["bad"] * 100, 1) for p, v in r.items()},
            "first": {p: r[p]["first"] for p in ("small", "fast", "very fast")},
            "again": r["changed"]["again"],
            "hurt": round(100 * max(v["hurt"] for v in r.values()), 1)}


def passes(s):
    return (s["bad_by"]["balanced"] <= 5 and all(v is not None and v <= 3 for v in s["first"].values())
            and s["hurt"] <= 10 and s["again"] is not None and s["again"] <= 4)


def second():
    rows = [summary("choose", r, run_median)
            for r in itertools.product((0, .05, .1, .15, .2, .3), (.7, .8, .85, .9, .95))]
    for s in rows:
        s["passes"] = passes(s)
        print(json.dumps(s))
    good = [s for s in rows if s["passes"]]
    chosen = min(good, key=lambda s: s["bad"]) if good else None
    print(json.dumps({"chosen": chosen}))
    best = chosen or min(rows, key=lambda s: s["bad"])
    for world in WORLDS:
        for name, rule in (("last", None), ("chosen" if chosen else "least bad", (best["w0"], best["g"]))):
            print(json.dumps({"compare": name, **summary(world, rule, run_median)}))


def main():
    if sys.argv[1:] == ["median"]:
        return second()
    fixed, last = (0, 0, False), (1, 0, False)
    rows = [summary("choose", r) for r in itertools.product((.2, .3, .4, .5, .7), (0, .05, .1), (False, True))]
    for s in rows:
        s["passes"] = passes(s)
        print(json.dumps(s))
    good = [s for s in rows if s["passes"]]
    chosen = min(good, key=lambda s: s["bad"]) if good else None
    if chosen:
        simple = [s for s in good if not s["faster"] and s["k0"] == 0 and s["bad"] < chosen["bad"] + .5]
        chosen = min(simple, key=lambda s: s["bad"]) if simple else chosen
    print(json.dumps({"chosen": chosen}))
    for world in WORLDS:
        for name, rule in (("fixed", fixed), ("last", last),
                           *([("chosen", (chosen["k"], chosen["k0"], chosen["faster"]))] if chosen else [])):
            print(json.dumps({"compare": name, **summary(world, rule)}))


if __name__ == "__main__":
    main()
