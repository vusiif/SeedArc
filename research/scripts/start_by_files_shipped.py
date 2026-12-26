# SPDX-License-Identifier: GPL-3.0-or-later
"""The rule for where the axes start, with the constants of gui/src/level_habit.cpp.

    python -X utf8 start_by_files_shipped.py <raw-in1.jsonl> <raw-us2.jsonl>

Re-reads the measurements of AXIS-001 like start_by_files.py and counts the same way. The constants
come from India, so only the US rows are a check; 1 % is where nothing has been learned.
"""
import json
import math
import sys

import start_by_files as base

PLAIN_AT_MEDIUM = .1496
AGAINST_MEDIUM = dict(zip(base.POINTS, (1.2844, 1.2216, 1.1871, 1.1533, 1.0385, 1.0134, 1.0)))


def first(size, habit):
    return next(i for i, p in enumerate(base.POINTS) if size[p] <= (1 + habit) * size["medium"] + 1e-9)


def main():
    for place, path in zip(("india", "us"), sys.argv[1:]):
        trees, full, _ = base.load(path)
        for habit in (.01, *base.HABITS):
            ok = broken = 0
            larger, faster = [], []
            for t, tree in trees.items():
                packed = 1 - tree["plain_bytes"] / tree["bytes"]
                i = first({p: packed + (1 - packed) * PLAIN_AT_MEDIUM * AGAINST_MEDIUM[p] for p in base.POINTS}, habit)
                true = {p: full[t, p][0] for p in base.POINTS}
                right = first(true, habit)
                more = true[base.POINTS[i]] / true["medium"] - 1
                seconds = full[t, base.POINTS[i]][1]
                ok += abs(i - right) <= 1 or (more <= habit + .01
                                              and seconds / full[t, base.POINTS[right]][1] <= 1.25)
                broken += more > habit + .05
                larger.append(more)
                faster.append(math.log(seconds / full[t, "medium"][1]))
            print(json.dumps({"place": place, "habit": habit, "cases": len(trees), "ok": ok, "broken": broken,
                              "most_larger": round(max(larger), 3), "over_1_percent": sum(m > .01 for m in larger),
                              "time": round(math.exp(sum(faster) / len(faster)), 2)}))


if __name__ == "__main__":
    main()