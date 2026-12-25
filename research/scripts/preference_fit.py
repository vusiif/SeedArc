# SPDX-License-Identifier: GPL-3.0-or-later
"""Fits the score to the answers of preference_questions.py. Needs numpy.

    python -X utf8 preference_fit.py <questions.json> <answers.txt>

Chance of an option: softmax(-noise x score), score = ln(size) + a g(pack) + b g(unpack),
g(t) = ((t + t0)^p - 1) / p. "About the same" counts as a share of the answer for every option.
Maximum likelihood within wide bounds, by Nelder-Mead from many starts. Prints JSON.
"""
import json
import sys

import numpy as np

LOG, POWER = 1e-6, None
FORMS = {  # t0, power; None: free
    "P1 log": (0, LOG), "P2 log t0": (None, LOG), "P3 linear": (0, 1), "P4 free": (None, None)}
BOUNDS = {"a": (-14, 3), "b": (-14, 3), "noise": (-2, 6), "t0": (-3, 6), "power": (-1, 2)}


def unpack(x, form):
    t0, power = FORMS[form]
    x = list(x)
    a, b, noise = np.exp(x[:3])
    rest = x[3:]
    t0 = float(np.exp(rest.pop(0))) if t0 is None else t0
    power = rest.pop(0) if power is None else power
    return a, b, noise, t0, power if abs(power) > 1e-6 else 1e-6


def chances(q, x, form):
    a, b, noise, t0, p = unpack(x, form)
    o = np.array(q["options"], float)

    def g(t):  # shifted and scaled to elasticity 1 at one minute: the same choices, better numbers
        base = 60 + t0
        return (((t + t0) / base) ** p - 1) / p
    u = -noise * (np.log(o[:, 0]) + a * g(o[:, 1]) + b * g(o[:, 2]))
    e = np.exp(u - u.max())
    return e / e.sum()


def loss(q, answer, x, form):
    c = np.log(np.maximum(chances(q, x, form), 1e-12))
    return -(c.mean() if answer == 0 else c[answer - 1])


def lowest(f, x, low, high, steps=500):
    """Nelder-Mead within a box."""
    n = len(x)
    s = np.clip(np.vstack([x, x + np.eye(n) * .6]), low, high)
    v = np.array([f(p) for p in s])
    for _ in range(steps):
        order = np.argsort(v)
        s, v = s[order], v[order]
        if v[-1] - v[0] < 1e-7:
            break
        middle = s[:-1].mean(axis=0)

        def at(k):
            p = np.clip(middle + k * (s[-1] - middle), low, high)
            return p, f(p)
        p, y = at(-1)
        if y < v[0]:
            p2, y2 = at(-2)
            p, y = (p2, y2) if y2 < y else (p, y)
        elif y >= v[-2]:
            p, y = at(-.5 if y < v[-1] else .5)
            if y >= v[-1]:
                s[1:] = s[0] + .5 * (s[1:] - s[0])
                v[1:] = [f(q) for q in s[1:]]
                continue
        s[-1], v[-1] = p, y
    i = int(np.argmin(v))
    return s[i], v[i]


def total(items, form):
    """The summed loss as a function of the parameters, all questions at once."""
    o = np.ones((len(items), 3, 3))
    there = np.zeros((len(items), 3), bool)
    share = np.zeros((len(items), 3))
    for i, (q, y) in enumerate(items):
        k = len(q["options"])
        o[i, :k], there[i, :k] = q["options"], True
        share[i, :k] = 1 / k if y == 0 else np.arange(k) == y - 1

    def f(x):
        a, b, noise, t0, p = unpack(x, form)
        t = ((o[:, :, 1:] + t0) / (60 + t0)) ** p / p
        u = -noise * (np.log(o[:, :, 0]) + a * t[:, :, 0] + b * t[:, :, 1])
        u = np.where(there, u, -np.inf)
        u = u - u.max(axis=1, keepdims=True)
        e = np.exp(u)
        c = np.log(np.maximum(e / e.sum(axis=1, keepdims=True), 1e-12))
        return -(share * c).sum()
    return f


def fit(items, form, rng, starts=16):
    names = ["a", "b", "noise"] + (["t0"] if FORMS[form][0] is None else []) + (
        ["power"] if FORMS[form][1] is None else [])
    low, high = np.array([BOUNDS[n] for n in names]).T
    f = total(items, form)
    first = {"a": (-4, 0), "b": (-6, 0), "noise": (0, 4), "t0": (-1, 4), "power": (-.5, 1.5)}
    best = None
    for _ in range(starts):
        x, v = lowest(f, np.array([rng.uniform(*first[n]) for n in names]), low, high)
        x, v = lowest(f, x, low, high)
        if best is None or v < best[1]:
            best = x, v
    return best[0]


def main():
    questions = json.load(open(sys.argv[1], encoding="utf-8"))
    answers = [int(c) for c in open(sys.argv[2], encoding="utf-8").read().strip()]
    assert len(answers) == len(questions) and all(y <= len(q["options"]) for q, y in zip(questions, answers))
    by_id = {q["id"]: y for q, y in zip(questions, answers) if q["same_as"] is None}
    pairs = []
    for q, y in zip(questions, answers):
        if q["same_as"] is not None:
            now = y and len(q["options"]) + 1 - y
            pairs.append((q["same_as"], by_id[q["same_as"]], now))
    items = [(q, y) for q, y in zip(questions, answers) if q["same_as"] is None]
    train = [i for i in items if not i[0]["held_out"]]
    held = [i for i in items if i[0]["held_out"]]
    rng = np.random.default_rng(1)

    def hits(some, choose):
        return sum(1 for q, y in some if y and choose(q) == y - 1), sum(1 for _, y in some if y)
    rules = {"smallest": lambda q: int(np.argmin([o[0] for o in q["options"]])),
             "fastest": lambda q: int(np.argmin([o[1] for o in q["options"]]))}
    out = {"repeats": pairs, "baseline": {n: {"train": hits(train, f), "held_out": hits(held, f)}
                                          for n, f in rules.items()}, "forms": {}}
    for form in FORMS:
        one_out = []
        for i in range(len(train)):
            x = fit(train[:i] + train[i + 1:], form, rng, 8)
            one_out.append((loss(*train[i], x, form), int(np.argmax(chances(train[i][0], x, form)))))
        x = fit(train, form, rng)
        out["forms"][form] = {
            "parameters": dict(zip(("a", "b", "noise", "t0", "power"), map(float, unpack(x, form)))),
            "train_loss": float(np.mean([loss(*i, x, form) for i in train])),
            "one_out_loss": float(np.mean([l for l, _ in one_out])),
            "one_out_hits": (sum(1 for (_, y), (_, c) in zip(train, one_out) if y and c == y - 1),
                             sum(1 for _, y in train if y)),
            "held_out_loss": float(np.mean([loss(*i, x, form) for i in held])),
            "held_out_hits": hits(held, lambda q: int(np.argmax(chances(q, x, form)))),
            "misses": [(q["position"], y, [round(float(c), 2) for c in chances(q, x, form)])
                       for q, y in items if y and int(np.argmax(chances(q, x, form))) != y - 1]}
    out["guessing_loss"] = float(np.mean([np.log(len(q["options"])) for q, _ in train]))
    print(json.dumps(out, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
