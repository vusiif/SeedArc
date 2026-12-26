# SPDX-License-Identifier: GPL-3.0-or-later
"""Report and SVG Pareto-curve generator for V2-F2 (mixed-recipes-r0).

Pure Python standard library (zero external dependencies).

Primary tables and executive summary use the verify-on-write-aligned PPMd7 timing
(`encode_s + decode_s` and `encode_cpu_s + decode_cpu_s`) so PPMd7 is compared on the same
footing as `seedarc compress`, which decodes every frame to verify while writing. The raw
encode-only PPMd7 timing (before adding verify-on-write) is reported in full in Section 9.
"""
from __future__ import annotations

import argparse
import html
import json
import math
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from mixed_recipes_analyze import (  # noqa: E402
    PPMD_METHODS,
    agg_time,
    analyze_dataset,
    log_score,
    pareto_frontier,
)
from mixed_recipes_common import CLASS_ORDER, SCHEMA_VERSION  # noqa: E402

SCORE_PRESETS: Tuple[Tuple[str, float, float], ...] = (
    ("重体积 (a=0.02, b=0.00)", 0.02, 0.00),
    ("均衡 (a=0.10, b=0.02)", 0.10, 0.02),
    ("重速度 (a=0.25, b=0.05)", 0.25, 0.05),
)

HETEROGENEOUS_MIXED_TREES = (
    "mix-all",
    "mix-app-bundle",
    "mix-bin",
    "mix-db-heavy",
    "mix-dev-docs",
    "mix-four-way",
)


def fmt_mib(n: Optional[int]) -> str:
    if n is None:
        return "—"
    return f"{n / (1 << 20):.2f}"


def fmt_pct(x: float) -> str:
    return f"{x:+.2f}%"


def short_method(m: str) -> str:
    return (
        m.replace("solid/", "")
        .replace("/g1-r0", "")
        .replace("/dedup/x86", "")
        .replace("frame-", "f")
    )


def apply_ppmd_vow_timing(rows: Sequence[Dict[str, Any]]) -> List[Dict[str, Any]]:
    """Return a copy of rows where PPMd7 encode times include decode verification time."""
    out: List[Dict[str, Any]] = []
    for r in rows:
        r2 = dict(r)
        if r.get("method") in PPMD_METHODS:
            r2["encode_s"] = [round(e + d, 4) for e, d in zip(r["encode_s"], r["decode_s"])]
            r2["encode_cpu_s"] = [
                round(e + d, 4) for e, d in zip(r["encode_cpu_s"], r["decode_cpu_s"])
            ]
        out.append(r2)
    return out


def compute_all_slices(rows: Sequence[Dict[str, Any]]) -> Dict[str, Any]:
    bad = [r for r in rows if not r.get("ok")]
    slices: Dict[str, Any] = {}
    for ta in ("wall", "cpu"):
        for sm in ("raw_sum", "adjusted_index"):
            for inc in (False, True):
                slices[f"{ta}__{sm}__{'with_ppmd' if inc else 'no_ppmd'}"] = analyze_dataset(
                    rows, time_axis=ta, size_mode=sm, include_ppmd=inc
                )
    return {
        "rows_total": len(rows),
        "rows_failed": len(bad),
        "wall_vs_cpu_disagree_no_ppmd": (
            slices["wall__raw_sum__no_ppmd"]["oracle_meets_majority"]
            != slices["cpu__raw_sum__no_ppmd"]["oracle_meets_majority"]
        ),
        "wall_vs_cpu_disagree_with_ppmd": (
            slices["wall__raw_sum__with_ppmd"]["oracle_meets_majority"]
            != slices["cpu__raw_sum__with_ppmd"]["oracle_meets_majority"]
        ),
        "slices": slices,
    }


def lower_convex_hull(pts: Sequence[Tuple[float, float]]) -> List[Tuple[float, float]]:
    """Lower convex hull of Pareto points minimizing (time, size), sorted by ascending time."""
    ordered = sorted(set((float(t), float(s)) for t, s in pts))
    pf: List[Tuple[float, float]] = []
    best_s = math.inf
    for t, s in ordered:
        if s < best_s:
            pf.append((t, s))
            best_s = s
    hull: List[Tuple[float, float]] = []
    for p in pf:
        while len(hull) >= 2:
            x1, y1 = hull[-2]
            x2, y2 = hull[-1]
            x3, y3 = p
            if (y2 - y1) * (x3 - x2) >= (y3 - y2) * (x2 - x1):
                hull.pop()
            else:
                break
        hull.append(p)
    return hull


