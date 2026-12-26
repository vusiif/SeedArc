# SPDX-License-Identifier: GPL-3.0-or-later
"""Which points of the axes to pack the sample at, so that they do not look equal when they are not.

    python -X utf8 sample_points.py <raw-in1.jsonl> <raw-us2.jsonl>

Re-reads the measurements of AXIS-001. Every point takes its size from one of the packed samples
times a factor (the median over the trees of India; there without the tree itself). As in the
window, no point is shown larger than a faster one. "gain": how much smaller medium is than faster.
"""
import json
import statistics
import sys

import start_by_files as base

POINTS = ["fastest", "zstd-6", "zstd-9", "zstd-12", "faster", "lzma2-5", "lzma2-7", "medium", "lzma2-9e-128"]
USUAL = [1.3218, 1.2373, 1.1763, 1.1489, 1.1306, 1.0363, 1.0168, 1.0, .9818]  # sizes on the axis
WAYS = {  # the sample each point is taken from
    "now: fastest, lzma2-5": ["fastest"] * 5 + ["lzma2-5"] * 4,
    "now, disagreement: 4 % smaller": ["fastest"] * 5 + ["lzma2-5"] * 4,
    "fastest, lzma2-5, medium": ["fastest"] * 5 + ["lzma2-5"] * 2 + ["medium"] * 2,
    "fastest, medium": ["fastest"] * 5 + ["medium"] * 4,
    "fastest": ["fastest"] * 9,
    "zstd-6": ["zstd-6"] * 9,
    "zstd-9": ["zstd-9"] * 9,
    "zstd-12": ["zstd-12"] * 9,
    "fastest, faster, medium": ["fastest"] * 4 + ["faster"] + ["medium"] * 4,
}


def main():
    runs = {"india": base.load(sys.argv[1]), "us": base.load(sys.argv[2])}
    india = runs["india"]
    for way, source in WAYS.items():
        def part(run, t, i):
            tree, sample = run[0][t], run[2][t, source[i]][0]
            plain = tree["plain_bytes"]
            return plain * sample / tree["sample_bytes"], sample < .97 * tree["sample_bytes"]
        for place, run in runs.items():
            false_equal, gain_off, within, cases, seconds, worst = [], [], 0, 0, [], []
            for t, tree in run[0].items():
                if tree["plain_bytes"] < .1 * tree["bytes"]:
                    continue
                packed = tree["bytes"] - tree["plain_bytes"]
                known = [k for k in india[0] if k != t and india[0][k]["plain_bytes"] > .1 * india[0][k]["bytes"]]
                shown, factors = [], []
                for i, p in enumerate(POINTS):
                    factor = statistics.median(
                        (india[1][k, p][0] - india[0][k]["bytes"] + india[0][k]["plain_bytes"]) / part(india, k, i)[0]
                        for k in known)
                    factors.append(factor)
                    size, compresses = part(run, t, i)
                    size = packed + (min(size * factor, tree["plain_bytes"]) if compresses else tree["plain_bytes"])
                    shown.append(min(size, shown[-1]) if shown else size)
                if way.startswith("now, disagreement") and shown[7] >= shown[4]:
                    # The samples disagree: go on from faster by a fixed little, as the window does.
                    least = part(run, t, 7)[0] * factors[7] > part(run, t, 4)[0] * factors[4]
                    if least and part(run, t, 4)[1]:
                        plain = shown[4] - packed
                        step = [USUAL[4] - x for x in USUAL]
                        for i in range(5, 9):
                            shown[i] = packed + plain * (1 - .04 * step[i] / step[7])
                real = [run[1][t, p][0] for p in POINTS]
                gain, true = 1 - shown[7] / shown[4], 1 - real[7] / real[4]
                if gain < .005 <= true:
                    false_equal.append(t)
                gain_off.append(abs(gain - true))
                worst.append((round(100 * abs(gain - true), 1), t))
                within += sum(abs(a / b - 1) <= .15 for a, b in zip(shown, real))
                cases += len(POINTS)
                seconds.append(sum(run[2][t, p][1] for p in dict.fromkeys(source)))
            print(json.dumps({"way": way, "place": place, "trees": len(gain_off), "false_equal": false_equal,
                              "gain_off_mean": round(100 * statistics.fmean(gain_off), 2), "gain_off_worst": max(worst),
                              "within_15": f"{within}/{cases}", "wait_median_s": round(statistics.median(seconds), 1),
                              "wait_max_s": round(max(seconds), 1)}))


if __name__ == "__main__":
    main()
