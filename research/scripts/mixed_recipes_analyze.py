# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline combination, Pareto frontier, Oracle headroom, and LOOCV fixed-rule analyzer for V2-F2
(research/ideas/mixed-recipes-r0.md).

Reads `schema = 1` JSONL rows and reports:
  1. Both timing metrics: wall-clock (`encode_s`) AND CPU time (`encode_cpu_s`)
  2. Both size accountings: raw sum of per-class archives (`raw_sum`) AND adjusted for
     `(k - 1)` extra container headers/indexes (`adjusted_index`)
  3. Both candidate pools: `without_ppmd` and `with_ppmd`, PLUS standalone single-method PPMd7
     check on `all`
  4. Class-splitting penalty (same single recipe run per-class summed vs whole-tree `all`)
  5. Exact Oracle headroom vs pre-registered stop rule (>= 2% smaller at <= time OR >= 20% faster
     at <= size, on > 50% of trees)
  6. Leave-One-Tree-Out Cross-Validation (LOOCV) of fixed class->method rules (passing > 50% of
     trees AND worst tree not > 1% worse than best single recipe)
  7. Example `seed-score-r0` rankings across multiple weight presets (never picking a default)
  8. Optional Stage-3 `combos_spec.json` export for real sequential verification runs
"""
from __future__ import annotations

import argparse
import itertools
import json
import math
import statistics
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from mixed_recipes_common import (  # noqa: E402
    CLASS_ORDER,
    COMPRESSIBLE_CLASSES,
    PPMD_CANDIDATES,
    SCHEMA_VERSION,
)

PPMD_METHODS = frozenset(m[0] for m in PPMD_CANDIDATES)
SIZE_WIN_RATIO = 0.98   # >= 2% smaller at <= time
TIME_WIN_RATIO = 0.80   # >= 20% faster at <= size
WORST_REGRESSION_MAX = 1.01  # worst tree must not be > 1% worse than best single recipe


def agg_time(values: Sequence[float]) -> float:
    """Robust representative time: min for 1-2 reps (matches ops_task), median for >= 3 reps."""
    if not values:
        return 0.0
    if len(values) <= 2:
        return float(min(values))
    return float(statistics.median(values))


def pareto_frontier(points: Sequence[Tuple[float, int, Any]]) -> List[Tuple[float, int, Any]]:
    """Return non-dominated points minimizing (time, size), sorted by ascending time."""
    ordered = sorted(points, key=lambda x: (x[0], x[1]))
    front: List[Tuple[float, int, Any]] = []
    best_size = math.inf
    for t, s, meta in ordered:
        if s < best_size:
            front.append((t, s, meta))
            best_size = s
    return front


def evaluate_vs_single_frontier(
    single_front: Sequence[Tuple[float, int, Any]],
    mixed_front: Sequence[Tuple[float, int, Any]],
) -> Dict[str, Any]:
    """Check pre-registered stop rule against every point on the single-recipe Pareto frontier."""
    best_size_gain = 0.0
    best_size_detail: Optional[Dict[str, Any]] = None
    best_time_gain = 0.0
    best_time_detail: Optional[Dict[str, Any]] = None
    any_pass = False

    for ts, ss, smeta in single_front:
        for tm, sm, mmeta in mixed_front:
            if tm <= ts and ss > 0:
                gain = (ss - sm) / ss
                if gain > best_size_gain:
                    best_size_gain = gain
                    best_size_detail = {
                        "single_method": smeta,
                        "single_time": round(ts, 4),
                        "single_bytes": ss,
                        "mixed_meta": mmeta,
                        "mixed_time": round(tm, 4),
                        "mixed_bytes": sm,
                        "size_gain_pct": round(gain * 100.0, 3),
                    }
                if sm <= ss * SIZE_WIN_RATIO:
                    any_pass = True
            if sm <= ss and ts > 0:
                tgain = (ts - tm) / ts
                if tgain > best_time_gain:
                    best_time_gain = tgain
                    best_time_detail = {
                        "single_method": smeta,
                        "single_time": round(ts, 4),
                        "single_bytes": ss,
                        "mixed_meta": mmeta,
                        "mixed_time": round(tm, 4),
                        "mixed_bytes": sm,
                        "time_gain_pct": round(tgain * 100.0, 3),
                    }
                if tm <= ts * TIME_WIN_RATIO:
                    any_pass = True

    return {
        "passes": any_pass,
        "best_size_gain_pct": round(best_size_gain * 100.0, 3),
        "best_time_gain_pct": round(best_time_gain * 100.0, 3),
        "best_size_detail": best_size_detail,
        "best_time_detail": best_time_detail,
    }


def log_score(size: int, enc_t: float, dec_t: float, a: float, b: float) -> float:
    """seed-score-r0 formula: ln(size) + a*ln(encode_time) + b*ln(decode_time)."""
    return (
        math.log(max(size, 1))
        + a * math.log(max(enc_t, 1e-6))
        + b * math.log(max(dec_t, 1e-6))
    )


def analyze_dataset(
    rows: Sequence[Dict[str, Any]],
    *,
    time_axis: str,
    size_mode: str,
    include_ppmd: bool,
) -> Dict[str, Any]:
    """Analyze all trees for one (time_axis, size_mode, include_ppmd) slice."""
    enc_key = "encode_s" if time_axis == "wall" else "encode_cpu_s"
    dec_key = "decode_s" if time_axis == "wall" else "decode_cpu_s"

    by_tree: Dict[str, Dict[str, Dict[str, Dict[str, Any]]]] = {}
    for r in rows:
        if r.get("schema") != SCHEMA_VERSION or not r.get("ok"):
            continue
        cls = r["class"]
        if cls == "mixed_real":
            continue
        by_tree.setdefault(r["tree"], {}).setdefault(cls, {})[r["method"]] = r

    trees = sorted(by_tree.keys())
    per_tree_out: Dict[str, Any] = {}
    oracle_pass_count = 0
    single_ppmd_wins: List[str] = []

    # Collect per-tree exact combinations and single baselines for LOOCV.
    tree_class_maps: Dict[str, Dict[str, Dict[str, Dict[str, Any]]]] = {}
    tree_single_fronts: Dict[str, List[Tuple[float, int, Any]]] = {}
    tree_single_rows: Dict[str, List[Dict[str, Any]]] = {}

    for tree in trees:
        classes = by_tree[tree]
        all_rows_map = classes.get("all", {})

        # Whole-tree baseline (non-PPMd Zstd/LZMA2/tiers, and optionally PPMd standalone check).
        non_ppmd_all = [r for m, r in all_rows_map.items() if m not in PPMD_METHODS]
        ppmd_all = [r for m, r in all_rows_map.items() if m in PPMD_METHODS]
        single_pool = list(non_ppmd_all) + (list(ppmd_all) if include_ppmd else [])
        tree_single_rows[tree] = single_pool

        non_ppmd_front = pareto_frontier([
            (agg_time(r[enc_key]), int(r["archive_bytes"]), r["method"]) for r in non_ppmd_all
        ])
        single_front = pareto_frontier([
            (agg_time(r[enc_key]), int(r["archive_bytes"]), r["method"]) for r in single_pool
        ])
        tree_single_fronts[tree] = single_front

        # Check if standalone PPMd on `all` beats non-PPMd single frontier by the same threshold.
        standalone_ppmd_eval = None
        if include_ppmd and ppmd_all and non_ppmd_front:
            ppmd_front = pareto_frontier([
                (agg_time(r[enc_key]), int(r["archive_bytes"]), r["method"]) for r in ppmd_all
            ])
            standalone_ppmd_eval = evaluate_vs_single_frontier(non_ppmd_front, ppmd_front)
            if standalone_ppmd_eval["passes"]:
                single_ppmd_wins.append(tree)

        # Build available options per present class.
        present_classes = [c for c in CLASS_ORDER if c in classes and classes[c]]
        active_comp_classes = [c for c in COMPRESSIBLE_CLASSES if c in classes and classes[c]]
        comp_row = next(iter(classes["compressed"].values())) if "compressed" in classes and classes["compressed"] else None

        # Reference whole-tree index bytes (for adjusted_index mode: subtract extra per-class indexes).
        ref_all_idx = 0
        if non_ppmd_all:
            ref_all_idx = min(int(r["index_bytes"]) for r in non_ppmd_all if r.get("index_bytes") is not None)

        option_lists: List[List[Tuple[str, str, Dict[str, Any]]]] = []
        filtered_class_map: Dict[str, Dict[str, Dict[str, Any]]] = {}
        for cls in active_comp_classes:
            opts: List[Tuple[str, str, Dict[str, Any]]] = []
            filtered_class_map[cls] = {}
            for m, r in sorted(classes[cls].items()):
                if not include_ppmd and m in PPMD_METHODS:
                    continue
                opts.append((cls, m, r))
                filtered_class_map[cls][m] = r
            if opts:
                option_lists.append(opts)
        tree_class_maps[tree] = filtered_class_map

        # Exact enumeration of all combinations for this tree.
        combo_points: List[Tuple[float, int, Any]] = []
        base_t = agg_time(comp_row[enc_key]) if comp_row else 0.0
        base_dec_t = agg_time(comp_row[dec_key]) if comp_row else 0.0
        base_s = int(comp_row["archive_bytes"]) if comp_row else 0
        base_idx = int(comp_row["index_bytes"]) if comp_row else 0

        if option_lists:
            for choice in itertools.product(*option_lists):
                t_sum = base_t
                dec_sum = base_dec_t
                s_sum = base_s
                idx_sum = base_idx
                assign: Dict[str, str] = {}
                for cls, m, r in choice:
                    t_sum += agg_time(r[enc_key])
                    dec_sum += agg_time(r[dec_key])
                    s_sum += int(r["archive_bytes"])
                    idx_sum += int(r["index_bytes"])
                    assign[cls] = m
                if size_mode == "adjusted_index" and len(present_classes) > 1:
                    # Replace sum of per-class indexes with single-archive reference index.
                    s_adj = max(1, s_sum - max(0, idx_sum - ref_all_idx))
                else:
                    s_adj = s_sum
                combo_points.append((t_sum, s_adj, {"assignment": assign, "decode_t": round(dec_sum, 4)}))
        elif comp_row is not None:
            combo_points.append((base_t, base_s, {"assignment": {}, "decode_t": round(base_dec_t, 4)}))

        mixed_front = pareto_frontier(combo_points)
        oracle_eval = evaluate_vs_single_frontier(single_front, mixed_front)
        # Also evaluate vs non-PPMd single frontier when include_ppmd=True so we see total gain.
        oracle_vs_non_ppmd = (
            evaluate_vs_single_frontier(non_ppmd_front, mixed_front) if include_ppmd else oracle_eval
        )
        if oracle_vs_non_ppmd["passes"]:
            oracle_pass_count += 1

        # Class-splitting penalty: compare identical recipe applied per-class vs whole-tree `all`.
        split_penalties: Dict[str, Dict[str, Any]] = {}
        for m, all_r in sorted(all_rows_map.items()):
            if m in PPMD_METHODS and not include_ppmd:
                continue
            if not all(m in classes.get(c, {}) for c in active_comp_classes):
                continue
            s_sum = base_s + sum(int(classes[c][m]["archive_bytes"]) for c in active_comp_classes)
            idx_sum = base_idx + sum(int(classes[c][m]["index_bytes"]) for c in active_comp_classes)
            all_s = int(all_r["archive_bytes"])
            all_idx = int(all_r["index_bytes"])
            s_adj = s_sum - max(0, idx_sum - all_idx)
            split_penalties[m] = {
                "all_bytes": all_s,
                "split_raw_bytes": s_sum,
                "split_raw_delta_pct": round((s_sum - all_s) / max(all_s, 1) * 100.0, 3),
                "split_adj_bytes": s_adj,
                "split_adj_delta_pct": round((s_adj - all_s) / max(all_s, 1) * 100.0, 3),
            }

        per_tree_out[tree] = {
            "present_classes": present_classes,
            "single_frontier_count": len(single_front),
            "mixed_frontier_count": len(mixed_front),
            "oracle_vs_non_ppmd": oracle_vs_non_ppmd,
            "oracle_vs_all_single": oracle_eval,
            "standalone_ppmd_vs_non_ppmd": standalone_ppmd_eval,
            "split_penalties": split_penalties,
            "mixed_frontier": [
                {"time": round(t, 4), "bytes": s, "decode_t": m["decode_t"], "assignment": m["assignment"]}
                for t, s, m in mixed_front
            ],
        }

    # LOOCV fixed-rule evaluation across candidate weight presets (operating points).
    # For each weight preset (a, b), a fixed rule maps each compressible class to a single method.
    # On N - 1 training trees we pick the fixed rule with lowest mean (score_rule - score_best_single),
    # then test it strictly on the held-out tree against the pre-registered criteria.
    loocv_presets = [
        ("size_focused", 0.02, 0.0),
        ("balanced", 0.10, 0.02),
        ("speed_focused", 0.25, 0.05),
    ]
    loocv_results: Dict[str, Any] = {}
    if len(trees) >= 2:
        # Build common candidate method list per class (methods available across all trees having that class).
        common_methods: Dict[str, List[str]] = {}
        for cls in COMPRESSIBLE_CLASSES:
            sets = [set(tree_class_maps[t][cls].keys()) for t in trees if cls in tree_class_maps[t]]
            if sets:
                common_methods[cls] = sorted(set.intersection(*sets))
            else:
                common_methods[cls] = []

        active_global_classes = [c for c in COMPRESSIBLE_CLASSES if common_methods[c]]
        all_rules = list(itertools.product(*(common_methods[c] for c in active_global_classes)))

        def eval_rule_on_tree(tree: str, rule_map: Dict[str, str]) -> Tuple[float, int, float]:
            classes = by_tree[tree]
            comp_row = next(iter(classes["compressed"].values())) if "compressed" in classes and classes["compressed"] else None
            t_sum = agg_time(comp_row[enc_key]) if comp_row else 0.0
            d_sum = agg_time(comp_row[dec_key]) if comp_row else 0.0
            s_sum = int(comp_row["archive_bytes"]) if comp_row else 0
            idx_sum = int(comp_row["index_bytes"]) if comp_row else 0
            present = [c for c in CLASS_ORDER if c in classes and classes[c]]
            for cls, m in rule_map.items():
                if cls in classes and m in classes[cls]:
                    r = classes[cls][m]
                    t_sum += agg_time(r[enc_key])
                    d_sum += agg_time(r[dec_key])
                    s_sum += int(r["archive_bytes"])
                    idx_sum += int(r["index_bytes"])
            if size_mode == "adjusted_index" and len(present) > 1:
                non_ppmd_all = [r for m, r in classes.get("all", {}).items() if m not in PPMD_METHODS]
                ref_idx = min(int(r["index_bytes"]) for r in non_ppmd_all) if non_ppmd_all else 0
                s_sum = max(1, s_sum - max(0, idx_sum - ref_idx))
            return t_sum, s_sum, d_sum

        for pname, a, b in loocv_presets:
            heldout_passes = 0
            worst_size_ratio = 0.0
            folds: List[Dict[str, Any]] = []
            for hold in trees:
                train_trees = [t for t in trees if t != hold]
                best_rule_map: Optional[Dict[str, str]] = None
                best_train_obj = math.inf

                # Precompute best single score on each train tree.
                train_best_single: Dict[str, float] = {}
                for t in train_trees:
                    train_best_single[t] = min(
                        log_score(int(r["archive_bytes"]), agg_time(r[enc_key]), agg_time(r[dec_key]), a, b)
                        for r in tree_single_rows[t]
                    )

                for rule_tuple in all_rules:
                    rmap = dict(zip(active_global_classes, rule_tuple))
                    deltas = []
                    for t in train_trees:
                        rt, rs, rd = eval_rule_on_tree(t, rmap)
                        deltas.append(log_score(rs, rt, rd, a, b) - train_best_single[t])
                    obj = sum(deltas) / len(deltas)
                    if obj < best_train_obj:
                        best_train_obj = obj
                        best_rule_map = rmap

                assert best_rule_map is not None
                ht, hs, hd = eval_rule_on_tree(hold, best_rule_map)
                ev = evaluate_vs_single_frontier(
                    tree_single_fronts[hold], [(ht, hs, {"assignment": best_rule_map})]
                )
                # Worst regression ratio relative to best single recipe at <= time (or overall smallest).
                non_ppmd_all = [r for r in tree_single_rows[hold] if r["method"] not in PPMD_METHODS]
                comparable = [int(r["archive_bytes"]) for r in non_ppmd_all if agg_time(r[enc_key]) <= ht]
                ref_single_s = min(comparable) if comparable else min(int(r["archive_bytes"]) for r in non_ppmd_all)
                size_ratio = hs / max(ref_single_s, 1)
                worst_size_ratio = max(worst_size_ratio, size_ratio)
                if ev["passes"]:
                    heldout_passes += 1
                folds.append({
                    "held_out_tree": hold,
                    "selected_rule": best_rule_map,
                    "held_out_time": round(ht, 4),
                    "held_out_bytes": hs,
                    "held_out_decode_time": round(hd, 4),
                    "passes": ev["passes"],
                    "size_ratio_vs_single": round(size_ratio, 4),
                })

            loocv_results[pname] = {
                "weights": {"a_encode": a, "b_decode": b},
                "passes": heldout_passes,
                "total_trees": len(trees),
                "pass_fraction": round(heldout_passes / len(trees), 4),
                "worst_size_ratio": round(worst_size_ratio, 4),
                "meets_fixed_rule_bar": (heldout_passes > len(trees) / 2.0) and (worst_size_ratio <= WORST_REGRESSION_MAX),
                "folds": folds,
            }

    return {
        "time_axis": time_axis,
        "size_mode": size_mode,
        "include_ppmd": include_ppmd,
        "total_trees": len(trees),
        "oracle_pass_count": oracle_pass_count,
        "oracle_meets_majority": oracle_pass_count > (len(trees) / 2.0),
        "standalone_ppmd_wins_trees": single_ppmd_wins,
        "per_tree": per_tree_out,
        "loocv": loocv_results,
    }


def build_stage3_combos_spec(rows: Sequence[Dict[str, Any]], analysis_with_ppmd: Dict[str, Any]) -> Dict[str, Any]:
    """Export top mixed combinations and best single recipes per tree for Step 3 real runs."""
    by_tree: Dict[str, Dict[str, Dict[str, Dict[str, Any]]]] = {}
    for r in rows:
        if r.get("schema") == SCHEMA_VERSION and r.get("ok") and r["class"] != "mixed_real":
            by_tree.setdefault(r["tree"], {}).setdefault(r["class"], {})[r["method"]] = r

    runs: List[Dict[str, Any]] = []
    for tree, info in sorted(analysis_with_ppmd["per_tree"].items()):
        seen_single = set()
        est_idx_by_class: Dict[str, int] = {}
        for cls in CLASS_ORDER:
            if cls in by_tree.get(tree, {}):
                ref = by_tree[tree][cls].get("solid/zstd-3/g1-r0/frame-32MiB/dedup/x86")
                if ref:
                    est_idx_by_class[cls] = int(ref["index_bytes"])

        ev = info["oracle_vs_non_ppmd"]
        for tag, key in (("best_size_win", "best_size_detail"), ("best_time_win", "best_time_detail")):
            det = ev.get(key)
            if not det:
                continue
            sm = det["single_method"]
            if sm not in seen_single:
                seen_single.add(sm)
                runs.append({"tree": tree, "kind": "single", "label": f"single_{tag}", "method": sm})
            runs.append({
                "tree": tree,
                "kind": "mixed",
                "label": f"mixed_{tag}",
                "assignment": det["mixed_meta"]["assignment"],
                "est_index_bytes_by_class": est_idx_by_class,
                "offline_est_time": det["mixed_time"],
                "offline_est_bytes": det["mixed_bytes"],
            })
    return {"runs": runs}


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze V2-F2 schema=1 JSONL measurements")
    ap.add_argument("jsonl", nargs="+", type=Path, help="One or more schema=1 JSONL files")
    ap.add_argument("--json-out", type=Path, help="Write full structured summary JSON here")
    ap.add_argument("--combos-out", type=Path, help="Export Stage-3 combos_spec.json here")
    args = ap.parse_args()

    rows: List[Dict[str, Any]] = []
    for p in args.jsonl:
        for line in p.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                rows.append(json.loads(line))

    if not rows:
        print("No rows found.", file=sys.stderr)
        return 1

    bad = [r for r in rows if not r.get("ok")]
    slices: Dict[str, Any] = {}
    for time_axis in ("wall", "cpu"):
        for size_mode in ("raw_sum", "adjusted_index"):
            for include_ppmd in (False, True):
                key = f"{time_axis}__{size_mode}__{'with_ppmd' if include_ppmd else 'no_ppmd'}"
                slices[key] = analyze_dataset(
                    rows, time_axis=time_axis, size_mode=size_mode, include_ppmd=include_ppmd
                )

    # Check wall vs cpu agreement (User decision #5).
    wall_no = slices["wall__raw_sum__no_ppmd"]["oracle_meets_majority"]
    cpu_no = slices["cpu__raw_sum__no_ppmd"]["oracle_meets_majority"]
    wall_pp = slices["wall__raw_sum__with_ppmd"]["oracle_meets_majority"]
    cpu_pp = slices["cpu__raw_sum__with_ppmd"]["oracle_meets_majority"]

    summary = {
        "rows_total": len(rows),
        "rows_failed": len(bad),
        "wall_vs_cpu_disagree_no_ppmd": wall_no != cpu_no,
        "wall_vs_cpu_disagree_with_ppmd": wall_pp != cpu_pp,
        "slices": slices,
    }

    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(summary, indent=2, sort_keys=True), encoding="utf-8")

    if args.combos_out:
        spec = build_stage3_combos_spec(rows, slices["wall__raw_sum__with_ppmd"])
        args.combos_out.parent.mkdir(parents=True, exist_ok=True)
        args.combos_out.write_text(json.dumps(spec, indent=2, sort_keys=True), encoding="utf-8")

    print(f"Loaded {len(rows)} rows ({len(bad)} failed).")
    for k, sl in slices.items():
        loocv_ok = any(v["meets_fixed_rule_bar"] for v in sl["loocv"].values())
        print(
            f"  {k:36s}  oracle={sl['oracle_pass_count']}/{sl['total_trees']} "
            f"(majority={sl['oracle_meets_majority']})  loocv_pass={loocv_ok}  "
            f"standalone_ppmd_wins={len(sl['standalone_ppmd_wins_trees'])}"
        )
    if summary["wall_vs_cpu_disagree_no_ppmd"] or summary["wall_vs_cpu_disagree_with_ppmd"]:
        print("NOTE: Wall-clock and CPU-time majority conclusions DISAGREE; flag for user decision.")
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
