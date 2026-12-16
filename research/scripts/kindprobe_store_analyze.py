# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-073 (kindprobe-store-r0 §5): Analyze raw.jsonl and e4-summary.json against pre-registered
thresholds (config.json) and emit summary.json + summary.md (no private file paths).
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import sys


FRAME_LIMIT_BY_TIER = {
    "fastest": 32 * 1024 * 1024,
    "faster": 32 * 1024 * 1024,
    "medium": 32 * 1024 * 1024,
    "smaller": 256 * 1024 * 1024,
    "smallest": 1 << 60,
}


def store_est_bytes(rec: dict, zero_rec: dict) -> int:
    desc = rec["describe"]
    zdesc = zero_rec["describe"]
    raw_bytes = int(desc["raw_bytes"])
    actual_trailer = int(desc["trailer_stored_bytes"])
    actual_frames = max(1, int(desc["frames"]))
    zero_fixed = int(zdesc["archive_bytes"]) - int(zdesc["trailer_stored_bytes"])
    return raw_bytes + zero_fixed + actual_trailer + (actual_frames - 1) * 32


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exp-dir", type=Path, required=True)
    ap.add_argument("--e4-summary", type=Path, required=True)
    args = ap.parse_args()

    cfg = json.loads((args.exp_dir / "config.json").read_text(encoding="utf-8"))
    e4 = json.loads(args.e4_summary.read_text(encoding="utf-8"))
    raw_rows = [
        json.loads(ln)
        for ln in (args.exp_dir / "raw.jsonl").read_text(encoding="utf-8").splitlines()
        if ln.strip()
    ]

    tiers: list[str] = cfg["tiers"]
    e1_thresh = float(cfg["thresholds"]["e1_byte_weighted_saving_lt_pct"])
    e2_thresh = float(cfg["thresholds"]["e2_whole_archive_increase_le_pct"])

    zeros: dict[tuple[str, str], dict] = {}
    e1_rows: dict[tuple[str, str], dict] = {}
    e2_rows: dict[tuple[str, str], dict] = {}
    failures: list[dict] = []

    for r in raw_rows:
        if r.get("compress_exit") != 0 or r.get("verify_exit") != 0:
            failures.append(r)
            continue
        if r["part"] == "e1_zero":
            zeros[(r["group"], r["tier"])] = r
        elif r["part"] in ("e1", "e1_special"):
            e1_rows[(r["group"], r["tier"])] = r
        elif r["part"] == "e2":
            e2_rows[(r["group"], r["tier"])] = r

    # --- E2 Analysis ---
    e2_table = []
    e2_pass_by_tier: dict[str, bool] = {t: True for t in tiers if t != "smallest"}
    for mix_name in ("mix_05", "mix_15", "mix_40"):
        for tier in tiers:
            base = e2_rows.get(("base", tier))
            mix = e2_rows.get((mix_name, tier))
            if not base or not mix:
                continue
            b_desc = base["describe"]
            m_desc = mix["describe"]
            b_arc = int(b_desc["archive_bytes"])
            m_arc = int(m_desc["archive_bytes"])
            c_bytes = int(mix["c_bytes"])
            trailer_delta = int(m_desc["trailer_stored_bytes"]) - int(b_desc["trailer_stored_bytes"])
            flim = FRAME_LIMIT_BY_TIER[tier]
            extra_frames = max(1, math.ceil(c_bytes / flim)) if c_bytes > 0 else 0
            sep_arc = b_arc + c_bytes + trailer_delta + extra_frames * 32
            delta_bytes = sep_arc - m_arc
            delta_pct = 100.0 * delta_bytes / m_arc
            b_wall = float(base["compress_wall_s"])
            m_wall = float(mix["compress_wall_s"])
            wall_saved_s = m_wall - b_wall
            wall_saved_pct = (100.0 * wall_saved_s / m_wall) if m_wall > 0 else 0.0
            passes = None if tier == "smallest" else (delta_pct <= e2_thresh)
            if passes is False:
                e2_pass_by_tier[tier] = False
            e2_table.append(
                {
                    "mix": mix_name,
                    "actual_c_ratio_pct": round(float(mix["actual_ratio"]) * 100.0, 2),
                    "tier": tier,
                    "c_bytes": c_bytes,
                    "mixed_archive_bytes": m_arc,
                    "separated_est_bytes": sep_arc,
                    "delta_bytes": delta_bytes,
                    "delta_pct": round(delta_pct, 4),
                    "passes_e2_threshold": passes,
                    "mixed_wall_s": m_wall,
                    "base_wall_s": b_wall,
                    "wall_saved_s": round(wall_saved_s, 3),
                    "wall_saved_pct": round(wall_saved_pct, 2),
                }
            )

    # --- E1 Analysis ---
    groups_seen: list[str] = []
    for (g, _) in e1_rows:
        if g not in groups_seen:
            groups_seen.append(g)

    e1_by_group = []
    counterexamples = []
    for g in groups_seen:
        sample_rec = next(e1_rows[(g, t)] for t in tiers if (g, t) in e1_rows)
        is_special = sample_rec["part"] == "e1_special"
        zkey_group = "_single_zero" if is_special else g
        per_tier = {}
        for tier in tiers:
            rec = e1_rows.get((g, tier))
            if not rec:
                continue
            zrec = zeros.get((zkey_group, tier))
            desc = rec["describe"]
            arc_b = int(desc["archive_bytes"])
            raw_b = int(desc["raw_bytes"])
            st_b = store_est_bytes(rec, zrec) if zrec else raw_b
            saving_bytes = st_b - arc_b
            saving_pct = (100.0 * saving_bytes / st_b) if st_b > 0 else 0.0
            e1_ok = None if tier == "smallest" else (saving_pct < e1_thresh)
            skip_ok = None if tier == "smallest" else (e1_ok and e2_pass_by_tier.get(tier, False))
            per_tier[tier] = {
                "raw_bytes": raw_b,
                "archive_bytes": arc_b,
                "store_est_bytes": st_b,
                "saving_bytes": saving_bytes,
                "saving_pct": round(saving_pct, 4),
                "grew_vs_store": arc_b > st_b,
                "alias_files": int(desc["alias_files"]),
                "frames": int(desc["frames"]),
                "compress_wall_s": float(rec["compress_wall_s"]),
                "verify_wall_s": float(rec["verify_wall_s"]),
                "passes_e1_threshold": e1_ok,
                "skip_verdict": skip_ok,
            }
            if (
                sample_rec["kind"].startswith("compressed")
                and tier != "smallest"
                and saving_pct >= 1.0
            ):
                counterexamples.append(
                    {
                        "group": g,
                        "format": sample_rec["format"],
                        "tier": tier,
                        "exploratory": bool(sample_rec.get("exploratory", False)),
                        "saving_pct": round(saving_pct, 4),
                        "raw_bytes": raw_b,
                    }
                )
        e1_by_group.append(
            {
                "group": g,
                "kind": sample_rec["kind"],
                "format": sample_rec["format"],
                "exploratory": bool(sample_rec.get("exploratory", False)),
                "sample_files": int(sample_rec["sample_files"]),
                "sample_bytes": int(sample_rec["sample_bytes"]),
                "tiers": per_tier,
            }
        )

    # Sort E1 table: compressed normal by bytes desc, then special, then control
    kind_order = {
        "compressed": 0,
        "compressed_large": 1,
        "compressed_slice_exploratory": 2,
        "control": 3,
    }
    e1_by_group.sort(key=lambda x: (kind_order.get(x["kind"], 9), -x["sample_bytes"], x["group"]))

    summary = {
        "experiment_id": cfg["experiment_id"],
        "ruleset_id": cfg["ruleset_id"],
        "thresholds": cfg["thresholds"],
        "total_runs": len(raw_rows),
        "failure_count": len(failures),
        "e4_overview": {
            "total_files": e4["total_files"],
            "total_bytes": e4["total_bytes"],
            "error_rows": e4["error_rows"],
            "wall_s": e4["wall_s"],
            "sources_sha256": e4["sources_sha256"],
            "scan_jsonl_sha256": e4["scan_jsonl_sha256"],
            "by_bucket": e4["by_bucket"],
        },
        "e2_pass_by_tier": e2_pass_by_tier,
        "e2": e2_table,
        "e1": e1_by_group,
        "compressed_counterexamples_ge_1pct": counterexamples,
    }

    (args.exp_dir / "summary.json").write_text(
        json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )

    # Build concise Markdown summary
    md: list[str] = []
    md.append(f"# DEV-073 汇总分析（{cfg['experiment_id']}）\n")
    md.append(f"- 运行总数：{len(raw_rows)}，失败/校验未通过：{len(failures)}")
    md.append(f"- 预登记阈值：E1 字节加权节省 `< {e1_thresh}%` 且 E2 混合整包增幅 `<= {e2_thresh}%`（`smallest` 仅记录）\n")

    md.append("## E1：按格式单独压 vs 直接存储（saving% = (store_est - archive) / store_est，负值表示压后变大）\n")
    md.append("| 分组 | 样本文件 | 样本 MiB | fastest | faster | medium | smaller | smallest | 四档均满足跳过(<1%) |")
    md.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |")
    for row in e1_by_group:
        tmap = row["tiers"]
        cells = []
        four_ok = True
        four_any = False
        for t in tiers:
            if t in tmap:
                sp = tmap[t]["saving_pct"]
                w = tmap[t]["compress_wall_s"]
                cells.append(f"{sp:+.2f}% ({w:.1f}s)")
                if t != "smallest":
                    four_any = True
                    if not tmap[t]["passes_e1_threshold"]:
                        four_ok = False
            else:
                cells.append("—")
        verdict = "是" if (four_any and four_ok) else ("否" if four_any else "—")
        label = row["group"] + (" [探索]" if row["exploratory"] else "")
        md.append(
            f"| `{label}` | {row['sample_files']} | {row['sample_bytes']/1048576:.2f} | "
            + " | ".join(cells)
            + f" | {verdict} |"
        )

    md.append("\n## E2：混合固实树（cargo 256 MiB + 交错已压缩文件 C）\n")
    md.append("| 混合比例 | 档位 | C (MiB) | 混压整包 (MiB) | 分离估算 (MiB) | 体积差 | 满足 <=0.1% | 混压耗时(s) | 仅压T耗时(s) | 省时占比 |")
    md.append("| --- | --- | ---: | ---: | ---: | ---: | :---: | ---: | ---: | ---: |")
    for r in e2_table:
        ok_s = "仅记录" if r["passes_e2_threshold"] is None else ("是" if r["passes_e2_threshold"] else "否")
        md.append(
            f"| {r['mix']} ({r['actual_c_ratio_pct']:.2f}%) | `{r['tier']}` | {r['c_bytes']/1048576:.1f} | "
            f"{r['mixed_archive_bytes']/1048576:.2f} | {r['separated_est_bytes']/1048576:.2f} | "
            f"{r['delta_pct']:+.3f}% | {ok_s} | {r['mixed_wall_s']:.2f} | {r['base_wall_s']:.2f} | {r['wall_saved_pct']:.1f}% |"
        )

    md.append("\n## Q4 反例（compressed & !limited 在前四档节省 >= 1.0%）\n")
    if not counterexamples:
        md.append("无。")
    else:
        for c in counterexamples:
            tag = " [探索性切段]" if c["exploratory"] else ""
            md.append(f"- `{c['group']}` ({c['tier']}): 节省 **{c['saving_pct']:.2f}%** (raw={c['raw_bytes']/1048576:.2f} MiB){tag}")

    (args.exp_dir / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"Wrote {args.exp_dir / 'summary.json'} and {args.exp_dir / 'summary.md'}", flush=True)
    print(f"Failures: {len(failures)}, Counterexamples (>=1%): {len(counterexamples)}", flush=True)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
