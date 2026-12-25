# SPDX-License-Identifier: GPL-3.0-or-later
"""Counts the answers to preference_questions_2.py against the predictions in the questions.

    python -X utf8 preference_count.py <questions.json> <answers.txt>
"""
import json
import sys

questions = json.load(open(sys.argv[1], encoding="utf-8"))
answers = [int(c) for c in open(sys.argv[2], encoding="utf-8").read().strip()]
assert len(questions) == len(answers) and all(y <= len(q["options"]) for q, y in zip(questions, answers))
for situation in ("everyday", "size"):
    mine = [(q, y) for q, y in zip(questions, answers) if q["situation"] == situation]
    print(json.dumps({"situation": situation, "questions": len(mine), "same": sum(y == 0 for _, y in mine),
                      **{k: sum(q[k] == y for q, y in mine) for k in ("limit", "fastest", "smallest")}}))
for q, y in zip(questions, answers):
    fast, took = q["options"][q["fastest"] - 1], q["options"][y - 1] if y else None
    names = [k for k in ("limit", "fastest", "smallest") if q[k] == y] if y else ["same"]
    print(json.dumps({"position": q["position"], "scale": q["scale"], "answer": y, "is": names,
                      "options": sorted(q["options"], key=lambda o: o[1]),
                      "saved_pct": round(100 * (1 - took[0] / fast[0]), 1) if y else None,
                      "extra_wait_s": took[1] - fast[1] if y else None}))
