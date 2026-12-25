# SPDX-License-Identifier: GPL-3.0-or-later
"""Looks at more forms of the score AFTER the answers were seen: ideas only, no verdict.

    python -X utf8 preference_explore.py <questions.json> <answers.txt>

W: P1 with the noise free to go lower. S: ln(t + t0 x GB^e), so what counts as a short wait
grows with the folder. SP: ((1 + t / (t0 x GB^e))^p - 1) / p. Prints JSON lines: loss leaving
one question out, hits, the answers missed. All 36 questions that are not repeats are used.
"""
import json
import sys

import numpy as np

import preference_fit as pf

FORMS = {"W": ("a", "b", "noise"), "S e=0": ("a", "b", "noise", "t0"),
         "S e=0.5": ("a", "b", "noise", "t0"), "S e=1": ("a", "b", "noise", "t0"),
         "SP e=1": ("a", "b", "noise", "t0", "power")}
BOUNDS = {"a": (-14, 9), "b": (-14, 9), "noise": (-9, 6), "t0": (-4, 6), "power": (-1, 3)}
FIRST = {"a": (-4, 0), "b": (-6, 0), "noise": (0, 4), "t0": (-1, 4), "power": (-.5, 1.5)}


def chances(q, x, form):
    o = np.array(q["options"], float)
    a, b, noise = np.exp(x[:3])
    t = o[:, 1:]
    if form == "W":
        g = np.log(t)
    else:
        t0 = np.exp(x[3]) * (q["input_bytes"] / 1e9) ** float(form.split("=")[1])
        p = x[4] if len(x) > 4 else 0
        g = np.log(t + t0) if abs(p) < 1e-6 else ((1 + t / t0) ** p - 1) / p
    u = -noise * (np.log(o[:, 0]) + a * g[:, 0] + b * g[:, 1])
    e = np.exp(u - u.max())
    return e / e.sum()


def loss(q, y, x, form):
    c = np.log(np.maximum(chances(q, x, form), 1e-12))
    return -(c.mean() if y == 0 else c[y - 1])


def fit(items, form, rng, starts):
    names = FORMS[form]
    low, high = np.array([BOUNDS[n] for n in names]).T
    best = None
    for _ in range(starts):
        x = np.array([rng.uniform(*FIRST[n]) for n in names])
        for _ in range(2):
            x, v = pf.lowest(lambda z: sum(loss(q, y, z, form) for q, y in items), x, low, high, 250)
        if best is None or v < best[1]:
            best = x, v
    return best[0]


def main():
    questions = json.load(open(sys.argv[1], encoding="utf-8"))
    answers = [int(c) for c in open(sys.argv[2], encoding="utf-8").read().strip()]
    items = [(q, y) for q, y in zip(questions, answers) if q["same_as"] is None]
    rng = np.random.default_rng(2)
    for form in FORMS:
        out = []
        for i in range(len(items)):
            x = fit(items[:i] + items[i + 1:], form, rng, 3)
            q, y = items[i]
            out.append((q["position"], y, int(np.argmax(chances(q, x, form))) + 1, loss(q, y, x, form)))
        x = fit(items, form, rng, 8)
        v = [float(f"{z:.3g}") for z in [*np.exp(x[:4]), *x[4:]]]
        print(json.dumps({"form": form, "parameters": dict(zip(FORMS[form], v)),
                          "one_out_loss": round(float(np.mean([o[3] for o in out])), 3),
                          "one_out_worst": round(float(max(o[3] for o in out)), 2),
                          "hits": [sum(y == c for _, y, c, _ in out if y), sum(1 for o in out if o[1])],
                          "missed": [o[:3] for o in out if o[1] and o[1] != o[2]]}), flush=True)


if __name__ == "__main__":
    main()
