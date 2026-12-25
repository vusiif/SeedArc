#!/usr/bin/env python3
"""Analyze raw.jsonl produced by history_measure.py and evaluate locked V2-F1 criteria."""

from __future__ import annotations

import argparse
import json
import pathlib
from collections import defaultdict
from typing import Dict, List, Tuple


def fmt_bytes(n: int) -> str:
    return f"{n:,}"


def fmt_mib(n: int) -> str:
    return f"{n / 1048576:.2f} MiB"


def fmt_pct(x: float) -> str:
    return f"{x * 100:.2f}%"


def load_jsonl(path: pathlib.Path) -> List[dict]:
    rows = []
    with path.open("r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze V2-F1 history size raw.jsonl")
    ap.add_argument("raw_jsonl", type=pathlib.Path)
    ap.add_argument("--out-md", type=pathlib.Path, default=None)
    args = ap.parse_args()

    rows = load_jsonl(args.raw_jsonl)
    ds_summary: Dict[str, dict] = {}
    a_sum: Dict[Tuple[str, str, str], dict] = {}
    b_sum: Dict[Tuple[str, str, str], dict] = {}
    c_sum: Dict[Tuple[str, str, str], dict] = {}
    b_steps: Dict[Tuple[str, str, str], List[dict]] = defaultdict(list)
    d_sum: Dict[Tuple[str, int], dict] = {}
    g_sum: Dict[str, dict] = {}
    a_snaps: Dict[Tuple[str, str, str, str], dict] = {}

    failures: List[str] = []

    for r in rows:
        k = r.get("kind")
        if k == "dataset_summary":
            ds_summary[r["dataset"]] = r
        elif k == "method_a_snapshot":
            a_snaps[(r["dataset"], r["tier"], r["front_tables_mode"], r["snapshot"])] = r
            if not r.get("verify_ok"):
                failures.append(f"A verify failed: {r['dataset']}/{r['tier']}/{r['front_tables_mode']}/{r['snapshot']}")
        elif k == "method_a_summary":
            a_sum[(r["dataset"], r["tier"], r["front_tables_mode"])] = r
            if not r.get("all_verify_ok"):
                failures.append(f"A summary verify failed: {r['dataset']}/{r['tier']}/{r['front_tables_mode']}")
        elif k == "method_b_step":
            b_steps[(r["dataset"], r["tier"], r["front_tables_mode"])].append(r)
        elif k == "method_b_summary":
            b_sum[(r["dataset"], r["tier"], r["front_tables_mode"])] = r
            if not r.get("verify_ok"):
                failures.append(f"B verify failed: {r['dataset']}/{r['tier']}/{r['front_tables_mode']}")
            rec = r.get("reconstruct_latest", {})
            if not rec.get("skipped") and not rec.get("ok"):
                failures.append(f"B reconstruct failed: {r['dataset']}/{r['tier']}/{r['front_tables_mode']}: {rec}")
        elif k == "method_c_summary":
            c_sum[(r["dataset"], r["tier"], r["front_tables_mode"])] = r
            if not r.get("verify_ok"):
                failures.append(f"C verify failed: {r['dataset']}/{r['tier']}/{r['front_tables_mode']}")
        elif k == "method_d_summary":
            d_sum[(r["dataset"], r["zstd_level"])] = r
            if r.get("decode_failed", 0) != 0:
                failures.append(f"D decode failed: {r['dataset']}/zstd-{r['zstd_level']}: {r['decode_failed']}")
        elif k == "method_g_summary":
            g_sum[r["dataset"]] = r
            if not r.get("fsck_ok"):
                failures.append(f"G fsck failed: {r['dataset']}")

    lines: List[str] = []
    lines.append("# V2-F1 大小测量汇总（由 `history_analyze.py` 生成）\n")
    lines.append(f"- 校验失败数：**{len(failures)}**")
    for fail in failures:
        lines.append(f"  - FAIL: {fail}")
    lines.append("")

    # 1. Dataset summary
    lines.append("## 1. 数据集概况\n")
    lines.append("| 数据集 | 快照数 | s01 文件 / 大小 | 末快照文件 / 大小 | 累计原始字节 | 新增文件数 | 修改文件数 | 删除文件数 | 同步改名(H3) | 历史复用(H3) |")
    lines.append("| --- | ---: | --- | --- | ---: | ---: | ---: | ---: | --- | --- |")
    for ds in ("S1", "S2", "S3"):
        if ds not in ds_summary:
            continue
        s = ds_summary[ds]
        lines.append(
            f"| {ds} | {s['snapshots']} | {s['s01_files']:,} / {fmt_mib(s['s01_raw_bytes'])} | "
            f"{s['last_files']:,} / {fmt_mib(s['last_raw_bytes'])} | {fmt_mib(s['sum_raw_bytes'])} | "
            f"{s['sum_added_files']:,} | {s['sum_modified_files']:,} | {s['sum_deleted_files']:,} | "
            f"{s['sum_exact_renames']:,} ({fmt_mib(s['sum_exact_rename_bytes'])}) | "
            f"{s['sum_reused_any_history']:,} ({fmt_mib(s['sum_reused_any_history_bytes'])}) |"
        )
    lines.append("")

    # 2. Main comparison (--front-tables off)
    lines.append("## 2. 主结果对比（`--format sarc2 --front-tables off`）\n")
    lines.append("| 数据集 | 档位 | A（21 完整包之和） | B（包体） | 删除名单估算（+4B/条） | B 合计 | C（一次压完） | B / A | B / C | G（git tight） |")
    lines.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for ds in ("S1", "S2", "S3"):
        for tier in ("fastest", "medium"):
            ka = (ds, tier, "off")
            if ka not in a_sum or ka not in b_sum or ka not in c_sum:
                continue
            a_bytes = a_sum[ka]["total_archive_bytes"]
            b_arc = b_sum[ka]["archive_bytes"]
            del_est = b_sum[ka]["deletion_raw_est_bytes"]
            b_tot = b_sum[ka]["total_with_del_raw_est"]
            c_bytes = c_sum[ka]["archive_bytes"]
            g_str = fmt_bytes(g_sum[ds]["repack_tight_total_bytes"]) if ds in g_sum else "—"
            lines.append(
                f"| {ds} | {tier} | {fmt_bytes(a_bytes)} | {fmt_bytes(b_arc)} | {fmt_bytes(del_est)} | "
                f"{fmt_bytes(b_tot)} | {fmt_bytes(c_bytes)} | **{fmt_pct(b_tot / a_bytes)}** | "
                f"**{b_tot / c_bytes:.3f}×** | {g_str} |"
            )
    lines.append("")

    # 3. Method D (zstd --patch-from)
    lines.append("## 3. 存法 D（`zstd --patch-from` 跨版本参考压缩）\n")
    lines.append("| 数据集 | zstd 级别 | 修改文件数 | 修改文件单独 zstd | 修改文件 patch（取优） | 修改文件内节省 | 全量 zstd 节省比例 | 折算到 B(fastest) 总量节省 | 折算到 B(medium) 总量节省 |")
    lines.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for ds in ("S1", "S2", "S3"):
        for lvl in (3, 9):
            kd = (ds, lvl)
            if kd not in d_sum:
                continue
            d = d_sum[kd]
            saved = d["mod_saving_bytes_best"]
            # Project onto B(fastest) and B(medium) using per-step M/(A+M) zstd share * actual B step delta bytes
            proj_strs = []
            for tier in ("fastest", "medium"):
                kb = (ds, tier, "off")
                if kb not in b_sum:
                    proj_strs.append("—")
                    continue
                b_tot = b_sum[kb]["total_with_del_raw_est"]
                steps_b = {s["step"]: s for s in b_steps[kb]}
                proj_saved = 0.0
                for st in d["per_step"]:
                    b_st = steps_b.get(st["step"])
                    if not b_st:
                        continue
                    denom = st["added_zstd_bytes"] + st["mod_plain_bytes"]
                    if denom > 0 and st["mod_plain_bytes"] > 0:
                        m_share = st["mod_plain_bytes"] / denom
                        m_save_ratio = (st["mod_plain_bytes"] - st["mod_best_bytes"]) / st["mod_plain_bytes"]
                        proj_saved += b_st["archive_delta_bytes"] * m_share * m_save_ratio
                proj_strs.append(f"{fmt_pct(proj_saved / b_tot)} (上限 {fmt_pct(saved / b_tot)})")
            lines.append(
                f"| {ds} | -{lvl} | {d['modified_files_total']:,} | {fmt_bytes(d['mod_plain_zstd_bytes'])} | "
                f"{fmt_bytes(d['mod_best_zstd_bytes'])} | **{fmt_pct(d['mod_saving_ratio_best'])}** | "
                f"{fmt_pct(d['full_zstd_saving_ratio_best'])} | {proj_strs[0]} | {proj_strs[1]} |"
            )
    lines.append("")

    # S3 per-file D breakdown
    if ("S3", 3) in d_sum and d_sum[("S3", 3)].get("by_file_s3"):
        lines.append("### S3 修改文件按类别细分（`zstd -3` / `zstd -9` `--patch-from`）\n")
        lines.append("| 文件 | 次数 | -3 单独 | -3 patch(优) | -3 节省 | -9 单独 | -9 patch(优) | -9 节省 |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        c3 = d_sum[("S3", 3)]["by_file_s3"]
        c9 = d_sum.get(("S3", 9), {}).get("by_file_s3", {})
        for fname in sorted(c3):
            x3 = c3[fname]
            x9 = c9.get(fname, {"plain": 0, "best": 0})
            s3 = (x3["plain"] - x3["best"]) / x3["plain"] if x3["plain"] else 0.0
            s9 = (x9["plain"] - x9["best"]) / x9["plain"] if x9["plain"] else 0.0
            lines.append(
                f"| `{fname}` | {x3['count']} | {fmt_bytes(x3['plain'])} | {fmt_bytes(x3['best'])} | {fmt_pct(s3)} | "
                f"{fmt_bytes(x9['plain'])} | {fmt_bytes(x9['best'])} | {fmt_pct(s9)} |"
            )
        lines.append("")

    # 4. Default --front-tables overhead (excluded from pass/fail)
    lines.append("## 4. 默认 `--front-tables` 开销（单列，不参与判定）\n")
    lines.append("| 数据集 | 档位 | 方法 | `off` 字节 | `default` 字节 | 差值（字节） | 差值比例 | 说明 |")
    lines.append("| --- | --- | --- | ---: | ---: | ---: | ---: | --- |")
    for ds in ("S1", "S2", "S3"):
        for tier in ("fastest", "medium"):
            for m_label, table, key_field in (
                ("B", b_sum, "archive_bytes"),
                ("C", c_sum, "archive_bytes"),
                ("A", a_sum, "total_archive_bytes"),
            ):
                k_off = (ds, tier, "off")
                k_def = (ds, tier, "default")
                if k_off not in table or k_def not in table:
                    continue
                if m_label == "A" and not table[k_def].get("is_full_21", True):
                    # Compare matched sampled snapshots
                    snaps_checked = [
                        snap_lbl
                        for (d_, t_, m_, snap_lbl) in a_snaps
                        if d_ == ds and t_ == tier and m_ == "default"
                    ]
                    v_off = sum(a_snaps[(ds, tier, "off", s)]["archive_bytes"] for s in snaps_checked)
                    v_def = sum(a_snaps[(ds, tier, "default", s)]["archive_bytes"] for s in snaps_checked)
                    note = f"抽样核对 {','.join(sorted(snaps_checked))}（平均文件 < 32 KiB）"
                else:
                    v_off = table[k_off][key_field]
                    v_def = table[k_def][key_field]
                    if m_label == "B":
                        note = f"默认开启文件表的代：{table[k_def]['front_tables_on_generations']}/{table[k_def]['generations']}"
                    elif m_label == "C":
                        note = f"默认文件表：{'开' if table[k_def]['front_tables_actual'] else '关'}"
                    else:
                        note = f"全 {table[k_def]['snapshots_measured']} 快照"
                diff_b = v_def - v_off
                pct = diff_b / v_off if v_off else 0.0
                lines.append(
                    f"| {ds} | {tier} | {m_label} | {fmt_bytes(v_off)} | {fmt_bytes(v_def)} | "
                    f"{diff_b:+,} | {pct * 100:+.3f}% | {note} |"
                )
    lines.append("")

    # 5. Locked criteria evaluation
    lines.append("## 5. 锁定判定门槛核对（仅基于 `--front-tables off` 主结果）\n")
    for tier in ("fastest", "medium"):
        if ("S1", tier, "off") not in b_sum or ("S2", tier, "off") not in b_sum:
            continue
        r_s1_ba = b_sum[("S1", tier, "off")]["total_with_del_raw_est"] / a_sum[("S1", tier, "off")]["total_archive_bytes"]
        r_s2_ba = b_sum[("S2", tier, "off")]["total_with_del_raw_est"] / a_sum[("S2", tier, "off")]["total_archive_bytes"]
        r_s1_bc = b_sum[("S1", tier, "off")]["total_with_del_raw_est"] / c_sum[("S1", tier, "off")]["archive_bytes"]
        r_s2_bc = b_sum[("S2", tier, "off")]["total_with_del_raw_est"] / c_sum[("S2", tier, "off")]["archive_bytes"]
        if r_s1_ba < 0.25 and r_s2_ba < 0.25:
            ba_verdict = "通过（S1、S2 均 < 25%）"
        elif r_s1_ba > 0.50 and r_s2_ba > 0.50:
            ba_verdict = "不通过（S1、S2 均 > 50%，按规则放弃 F1）"
        else:
            ba_verdict = "介于中间（交由用户决定）"
        bc_verdict = "通过（均 <= 1.5×）" if (r_s1_bc <= 1.5 and r_s2_bc <= 1.5) else "超过 1.5×（设计时必须带上整理）"
        lines.append(
            f"- **{tier}**：`B/A` S1={fmt_pct(r_s1_ba)}、S2={fmt_pct(r_s2_ba)} → **{ba_verdict}**；"
            f"`B/C` S1={r_s1_bc:.3f}×、S2={r_s2_bc:.3f}× → **{bc_verdict}**"
        )
    lines.append("- **D（是否引入跨版本参考压缩，门槛 >= 30%）**：结合第 3 节 S1/S2（及单独报告的 S3）实测折算比例判定。")
    lines.append("- **取回最新快照耗时（门槛 <= 2× A 末包解压）**：本轮未测，留待第 3 步印度服务器独占测量。")

    report = "\n".join(lines) + "\n"
    if args.out_md:
        args.out_md.parent.mkdir(parents=True, exist_ok=True)
        args.out_md.write_text(report, encoding="utf-8", newline="\n")
    print(report)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
