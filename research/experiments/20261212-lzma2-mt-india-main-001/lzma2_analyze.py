# SPDX-License-Identifier: GPL-3.0-or-later
"""Applies the pre-registered rules of record.md to raw.jsonl.

usage: python lzma2_analyze.py RAW_JSONL OUT_JSON
"""
import json
import statistics
import sys
from collections import defaultdict

GIB = 1 << 30
WALL_MAX, BYTES_MAX, RSS_MAX = 0.70, 1.01, 4.5 * GIB
SDK_MAX, MT_MIN = 0.85, 1.5


def main(raw_path, out_path):
    rows = [json.loads(line) for line in open(raw_path, encoding="utf-8")]
    enc = defaultdict(list)
    dec = defaultdict(list)
    failures = []
    for r in rows:
        if r["kind"] not in ("encode", "decode"):
            continue
        if r["exit"] != 0 or not r["bench"].get("ok"):
            failures.append(r)
        if r["kind"] == "encode":
            enc[(r["tree"], r["tier"], r["block_mib"], r["threads"])].append(r)
        else:
            dec[(r["tree"], r["tier"], r["block_mib"], r["enc_threads"], r["impl"], r["threads"])].append(r)

    encode = {}
    for (tree, tier, block, threads), rs in sorted(enc.items()):
        shas = {r["file_sha256"] for r in rs}
        encode[f"{tree}/{tier}/{block}/{threads}"] = {
            "tree": tree, "tier": tier, "block_mib": block, "threads": threads, "reps": len(rs),
            "wall_s": statistics.median(r["bench"]["wall_s"] for r in rs),
            "process_wall_s": statistics.median(r["process_wall_s"] for r in rs),
            "cpu_s": statistics.median(r["user_s"] + r["sys_s"] for r in rs),
            "stream_bytes": rs[0]["bench"]["stream_bytes"],
            "same_bytes_every_rep": len(shas) == 1,
            "max_rss_bytes": max(r["maxrss_bytes"] for r in rs),
        }
    trees = sorted({v["tree"] for v in encode.values()})
    tiers = sorted({v["tier"] for v in encode.values()})
    configs = sorted({(v["block_mib"], v["threads"]) for v in encode.values() if v["block_mib"] != 0},
                     key=lambda c: (-c[0], c[1]))
    item1 = {}
    for tier in tiers:
        per_config = {}
        for block, threads in configs:
            checks = {}
            for tree in trees:
                base = encode[f"{tree}/{tier}/0/1"]
                got = encode[f"{tree}/{tier}/{block}/{threads}"]
                wall = got["wall_s"] / base["wall_s"]
                size = got["stream_bytes"] / base["stream_bytes"]
                checks[tree] = {
                    "wall_ratio": round(wall, 4), "bytes_ratio": round(size, 5),
                    "rss_gib": round(got["max_rss_bytes"] / GIB, 3),
                    "pass": wall <= WALL_MAX and size <= BYTES_MAX and got["max_rss_bytes"] <= RSS_MAX,
                }
            per_config[f"{block}/{threads}"] = {"trees": checks,
                                                 "pass": all(c["pass"] for c in checks.values())}
        passing = [k for k, v in per_config.items() if v["pass"]]
        proposal = min(passing, key=lambda k: sum(t["bytes_ratio"] for t in per_config[k]["trees"].values()),
                       default=None)
        item1[tier] = {"configs": per_config, "proposal": proposal}

    def dmed(tree, tier, block, et, impl, threads):
        rs = dec.get((tree, tier, block, et, impl, threads))
        return statistics.median(r["bench"]["wall_s"] for r in rs) if rs else None

    item2 = {}
    for tree in trees:
        for tier in tiers:
            lz = dmed(tree, tier, 0, 1, "liblzma", 1)
            sdk = dmed(tree, tier, 0, 1, "sdk", 1)
            item2[f"{tree}/{tier}"] = {"liblzma_s": lz, "sdk_s": sdk, "sdk_over_liblzma": round(sdk / lz, 4)}
    item2_pass = all(v["sdk_over_liblzma"] <= SDK_MAX for v in item2.values())

    mt = {}
    for (tree, tier, block, et, impl, threads), rs in sorted(dec.items()):
        if impl != "sdkmt":
            continue
        lz = dmed(tree, tier, block, et, "liblzma", 1)
        sdk = dmed(tree, tier, block, et, "sdk", 1)
        w = statistics.median(r["bench"]["wall_s"] for r in rs)
        mt[f"{tree}/{tier}/{block}/{et}/t{threads}"] = {
            "wall_s": w, "speedup_vs_liblzma": round(lz / w, 3) if lz else None,
            "speedup_vs_sdk": round(sdk / w, 3) if sdk else None,
        }

    out = {"failures": len(failures), "encode": encode, "item1": item1,
           "item2": {"streams": item2, "pass": item2_pass}, "sdkmt": mt,
           "rules": {"wall_max": WALL_MAX, "bytes_max": BYTES_MAX, "rss_max_gib": 4.5,
                     "sdk_max": SDK_MAX, "mt_min": MT_MIN}}
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1, sort_keys=True)
        f.write("\n")
    print(json.dumps({"failures": len(failures), "item1": {t: v["proposal"] for t, v in item1.items()},
                      "item2_pass": item2_pass}))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
