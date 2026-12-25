# SPDX-License-Identifier: GPL-3.0-or-later
"""Second set of choice questions: a limit on the wait against "the fastest". Needs numpy.

    python -X utf8 preference_questions_2.py <raw.jsonl> <first questions.json> <first template> <out>

16 everyday questions in which the smallest archive within LIMIT is neither the fastest nor what
the fitted P1 takes (P1 takes the fastest), then 8 for when size matters. Every question carries
the predictions, so the answers are only counted. Writes questions.json and page.html.
"""
import collections
import json
import math
import pathlib
import random
import sys

from preference_limit import choose
from preference_questions import SCALES, shown_size, shown_time

LIMIT = {"100 MB": 15, "1 GB": 30, "10 GB": 240, "60 GB": 8700}
P1 = 4.147723683653667, 8.412239757997773
rng = random.Random(20261226)


def p1(options):
    return min(range(len(options)), key=lambda i: math.log(options[i][0]) + sum(
        w * math.log(t) for w, t in zip(P1, options[i][1:])))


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
    seen = {tuple(sorted(map(tuple, q["options"]))) for q in json.load(open(sys.argv[2], encoding="utf-8"))}
    used = collections.Counter()

    def draw(scale, count, good):
        for _ in range(200000):
            tree = rng.choice(sorted(facts))
            recipes = rng.sample(sorted(facts[tree]), count)
            f = SCALES[scale] / total[tree]
            o = [(shown_size(s * f), shown_time(c * f), shown_time(d * f))
                 for s, c, d in (facts[tree][r] for r in recipes)]
            by_time = sorted(o, key=lambda x: x[1])
            if used[tree] > 1 or tuple(sorted(o)) in seen or any(
                    y[1] < 2 * x[1] or y[0] >= x[0] for x, y in zip(by_time, by_time[1:])):
                continue
            if good(o, by_time):
                used[tree] += 1
                seen.add(tuple(sorted(o)))
                return {"scale": scale, "input_bytes": int(SCALES[scale]), "tree": tree,
                        "recipes": recipes, "options": o, "limit": choose(o, LIMIT[scale]) + 1,
                        "p1": p1(o) + 1, "fastest": o.index(by_time[0]) + 1,
                        "smallest": o.index(by_time[-1]) + 1}
        raise SystemExit(f"no question for {scale}, {count}")

    def everyday(o, by_time):
        c = choose(o, LIMIT[scale])
        return (c != o.index(by_time[0]) and p1(o) == o.index(by_time[0])
                and o[c][0] < .95 * by_time[0][0] and (len(o) == 2 or c == o.index(by_time[1])))

    def small_gain(o, by_time):
        return .95 * by_time[0][0] < by_time[1][0] < .99 * by_time[0][0]

    def large_gain(o, by_time):
        return by_time[-1][0] < .9 * by_time[-2][0]
    first, second = [], []
    for scale in SCALES:
        first += [draw(scale, count, everyday) for count in (2, 2, 3, 3)]
    for scale in SCALES:
        second += [draw(scale, 2, small_gain), draw(scale, 3, large_gain)]
    rng.shuffle(first)
    rng.shuffle(second)
    chosen = [{"position": i + 1, "situation": "everyday" if i < 16 else "size", **q}
              for i, q in enumerate(first + second)]
    out = pathlib.Path(sys.argv[4])
    (out / "questions.json").write_text(json.dumps(chosen, ensure_ascii=False, indent=1) + "\n",
                                        encoding="utf-8", newline="\n")
    page = pathlib.Path(sys.argv[3]).read_text(encoding="utf-8")
    public = [{"n": q["input_bytes"], "o": q["options"], "s": q["situation"] == "size"} for q in chosen]
    for old, new in (
            ("/*QUESTIONS*/[]", json.dumps(public, separators=(",", ":"))),
            ("<title>打包偏好 40 题", "<title>打包偏好 24 题"), ("<h1>打包偏好 40 题", "<h1>打包偏好 24 题"),
            ('max="40"', 'max="24"'), ("seedarc-preference-1", "seedarc-preference-2"),
            ("偏好答案 v1", "偏好答案 v2"),
            ("<p>设想您平常把一个文件夹打包，自己留着：压缩时在旁边等它完，以后大概会解压一次。凭直觉选，没有对错。</p>",
             '<p id="case" style="color:var(--ink);border-left:4px solid var(--mark);padding-left:12px"></p>'),
            ('  $("ask").textContent=', '  $("case").textContent=Q[at].s?"第二段：这次您在乎体积，比如要长期存着、地方又紧。'
             '压缩时照样在旁边等。凭直觉选。":"第一段：平常打包，自己留着，压缩时在旁边等它完，以后大概会解压一次。凭直觉选，没有对错。";\n'
             '  $("ask").textContent=')):
        assert page.count(old) == 1, old
        page = page.replace(old, new)
    (out / "page.html").write_text(page, encoding="utf-8", newline="\n")
    for q in chosen:
        print(q["position"], q["scale"], q["situation"], "L%d P%d S%d" % (q["limit"], q["p1"], q["smallest"]), q["options"])


if __name__ == "__main__":
    main()
