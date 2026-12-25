# SPDX-License-Identifier: GPL-3.0-or-later
"""A rule seen in the answers, so an idea and no verdict: the smallest archive among those whose
packing time is within a limit for that folder size; if none is, the fastest.

    python -X utf8 preference_limit.py <questions.json> <answers.txt>

The limit of a folder size is learnt from its other questions (one left out): the middle, in
logarithms, of the widest range with the most hits. Answers "about the same" are left out.
"""
import collections
import json
import math
import sys


def choose(options, limit):
    fit = [i for i, o in enumerate(options) if o[1] <= limit]
    return min(fit, key=lambda i: options[i][0]) if fit else min(
        range(len(options)), key=lambda i: options[i][1])


def learn(items):
    cuts = sorted({o[1] for q, _ in items for o in q["options"]})
    ranges = [(cuts[0] / 2, cuts[0]), *zip(cuts, cuts[1:]), (cuts[-1], cuts[-1] * 2)]
    hits = [sum(choose(q["options"], low) == y - 1 for q, y in items) for low, _ in ranges]
    best, i = [], 0
    while i < len(ranges):  # join neighbours with the most hits
        j = i
        while hits[i] == max(hits) and j + 1 < len(ranges) and hits[j + 1] == hits[i]:
            j += 1
        if hits[i] == max(hits):
            best.append((ranges[i][0], ranges[j][1]))
        i = j + 1
    low, high = max(best, key=lambda r: math.log(r[1] / r[0]))
    return low, high, max(hits)


def main():
    questions = json.load(open(sys.argv[1], encoding="utf-8"))
    answers = [int(c) for c in open(sys.argv[2], encoding="utf-8").read().strip()]
    groups = collections.defaultdict(list)
    for q, y in zip(questions, answers):
        if q["same_as"] is None and y:
            groups[q["scale"]].append((q, y))
    total = 0
    for scale, items in groups.items():
        missed = []
        for i, (q, y) in enumerate(items):
            low, high, _ = learn(items[:i] + items[i + 1:])
            if choose(q["options"], math.sqrt(low * high)) != y - 1:
                missed.append(q["position"])
        low, high, hits = learn(items)
        total += len(items) - len(missed)
        print(json.dumps({"scale": scale, "limit_s": [low, high], "hits": [hits, len(items)],
                          "one_out_hits": [len(items) - len(missed), len(items)], "missed": missed}))
    print(json.dumps({"one_out_hits": [total, sum(map(len, groups.values()))]}))


if __name__ == "__main__":
    main()
