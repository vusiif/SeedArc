# SPDX-License-Identifier: GPL-3.0-or-later
"""Pre-registered evaluator for mixed-by-share-r0 (mixing two recipes by frame share for denser
two-axis slider points).

Evaluates Criteria 1 & 2 from research/ideas/mixed-by-share-r0.md independently of mixed-recipes-r0:
  Criterion 1 (Single recipes first):
    After adding measured single recipes (zstd-13, zstd-14 for Gap 1; lzma2-1, lzma2-3 for Gap 2),
    check whether every adjacent step along the Pareto-sorted single-recipe curve inside each gap
    already satisfies:
      - time_ratio <= 1.50, AND
      - size_reduction <= 3.0% (size_prev - size_next) / size_prev <= 0.03.
    If both gaps are filled by single recipes alone, stop (just add axis points, no share mixing).

  Criterion 2 (No loss / non-dominated, restricted to trees with >= 8 frames):
    For each pair (zstd-9 + zstd-15, zstd-15 + lzma2-5) and p in {1/4, 1/2, 3/4}:
      - mixed_bytes <= 1.01 * linear_interp_bytes (within +1% of linear interpolation), AND
      - across all qualifying (>= 8 frames) (tree, pair, p) cases, >= 80% are NOT strictly
        dominated (both smaller AND faster in CPU time) by any measured single recipe on that tree.
    Trees with < 8 frames are reported separately and excluded from judgment.
"""
from __future__ import annotations

import argparse
import json
import statistics
from fractions import Fraction
from pathlib import Path
from typing import Any, Dict, List, Sequence, Tuple

from mixed_by_share_frames import simulate_share_mix

GAP_MAX_TIME_RATIO = 1.50
GAP_MAX_SIZE_DROP = 0.03
MAX_VS_LINEAR_RATIO = 1.01
MIN_NON_DOMINATED_SHARE = 0.80
MIN_JUDGED_FRAMES = 8

SHARES = (Fraction(1, 4), Fraction(1, 2), Fraction(3, 4))


def agg_metric(vals: Sequence[float]) -> float:
    if not vals:
        return 0.0
    return float(min(vals)) if len(vals) <= 2 else float(statistics.median(vals))


def evaluate_single_recipe_gaps(
    single_rows: Sequence[Dict[str, Any]],
    *,
    gap1_methods: Sequence[str],
    gap2_methods: Sequence[str],
    time_key: str = "encode_s",
) -> Dict[str, Any]:
    """Criterion 1: check mean time ratio and mean size drop across trees for each gap."""
    by_tree: Dict[str, Dict[str, Dict[str, Any]]] = {}
    for r in single_rows:
        if r.get("ok") and r.get("class") == "all":
            by_tree.setdefault(r["tree"], {})[r["method"]] = r

    trees = sorted(by_tree.keys())

    def check_gap(label: str, methods: Sequence[str]) -> Dict[str, Any]:
        # Compute geometric-mean relative time and mean relative size across trees common to all methods.
        present_methods = [m for m in methods if all(m in by_tree[t] for t in trees)]
        if len(present_methods) < 2 or not trees:
            return {"gap": label, "filled": False, "reason": "insufficient_methods", "steps": []}

        # Order methods by average time across trees, then keep Pareto-improving progression.
        stats = []
        ref_m = present_methods[0]
        for m in present_methods:
            t_ratios = [agg_metric(by_tree[t][m][time_key]) / max(agg_metric(by_tree[t][ref_m][time_key]), 1e-9) for t in trees]
            s_ratios = [int(by_tree[t][m]["archive_bytes"]) / max(int(by_tree[t][ref_m]["archive_bytes"]), 1) for t in trees]
            stats.append((statistics.mean(t_ratios), statistics.mean(s_ratios), m))
        stats.sort(key=lambda x: x[0])

        # Filter to non-dominated points (strictly smaller mean size as mean time rises).
        chain: List[Tuple[float, float, str]] = []
        best_s = float("inf")
        for tr, sr, m in stats:
            if sr < best_s:
                chain.append((tr, sr, m))
                best_s = sr

        steps = []
        all_ok = len(chain) >= 2
        for (t0, s0, m0), (t1, s1, m1) in zip(chain, chain[1:]):
            # Per-tree step ratios averaged across trees (matches AXIS-001 table definition).
            per_t_tr = [agg_metric(by_tree[t][m1][time_key]) / max(agg_metric(by_tree[t][m0][time_key]), 1e-9) for t in trees]
            per_t_sd = [(int(by_tree[t][m0]["archive_bytes"]) - int(by_tree[t][m1]["archive_bytes"])) / max(int(by_tree[t][m0]["archive_bytes"]), 1) for t in trees]
            mean_tr = statistics.mean(per_t_tr)
            mean_sd = statistics.mean(per_t_sd)
            step_ok = (mean_tr <= GAP_MAX_TIME_RATIO) and (mean_sd <= GAP_MAX_SIZE_DROP)
            if not step_ok:
                all_ok = False
            steps.append({
                "from": m0,
                "to": m1,
                "mean_time_ratio": round(mean_tr, 4),
                "mean_size_drop_pct": round(mean_sd * 100.0, 3),
                "ok": step_ok,
            })
        return {"gap": label, "filled": all_ok, "chain": [c[2] for c in chain], "steps": steps}

    g1 = check_gap("gap1_zstd12_to_zstd15", gap1_methods)
    g2 = check_gap("gap2_zstd15_to_lzma2_5", gap2_methods)
    return {
        "criterion_1_single_sufficient": g1["filled"] and g2["filled"],
        "gap1": g1,
        "gap2": g2,
    }