def interp_hull_size(hull: Sequence[Tuple[float, float]], t: float) -> Optional[float]:
    """Linearly interpolate size on the lower convex hull at time `t`."""
    if not hull or t < hull[0][0]:
        return None
    if t >= hull[-1][0]:
        return hull[-1][1]
    for (t0, s0), (t1, s1) in zip(hull, hull[1:]):
        if t0 <= t <= t1:
            if t1 == t0:
                return min(s0, s1)
            return s0 + (t - t0) / (t1 - t0) * (s1 - s0)
    return hull[-1][1]


def best_gain_vs_hull(
    single_pts: Sequence[Tuple[float, float]],
    mixed_frontier: Sequence[Dict[str, Any]],
) -> float:
    hull = lower_convex_hull(single_pts)
    best = 0.0
    for mp in mixed_frontier:
        sh = interp_hull_size(hull, float(mp["time"]))
        if sh is not None and sh > 0:
            gain = (sh - float(mp["bytes"])) / sh * 100.0
            if gain > best:
                best = gain
    return round(best, 2)


def render_pareto_svg(
    tree: str,
    axis_label: str,
    single_pts: Sequence[Tuple[float, int, str]],
    ppmd_single_pts: Sequence[Tuple[float, int, str]],
    mixed_no_ppmd: Sequence[Tuple[float, int]],
    mixed_with_ppmd: Sequence[Tuple[float, int]],
    out_path: Path,
) -> None:
    """Render a clean, self-contained SVG Pareto chart (log time x size MiB)."""
    width, height = 760, 440
    pad_l, pad_r, pad_t, pad_b = 76, 28, 42, 62
    plot_w = width - pad_l - pad_r
    plot_h = height - pad_t - pad_b

    all_t: List[float] = []
    all_s: List[float] = []
    for t, s, _ in list(single_pts) + list(ppmd_single_pts):
        all_t.append(max(t, 1e-4))
        all_s.append(s / (1 << 20))
    for t, s in list(mixed_no_ppmd) + list(mixed_with_ppmd):
        all_t.append(max(t, 1e-4))
        all_s.append(s / (1 << 20))

    if not all_t or not all_s:
        return

    log_t_min = math.log10(min(all_t))
    log_t_max = math.log10(max(all_t))
    if log_t_max - log_t_min < 0.2:
        log_t_min -= 0.1
        log_t_max += 0.1
    else:
        margin = (log_t_max - log_t_min) * 0.06
        log_t_min -= margin
        log_t_max += margin

    s_min = min(all_s)
    s_max = max(all_s)
    if s_max - s_min < 1e-6:
        s_min = max(0.0, s_min * 0.9)
        s_max = s_max * 1.1 + 0.1
    else:
        sm = (s_max - s_min) * 0.08
        s_min = max(0.0, s_min - sm)
        s_max += sm

    def sx(t: float) -> float:
        lt = math.log10(max(t, 1e-4))
        return pad_l + (lt - log_t_min) / (log_t_max - log_t_min) * plot_w

    def sy(s_bytes: int) -> float:
        val = s_bytes / (1 << 20)
        return pad_t + (1.0 - (val - s_min) / (s_max - s_min)) * plot_h

    def polyline(pts: Sequence[Tuple[float, int]], color: str, dash: str = "") -> str:
        if len(pts) < 2:
            return ""
        coords = " ".join(f"{sx(t):.1f},{sy(s):.1f}" for t, s in pts)
        da = f' stroke-dasharray="{dash}"' if dash else ""
        return f'<polyline fill="none" stroke="{color}" stroke-width="2.2"{da} points="{coords}"/>'

    lines: List[str] = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        '<rect width="100%" height="100%" fill="#ffffff"/>',
        f'<text x="{pad_l}" y="24" font-family="system-ui, sans-serif" font-size="14" font-weight="600" fill="#111827">'
        f'{html.escape(tree)} — Pareto Frontier ({html.escape(axis_label)}, PPMd7 incl. verify)</text>',
    ]

    for i in range(5):
        frac = i / 4.0
        yv = s_min + frac * (s_max - s_min)
        yp = pad_t + (1.0 - frac) * plot_h
        lines.append(f'<line x1="{pad_l}" y1="{yp:.1f}" x2="{width - pad_r}" y2="{yp:.1f}" stroke="#e5e7eb" stroke-width="1"/>')
        lines.append(
            f'<text x="{pad_l - 8}" y="{yp + 4:.1f}" text-anchor="end" font-family="monospace" font-size="11" fill="#4b5563">{yv:.2f}</text>'
        )

    for i in range(5):
        frac = i / 4.0
        lt = log_t_min + frac * (log_t_max - log_t_min)
        tv = 10.0 ** lt
        xp = pad_l + frac * plot_w
        lines.append(f'<line x1="{xp:.1f}" y1="{pad_t}" x2="{xp:.1f}" y2="{height - pad_b}" stroke="#e5e7eb" stroke-width="1"/>')
        lines.append(
            f'<text x="{xp:.1f}" y="{height - pad_b + 16}" text-anchor="middle" font-family="monospace" font-size="11" fill="#4b5563">{tv:.2g}s</text>'
        )

    lines.append(f'<rect x="{pad_l}" y="{pad_t}" width="{plot_w}" height="{plot_h}" fill="none" stroke="#9ca3af" stroke-width="1"/>')
    lines.append(
        f'<text x="{pad_l + plot_w / 2:.1f}" y="{height - 26}" text-anchor="middle" font-family="system-ui, sans-serif" font-size="12" fill="#374151">{html.escape(axis_label)} (log scale, lower is faster)</text>'
    )
    lines.append(
        f'<text x="18" y="{pad_t + plot_h / 2:.1f}" text-anchor="middle" transform="rotate(-90 18 {pad_t + plot_h / 2:.1f})" font-family="system-ui, sans-serif" font-size="12" fill="#374151">Archive Size (MiB, lower is smaller)</text>'
    )

    single_front = [(t, s) for t, s, _ in pareto_frontier(single_pts)]
    lines.append(polyline(single_front, "#1f2937"))
    lines.append(polyline(mixed_no_ppmd, "#2563eb", "5,3"))
    lines.append(polyline(mixed_with_ppmd, "#dc2626"))

    for t, s, m in single_pts:
        lines.append(
            f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="3.4" fill="#1f2937"><title>{html.escape(m)}: {t:.3f}s, {s} B</title></circle>'
        )
    for t, s, m in ppmd_single_pts:
        lines.append(
            f'<rect x="{sx(t) - 3.5:.1f}" y="{sy(s) - 3.5:.1f}" width="7" height="7" fill="#d97706"><title>{html.escape(m)} (incl. verify): {t:.3f}s, {s} B</title></rect>'
        )
    for t, s in mixed_no_ppmd:
        lines.append(f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="2.6" fill="#2563eb"/>')
    for t, s in mixed_with_ppmd:
        lines.append(f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="2.6" fill="#dc2626"/>')

    ly = height - 8
    legend_items = [
        ("#1f2937", "Single (Zstd/LZMA2)"),
        ("#d97706", "Single PPMd7 (VOW)"),
        ("#2563eb", "Mixed (no PPMd)"),
        ("#dc2626", "Mixed (+PPMd7 VOW)"),
    ]
    lx = pad_l
    for color, label in legend_items:
        lines.append(f'<rect x="{lx}" y="{ly - 9}" width="10" height="10" fill="{color}"/>')
        lines.append(f'<text x="{lx + 14}" y="{ly}" font-family="system-ui, sans-serif" font-size="11" fill="#374151">{label}</text>')
        lx += 160

    lines.append("</svg>")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def generate_report(
    rows: Sequence[Dict[str, Any]],
    raw_summary: Dict[str, Any],
    *,
    vow_summary: Optional[Dict[str, Any]] = None,
    real_rows: Sequence[Dict[str, Any]] = (),
    out_md: Path,
    charts_dir: Optional[Path] = None,
) -> str:
    vow_rows = apply_ppmd_vow_timing(rows)
    if vow_summary is None:
        vow_summary = compute_all_slices(vow_rows)

    def group_by_tree(src_rows: Sequence[Dict[str, Any]]) -> Dict[str, Dict[str, Dict[str, Dict[str, Any]]]]:
        out: Dict[str, Dict[str, Dict[str, Dict[str, Any]]]] = {}
        for r in src_rows:
            if r.get("schema") == SCHEMA_VERSION and r.get("ok") and r["class"] != "mixed_real":
                out.setdefault(r["tree"], {}).setdefault(r["class"], {})[r["method"]] = r
        return out

    by_tree_raw = group_by_tree(rows)
    by_tree_vow = group_by_tree(vow_rows)
    trees = sorted(by_tree_vow.keys())

    md: List[str] = []
    md.append("# V2-F2 按类型混用配方测量汇总报告（第 4 步定论版）\n")
    md.append(f"- 有效测量行：{vow_summary['rows_total'] - vow_summary['rows_failed']} / {vow_summary['rows_total']}（失败 {vow_summary['rows_failed']} 行）")
    md.append(f"- 覆盖树数：{len(trees)}（{', '.join(trees)}）")
    md.append("- **主口径说明**：`seedarc compress` 自带写入期解码自检（verify-on-write），而 `seedarc_ppmd7_probe encode` 单独将校验放在 `verify` 阶段。为保持公平可比，**本报告第 1–6 节主表与 SVG 图表统一采用“PPMd7 编码时间加上解码自检（`encode + decode`）”口径**；未加解码自检的原始口径对照见第 9 节。")
    md.append("- **第 4 步最终结论**：**暂不改格式，保留全部 `schema = 1` 原始数据供 F7 判断，待 F6（JPEG/ZIP 重压）等路数不同的新算法测完后一并重算上限。**\n")

    # 1. Verdict overview (VOW primary)
    md.append("## 1. 预登记停止规则总览（主口径：PPMd7 编码计入解码自检）\n")
    md.append("门槛：相对整树单一配方曲线，同时间小 ≥ 2%，或不更大却快 ≥ 20%，且过半树（`> 50%`）达标；固定规则另须通过留一树交叉验证（LOOCV）且最差一棵不劣于最佳单配方 > 1%。\n")
    md.append("| 切片（时间 / 体积 / 候选池） | Oracle 对非 PPMd 单配方 | Oracle 过半 | Oracle 对全部单配方（含单用 PPMd） | 单用 PPMd7 胜出 | 固定规则 LOOCV |")
    md.append("| --- | ---: | :---: | ---: | ---: | :---: |")
    for key in (
        "wall__raw_sum__no_ppmd",
        "wall__adjusted_index__no_ppmd",
        "cpu__raw_sum__no_ppmd",
        "cpu__adjusted_index__no_ppmd",
        "wall__raw_sum__with_ppmd",
        "wall__adjusted_index__with_ppmd",
        "cpu__raw_sum__with_ppmd",
        "cpu__adjusted_index__with_ppmd",
    ):
        sl = vow_summary["slices"][key]
        vs_all = sum(1 for d in sl["per_tree"].values() if d["oracle_vs_all_single"]["passes"])
        loocv_pass = any(v["meets_fixed_rule_bar"] for v in sl["loocv"].values())
        md.append(
            f"| `{key}` | {sl['oracle_pass_count']} / {sl['total_trees']} | "
            f"{'是' if sl['oracle_meets_majority'] else '否'} | "
            f"{vs_all} / {sl['total_trees']} | {len(sl['standalone_ppmd_wins_trees'])} / {sl['total_trees']} | "
            f"{'是' if loocv_pass else '否'} |"
        )
    md.append("")
    if vow_summary.get("wall_vs_cpu_disagree_no_ppmd") or vow_summary.get("wall_vs_cpu_disagree_with_ppmd"):
        md.append("> **墙钟 vs CPU 时间结论分歧提示**：墙钟与 CPU 过半判定不一致，须交用户裁定。\n")
    else:
        md.append("- 墙钟时间与 CPU 时间在 `raw_sum` 下的过半判定一致（`wall_vs_cpu_disagree = False`）。")

    # Dataset composition limitation (explicitly noted without changing criteria)
    s_wall_no = vow_summary["slices"]["wall__raw_sum__no_ppmd"]["per_tree"]
    s_wall_pp = vow_summary["slices"]["wall__raw_sum__with_ppmd"]["per_tree"]
    s_cpu_pp = vow_summary["slices"]["cpu__raw_sum__with_ppmd"]["per_tree"]
    mix6_present = [t for t in HETEROGENEOUS_MIXED_TREES if t in s_wall_no]
    if mix6_present:
        no_ppmd_mix6_pass = sum(1 for t in mix6_present if s_wall_no[t]["oracle_vs_non_ppmd"]["passes"])
        vow_mix6_sizes = [s_wall_pp[t]["oracle_vs_all_single"]["best_size_gain_pct"] for t in mix6_present]
        vow_mix6_times = [s_wall_pp[t]["oracle_vs_all_single"]["best_time_gain_pct"] for t in mix6_present]
        md.append(
            f"- **数据集构成局限（不改预登记判定标准）**：14 棵树中有 8 棵实质为单一类型（7 个纯池加 `mix-text`），“全 14 棵过半”对按类型混用偏严。单看其余 {len(mix6_present)} 棵真正多类混合树（{', '.join(f'`{t}`' for t in mix6_present)}）：不带 PPMd7 时墙钟下其实有 **{no_ppmd_mix6_pass}/{len(mix6_present)} 棵**达标；计入解码自检的带 PPMd7 墙钟下，这 {len(mix6_present)} 棵对**全部单一配方（含单用 PPMd7）**仍全部达标（小 **{min(vow_mix6_sizes):.2f}%–{max(vow_mix6_sizes):.2f}%**，快 **{min(vow_mix6_times):.1f}%–{max(vow_mix6_times):.1f}%**）。\n"
        )

    # 2. Per-tree 5-class breakdown & Oracle headroom (VOW primary)
    md.append("## 2. 逐树五类占比与 Oracle 余量（主口径：墙钟 / CPU，`raw_sum`，PPMd7 含自检）\n")
    md.append("| 树 | 原始 MiB | 五类字节占比（src/exe/str/oth/cmp） | 墙钟无 PPMd（小 / 快） | 墙钟含 PPMd 对非 PPMd（小 / 快） | 墙钟含 PPMd 对全部单配方（小 / 快） | CPU 含 PPMd 对非 PPMd（小 / 快） | 单用 PPMd 赢 |")
    md.append("| --- | ---: | --- | ---: | ---: | ---: | ---: | :---: |")
    for t in trees:
        all_any = next(iter(by_tree_vow[t].get("all", {}).values()), None)
        tot_in = int(all_any["input_bytes"]) if all_any else 0
        shares = []
        for cls in CLASS_ORDER:
            c_any = next(iter(by_tree_vow[t].get(cls, {}).values()), None)
            cb = int(c_any["input_bytes"]) if c_any else 0
            shares.append(f"{(cb / tot_in * 100.0) if tot_in else 0:.0f}%")
        wn = s_wall_no[t]["oracle_vs_non_ppmd"]
        wp = s_wall_pp[t]["oracle_vs_non_ppmd"]
        wa = s_wall_pp[t]["oracle_vs_all_single"]
        cp = s_cpu_pp[t]["oracle_vs_non_ppmd"]
        sp = s_wall_pp[t].get("standalone_ppmd_vs_non_ppmd")
        sp_txt = "是" if (sp and sp["passes"]) else "否"
        md.append(
            f"| `{t}` | {fmt_mib(tot_in)} | {' / '.join(shares)} | "
            f"{wn['best_size_gain_pct']:.2f}% / {wn['best_time_gain_pct']:.1f}% | "
            f"{wp['best_size_gain_pct']:.2f}% / {wp['best_time_gain_pct']:.1f}% | "
            f"{wa['best_size_gain_pct']:.2f}% / {wa['best_time_gain_pct']:.1f}% | "
            f"{cp['best_size_gain_pct']:.2f}% / {cp['best_time_gain_pct']:.1f}% | {sp_txt} |"
        )
    md.append("")

    # 3. Class-splitting penalty summary
    md.append("## 3. 拆类惩罚（同一配方拆开压求和 vs 整树 `all`）\n")
    md.append("| 树 | `zstd-3`（原始 / 扣索引） | `lzma2-5-sdk`（原始 / 扣索引） | `lzma2-9e-sdk`（原始 / 扣索引） | `lzma2-9e-dict128MiB`（原始 / 扣索引） |")
    md.append("| --- | ---: | ---: | ---: | ---: |")
    check_methods = (
        "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86",
        "solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86",
        "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86",
        "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86",
    )
    for t in trees:
        sp = s_wall_no[t]["split_penalties"]
        cells = []
        for m in check_methods:
            if m in sp:
                cells.append(f"{fmt_pct(sp[m]['split_raw_delta_pct'])} / {fmt_pct(sp[m]['split_adj_delta_pct'])}")
            else:
                cells.append("—")
        md.append(f"| `{t}` | {' | '.join(cells)} |")
    md.append("")

    # 4. PPMd7 encode vs decode timing & memory-clamped threads audit
    md.append("## 4. PPMd7 编解码耗时与内存降线程核查\n")
    ppmd_rows = [r for r in rows if r.get("ok") and r["method"] in PPMD_METHODS and r["class"] == "all"]
    if ppmd_rows:
        md.append("### 4.1 整树 PPMd7 编码、解码及含自检总耗时对比\n")
        md.append("| 树 | 方法 | 归档 MiB（估索引） | 编码墙钟 s | 解码墙钟 s | 含自检编码墙钟 s | 编码 CPU s | 解码 CPU s | 峰值内存 MiB | 线程 / 受限 |")
        md.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |")
        for r in sorted(ppmd_rows, key=lambda x: (x["tree"], x["method"])):
            ew = agg_time(r["encode_s"])
            dw = agg_time(r["decode_s"])
            md.append(
                f"| `{r['tree']}` | `{r['method']}` | {fmt_mib(r['archive_bytes'])} | "
                f"{ew:.3f} | {dw:.3f} | **{ew + dw:.3f}** | "
                f"{agg_time(r['encode_cpu_s']):.3f} | {agg_time(r['decode_cpu_s']):.3f} | "
                f"{r.get('encode_peak_mib') or 0:.1f} | {r['jobs']} ({r['jobs_limited_by']}) |"
            )
        md.append("")

    clamped = [r for r in rows if r.get("ok") and r.get("jobs_reduced_by_memory")]
    md.append(f"### 4.2 内存预算导致降线程记录（共 {len(clamped)} 条）\n")
    if clamped:
        md.append("| 树 | 类 | 方法 | 实际线程 | 受限原因 | 峰值编码内存 MiB |")
        md.append("| --- | --- | --- | ---: | --- | ---: |")
        for r in clamped[:40]:
            md.append(
                f"| `{r['tree']}` | `{r['class']}` | `{short_method(r['method'])}` | "
                f"{r['jobs']} | `{r['jobs_limited_by']}` | {r.get('encode_peak_mib') or 0:.1f} |"
            )
    else:
        md.append("本次测量无任何条目因内存预算减少线程。\n")

    # 5. LOOCV summary (fixed numbering: 5.1 & 5.2!)
    md.append("## 5. 固定规则留一树交叉验证（LOOCV，主口径墙钟 `raw_sum`）\n")
    for sub_no, label, key in (
        ("5.1", "不带 PPMd7", "wall__raw_sum__no_ppmd"),
        ("5.2", "带 PPMd7（编码计入解码自检）", "wall__raw_sum__with_ppmd"),
    ):
        md.append(f"### {sub_no} {label}\n")
        loocv = vow_summary["slices"][key]["loocv"]
        if not loocv:
            md.append("树数不足 2，无法做留一交叉验证。\n")
            continue
        md.append("| 权重偏好 | 留出达标树 | 达标比例 | 最差树相对单配方体积比 | 满足固定规则门槛 |")
        md.append("| --- | ---: | ---: | ---: | :---: |")
        for pname, info in loocv.items():
            md.append(
                f"| `{pname}` (a={info['weights']['a_encode']}, b={info['weights']['b_decode']}) | "
                f"{info['passes']} / {info['total_trees']} | {info['pass_fraction'] * 100:.1f}% | "
                f"{info['worst_size_ratio']:.4f}x | {'是' if info['meets_fixed_rule_bar'] else '否'} |"
            )
        md.append("")

    # 6. Multi-weight seed-score-r0 reference rankings + Exploratory post-hoc hull analysis
    md.append("## 6. 多组参考权重下的 `seed-score-r0` 单一配方平均排名与探索性事后分析\n")
    md.append("### 6.1 单一配方平均排名（主口径，不预设默认权重）\n")
    all_methods = sorted({m for t in trees for m in by_tree_vow[t].get("all", {}).keys()})
    if all_methods:
        md.append("| 权重组 | 第 1 名 | 第 2 名 | 第 3 名 |")
        md.append("| --- | --- | --- | --- |")
        for plabel, a, b in SCORE_PRESETS:
            scored: List[Tuple[float, str]] = []
            for m in all_methods:
                vals = []
                for t in trees:
                    r = by_tree_vow[t].get("all", {}).get(m)
                    if r is None:
                        continue
                    best_t = min(
                        log_score(int(x["archive_bytes"]), agg_time(x["encode_s"]), agg_time(x["decode_s"]), a, b)
                        for x in by_tree_vow[t]["all"].values()
                    )
                    vals.append(
                        log_score(int(r["archive_bytes"]), agg_time(r["encode_s"]), agg_time(r["decode_s"]), a, b) - best_t
                    )
                if len(vals) == len(trees):
                    scored.append((sum(vals) / len(vals), m))
            scored.sort()
            top3 = [f"`{short_method(m)}` (+{d * 100:.2f}%)" for d, m in scored[:3]]
            while len(top3) < 3:
                top3.append("—")
            md.append(f"| {plabel} | {' | '.join(top3)} |")
        md.append("")

    # 6.2 Exploratory post-hoc analysis: mixed vs lower convex hull (linear interpolation)
    md.append("### 6.2 探索性事后分析：混用点同单一配方之间直线（下凸包）相比还剩多少收益\n")
    md.append("> **标注：本小节为事后探索性分析，不改变预登记判定标准。** 离散单一配方曲线呈阶梯状，混用点落入两个单配方空当时容易产生虚高的阶梯差；下表将混用 Pareto 点与单一配方下凸包（即任意两单一配方按时间线性插值的直线下界）直接对比，检验“扣除网格空当后”真正剩余的体积收益（墙钟、`raw_sum`）：\n")
    md.append("| 多类混合树 | 不带 PPMd7 vs 非 PPMd 单配方下凸包最大省幅 | 带 PPMd7（含自检）vs 全部单配方下凸包最大省幅 |")
    md.append("| --- | ---: | ---: |")
    no_ppmd_hull_gains = []
    for t in mix6_present:
        pts_non = [
            (agg_time(r["encode_s"]), float(r["archive_bytes"]))
            for m, r in by_tree_raw[t]["all"].items()
            if m not in PPMD_METHODS
        ]
        pts_all_vow = [
            (agg_time(r["encode_s"]), float(r["archive_bytes"]))
            for r in by_tree_vow[t]["all"].values()
        ]
        g_no = best_gain_vs_hull(pts_non, s_wall_no[t]["mixed_frontier"])
        g_vow = best_gain_vs_hull(pts_all_vow, s_wall_pp[t]["mixed_frontier"])
        no_ppmd_hull_gains.append(g_no)
        md.append(f"| `{t}` | {g_no:.2f}% | {g_vow:.2f}% |")
    if no_ppmd_hull_gains:
        zeros = sum(1 for g in no_ppmd_hull_gains if g <= 0.0)
        md.append(
            f"\n- **观察**：墙钟下不带 PPMd7 时，相对单一配方下凸包直线的剩余收益最多仅 **{max(no_ppmd_hull_gains):.2f}%**，且 {len(no_ppmd_hull_gains)} 棵多类混合树中有 **{zeros} 棵收益为 0.00%**——说明 Zstd+LZMA2 按类型混用看似达标的大部分“增益”其实只是填补离散单配方之间的空当（这正是独立的 [按比例混用](../20261225-mixed-by-share-neon-001/record.md) 所针对的问题）。\n"
        )

    # 7. Step 3 real sequential verification (explicit plan deviation note when skipped)
    md.append("## 7. 第 3 步实跑校验（计划偏离说明）\n")
    if real_rows:
        md.append("| 树 | 组合标签 | 实跑字节 | 实跑编码墙钟 s | 实跑编码 CPU s | 实跑解码墙钟 s | 峰值内存 MiB | 核对通过 |")
        md.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | :---: |")
        for r in real_rows:
            md.append(
                f"| `{r['tree']}` | `{r.get('combo_label', r['method'])}` | {r.get('archive_bytes')} | "
                f"{agg_time(r['encode_s']):.3f} | {agg_time(r['encode_cpu_s']):.3f} | "
                f"{agg_time(r['decode_s']):.3f} | {r.get('encode_peak_mib') or 0:.1f} | "
                f"{'是' if r.get('ok') else '否'} |"
            )
        md.append("")
    else:
        md.append(
            "**第 3 步（按类依次实跑最优组合）未执行，这是对原计划 [mixed-recipes-r0.md](../../ideas/mixed-recipes-r0.md#7-步骤) 的有意偏离（用户 2026-12-26 决定）。**\n\n"
            "理由：第 3 步仅用于核对离线计时相加与按类依次实跑的误差；无论误差大小，均无法改变第 2 步已经落定的两项判定——"
            "不含 PPMd7 时 Oracle 未过半（停），含 PPMd7 时固定规则 LOOCV 未达标（不急改格式，数据交 F7）。因此跳过第 3 步直接进入第 4 步结论归档，节省服务器时间。\n"
        )

    # 8. SVG charts
    if charts_dir is not None:
        charts_dir.mkdir(parents=True, exist_ok=True)
        for t in trees:
            all_map = by_tree_vow[t].get("all", {})
            for axis, axis_title, enc_key in (
                ("wall", "Wall-clock Encode Time", "encode_s"),
                ("cpu", "CPU Encode Time", "encode_cpu_s"),
            ):
                single_pts = [
                    (agg_time(r[enc_key]), int(r["archive_bytes"]), m)
                    for m, r in all_map.items()
                    if m not in PPMD_METHODS
                ]
                ppmd_pts = [
                    (agg_time(r[enc_key]), int(r["archive_bytes"]), m)
                    for m, r in all_map.items()
                    if m in PPMD_METHODS
                ]
                sl_no = vow_summary["slices"][f"{axis}__raw_sum__no_ppmd"]["per_tree"][t]["mixed_frontier"]
                sl_pp = vow_summary["slices"][f"{axis}__raw_sum__with_ppmd"]["per_tree"][t]["mixed_frontier"]
                render_pareto_svg(
                    t,
                    axis_title,
                    single_pts,
                    ppmd_pts,
                    [(p["time"], p["bytes"]) for p in sl_no],
                    [(p["time"], p["bytes"]) for p in sl_pp],
                    charts_dir / f"{t}_{axis}.svg",
                )
        md.append(f"## 8. Pareto 曲线图\n\n已为全部 {len(trees)} 棵树生成墙钟与 CPU 双版 SVG 图表于 `{charts_dir.as_posix()}/`（PPMd7 点与曲线按主口径计入解码自检耗时）。\n")
    else:
        md.append("## 8. Pareto 曲线图\n\n本次调用未指定 `--charts-dir`，未输出 SVG 图表。\n")

    # 9. Appendix: original raw PPMd7 timing (without verify-on-write)
    md.append("## 9. 对照附录：原口径（PPMd7 编码不计解码自检）总览\n")
    md.append("下表保留 `seedarc_ppmd7_probe encode` 原始墙钟 / CPU 耗时（不含解码自检）的完整复算结果，供与第 1 节主表对照：\n")
    md.append("| 切片（原口径） | Oracle 对非 PPMd 单配方 | Oracle 过半 | Oracle 对全部单配方 | 单用 PPMd7 胜出 | 固定规则 LOOCV |")
    md.append("| --- | ---: | :---: | ---: | ---: | :---: |")
    for key in (
        "wall__raw_sum__with_ppmd",
        "wall__adjusted_index__with_ppmd",
        "cpu__raw_sum__with_ppmd",
        "cpu__adjusted_index__with_ppmd",
    ):
        sl = raw_summary["slices"][key]
        vs_all = sum(1 for d in sl["per_tree"].values() if d["oracle_vs_all_single"]["passes"])
        loocv_pass = any(v["meets_fixed_rule_bar"] for v in sl["loocv"].values())
        md.append(
            f"| `{key}` | {sl['oracle_pass_count']} / {sl['total_trees']} | "
            f"{'是' if sl['oracle_meets_majority'] else '否'} | "
            f"{vs_all} / {sl['total_trees']} | {len(sl['standalone_ppmd_wins_trees'])} / {sl['total_trees']} | "
            f"{'是' if loocv_pass else '否'} |"
        )
    md.append("")

    text = "\n".join(md)
    out_md.parent.mkdir(parents=True, exist_ok=True)
    out_md.write_text(text, encoding="utf-8")
    return text


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate V2-F2 Markdown report and SVG Pareto charts")
    ap.add_argument("jsonl", nargs="+", type=Path, help="Step-2 schema=1 JSONL file(s)")
    ap.add_argument("--summary", type=Path, help="Optional precomputed raw summary.json")
    ap.add_argument("--real-combos", type=Path, help="Optional Step-3 real combos JSONL")
    ap.add_argument("--out-md", type=Path, required=True, help="Output Markdown report path")
    ap.add_argument("--charts-dir", type=Path, help="Optional directory to write per-tree SVG charts")
    args = ap.parse_args()

    rows: List[Dict[str, Any]] = []
    for p in args.jsonl:
        for line in p.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                rows.append(json.loads(line))

    if args.summary and args.summary.exists():
        raw_summary = json.loads(args.summary.read_text(encoding="utf-8"))
    else:
        raw_summary = compute_all_slices(rows)

    real_rows: List[Dict[str, Any]] = []
    if args.real_combos and args.real_combos.exists():
        for line in args.real_combos.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                real_rows.append(json.loads(line))

    generate_report(rows, raw_summary, real_rows=real_rows, out_md=args.out_md, charts_dir=args.charts_dir)
    print(f"Report written to {args.out_md}" + (f" (charts in {args.charts_dir})" if args.charts_dir else ""))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