def evaluate_share_mixing(
    frame_records: Dict[str, Dict[str, Dict[str, Any]]],
    single_rows: Sequence[Dict[str, Any]],
    *,
    pairs: Sequence[Tuple[str, str, str]],
) -> Dict[str, Any]:
    """Criterion 2: evaluate simulated share mixing on trees with >= 8 frames (and report < 8 separately)."""
    single_by_tree: Dict[str, List[Dict[str, Any]]] = {}
    for r in single_rows:
        if r.get("ok") and r.get("class") == "all":
            single_by_tree.setdefault(r["tree"], []).append(r)

    judged_cases: List[Dict[str, Any]] = []
    excluded_small_cases: List[Dict[str, Any]] = []

    for tree in sorted(frame_records.keys()):
        tree_singles = single_by_tree.get(tree, [])
        single_map = {r["method"]: r for r in tree_singles}
        for pair_label, m_a, m_b in pairs:
            if m_a not in frame_records[tree] or m_b not in frame_records[tree]:
                continue
            if m_a not in single_map or m_b not in single_map:
                continue
            info_a = frame_records[tree][m_a]
            info_b = frame_records[tree][m_b]
            cpu_a = agg_metric(single_map[m_a]["encode_cpu_s"])
            cpu_b = agg_metric(single_map[m_b]["encode_cpu_s"])

            sims = simulate_share_mix(info_a, info_b, cpu_time_a=cpu_a, cpu_time_b=cpu_b, shares=SHARES)
            for sim in sims:
                dominated_by = []
                for sr in tree_singles:
                    s_bytes = int(sr["archive_bytes"])
                    s_cpu = agg_metric(sr["encode_cpu_s"])
                    if s_bytes <= sim["archive_bytes"] and s_cpu <= sim["est_cpu_s"] and (
                        s_bytes < sim["archive_bytes"] or s_cpu < sim["est_cpu_s"]
                    ):
                        dominated_by.append(sr["method"])
                within_linear = sim["archive_bytes"] <= sim["linear_interp_bytes"] * MAX_VS_LINEAR_RATIO
                case = {
                    "tree": tree,
                    "pair": pair_label,
                    **sim,
                    "within_1pct_linear": within_linear,
                    "dominated": bool(dominated_by),
                    "dominated_by": dominated_by,
                }
                if sim["frame_count"] >= MIN_JUDGED_FRAMES:
                    judged_cases.append(case)
                else:
                    excluded_small_cases.append(case)

    n_judged = len(judged_cases)
    linear_all_ok = n_judged > 0 and all(c["within_1pct_linear"] for c in judged_cases)
    non_dom_count = sum(1 for c in judged_cases if not c["dominated"])
    non_dom_frac = (non_dom_count / n_judged) if n_judged else 0.0
    crit2_ok = linear_all_ok and (non_dom_frac >= MIN_NON_DOMINATED_SHARE)

    return {
        "criterion_2_no_loss_ok": crit2_ok,
        "judged_case_count": n_judged,
        "excluded_small_case_count": len(excluded_small_cases),
        "all_within_1pct_linear": linear_all_ok,
        "max_vs_linear_pct": max((c["vs_linear_pct"] for c in judged_cases), default=None),
        "non_dominated_count": non_dom_count,
        "non_dominated_fraction": round(non_dom_frac, 4),
        "judged_cases": judged_cases,
        "excluded_small_cases": excluded_small_cases,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze mixed-by-share-r0 measurements")
    ap.add_argument("--single-jsonl", nargs="+", type=Path, required=True)
    ap.add_argument("--frames-json", type=Path, required=True)
    ap.add_argument("--store-suffix", action="store_true", help="Expect /store on recipes")
    ap.add_argument("--json-out", type=Path)
    args = ap.parse_args()

    sfx = "/store" if args.store_suffix else ""
    r = lambda body: f"solid/{body}/g1-r0/frame-32MiB/dedup/x86{sfx}"

    single_rows: List[Dict[str, Any]] = []
    for p in args.single_jsonl:
        for line in p.read_text(encoding="utf-8").splitlines():
            if line.strip():
                single_rows.append(json.loads(line))
    frame_records = json.loads(args.frames_json.read_text(encoding="utf-8"))

    c1 = evaluate_single_recipe_gaps(
        single_rows,
        gap1_methods=[r("zstd-12"), r("zstd-13"), r("zstd-14"), r("zstd-15")],
        gap2_methods=[
            r("zstd-15"),
            r("zstd-16"),
            r("zstd-17"),
            r("zstd-18"),
            r("lzma2-1-sdk"),
            r("lzma2-3-sdk"),
            r("lzma2-4-sdk"),
            r("lzma2-5-sdk"),
        ],
    )
    c2 = evaluate_share_mixing(
        frame_records,
        single_rows,
        pairs=[
            ("zstd9_zstd15", r("zstd-9"), r("zstd-15")),
            ("zstd15_lzma2_5", r("zstd-15"), r("lzma2-5-sdk")),
        ],
    )
    out = {
        "criterion_1": c1,
        "criterion_2": c2,
        "proceed_to_criterion_3_real_frame_probe": (not c1["criterion_1_single_sufficient"]) and c2["criterion_2_no_loss_ok"],
    }
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(out, indent=2, sort_keys=True), encoding="utf-8")
    print(
        f"Criterion 1 single_sufficient={c1['criterion_1_single_sufficient']} "
        f"(gap1={c1['gap1']['filled']}, gap2={c1['gap2']['filled']}) | "
        f"Criterion 2 ok={c2['criterion_2_no_loss_ok']} "
        f"(judged={c2['judged_case_count']}, non_dom={c2['non_dominated_fraction']*100:.1f}%) | "
        f"proceed_to_step3={out['proceed_to_criterion_3_real_frame_probe']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
