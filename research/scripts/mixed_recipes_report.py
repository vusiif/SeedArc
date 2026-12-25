# SPDX-License-Identifier: GPL-3.0-or-later
"""Report and SVG Pareto-curve generator for V2-F2 (mixed-recipes-r0).

Pure Python standard library (zero external dependencies). Reads:
  - One or more Step-2 `schema = 1` JSONL files (`raw.jsonl`)
  - Optional `summary.json` produced by `mixed_recipes_analyze.py` (computed on the fly if omitted)
  - Optional Step-3 real sequential verification JSONL (`combos_real.jsonl`)

Generates:
  - A complete Markdown report (`report.md`) covering:
      1. Executive stop/go verdict table across all 8 slices (wall/cpu x raw_sum/adjusted_index x
         no_ppmd/with_ppmd), explicitly flagging any wall vs CPU disagreement
      2. Per-tree 5-class byte breakdown and class-splitting penalty
      3. Single-recipe vs mixed Oracle headroom (both without and with PPMd7, plus standalone PPMd7)
      4. PPMd7 encode vs decode timing & memory-clamped worker audit (`jobs_reduced_by_memory`)
      5. Fixed-rule LOOCV results (majority pass rate + worst-tree <= 1% regression guard)
      6. Multi-weight `seed-score-r0` rankings (size-heavy / balanced / speed-heavy; no default chosen)
      7. Step-3 offline estimate vs real sequential measurement comparison (when provided)
  - Clean standalone SVG Pareto charts (`charts/<tree>_wall.svg`, `charts/<tree>_cpu.svg`) showing
    single-recipe frontier, mixed without-PPMd frontier, mixed with-PPMd frontier, and standalone
    PPMd7 points.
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
        f'{html.escape(tree)} — Pareto Frontier ({html.escape(axis_label)})</text>',
    ]

    # Grid & Y ticks
    for i in range(5):
        frac = i / 4.0
        yv = s_min + frac * (s_max - s_min)
        yp = pad_t + (1.0 - frac) * plot_h
        lines.append(f'<line x1="{pad_l}" y1="{yp:.1f}" x2="{width - pad_r}" y2="{yp:.1f}" stroke="#e5e7eb" stroke-width="1"/>')
        lines.append(
            f'<text x="{pad_l - 8}" y="{yp + 4:.1f}" text-anchor="end" font-family="monospace" font-size="11" fill="#4b5563">{yv:.2f}</text>'
        )

    # Grid & X ticks (log10)
    for i in range(5):
        frac = i / 4.0
        lt = log_t_min + frac * (log_t_max - log_t_min)
        tv = 10.0 ** lt
        xp = pad_l + frac * plot_w
        lines.append(f'<line x1="{xp:.1f}" y1="{pad_t}" x2="{xp:.1f}" y2="{height - pad_b}" stroke="#e5e7eb" stroke-width="1"/>')
        lines.append(
            f'<text x="{xp:.1f}" y="{height - pad_b + 16}" text-anchor="middle" font-family="monospace" font-size="11" fill="#4b5563">{tv:.2g}s</text>'
        )

    # Axes
    lines.append(f'<rect x="{pad_l}" y="{pad_t}" width="{plot_w}" height="{plot_h}" fill="none" stroke="#9ca3af" stroke-width="1"/>')
    lines.append(
        f'<text x="{pad_l + plot_w / 2:.1f}" y="{height - 26}" text-anchor="middle" font-family="system-ui, sans-serif" font-size="12" fill="#374151">{html.escape(axis_label)} (log scale, lower is faster)</text>'
    )
    lines.append(
        f'<text x="18" y="{pad_t + plot_h / 2:.1f}" text-anchor="middle" transform="rotate(-90 18 {pad_t + plot_h / 2:.1f})" font-family="system-ui, sans-serif" font-size="12" fill="#374151">Archive Size (MiB, lower is smaller)</text>'
    )

    # Curves
    single_front = [(t, s) for t, s, _ in pareto_frontier(single_pts)]
    lines.append(polyline(single_front, "#1f2937"))
    lines.append(polyline(mixed_no_ppmd, "#2563eb", "5,3"))
    lines.append(polyline(mixed_with_ppmd, "#dc2626"))

    # Points
    for t, s, m in single_pts:
        lines.append(
            f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="3.4" fill="#1f2937"><title>{html.escape(m)}: {t:.3f}s, {s} B</title></circle>'
        )
    for t, s, m in ppmd_single_pts:
        lines.append(
            f'<rect x="{sx(t) - 3.5:.1f}" y="{sy(s) - 3.5:.1f}" width="7" height="7" fill="#d97706"><title>{html.escape(m)}: {t:.3f}s, {s} B</title></rect>'
        )
    for t, s in mixed_no_ppmd:
        lines.append(f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="2.6" fill="#2563eb"/>')
    for t, s in mixed_with_ppmd:
        lines.append(f'<circle cx="{sx(t):.1f}" cy="{sy(s):.1f}" r="2.6" fill="#dc2626"/>')

    # Legend
    ly = height - 8
    legend_items = [
        ("#1f2937", "Single (Zstd/LZMA2)"),
        ("#d97706", "Single PPMd7"),
        ("#2563eb", "Mixed (no PPMd)"),
        ("#dc2626", "Mixed (+PPMd7)"),
    ]
    lx = pad_l
    for color, label in legend_items:
        lines.append(f'<rect x="{lx}" y="{ly - 9}" width="10" height="10" fill="{color}"/>')
        lines.append(f'<text x="{lx + 14}" y="{ly}" font-family="system-ui, sans-serif" font-size="11" fill="#374151">{label}</text>')
        lx += 155

    lines.append("</svg>")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def generate_report(
    rows: Sequence[Dict[str, Any]],
    summary: Dict[str, Any],
    *,
    real_rows: Sequence[Dict[str, Any]],
    out_md: Path,
    charts_dir: Optional[Path],
) -> str:
    by_tree: Dict[str, Dict[str, Dict[str, Dict[str, Any]]]] = {}
    for r in rows:
        if r.get("schema") == SCHEMA_VERSION and r.get("ok") and r["class"] != "mixed_real":
            by_tree.setdefault(r["tree"], {}).setdefault(r["class"], {})[r["method"]] = r
    trees = sorted(by_tree.keys())

    md: List[str] = []
    md.append("# V2-F2 混用配方测量汇总报告\n")
    md.append(f"- 有效测量行：{summary['rows_total'] - summary['rows_failed']} / {summary['rows_total']}（失败 {summary['rows_failed']} 行）")
    md.append(f"- 覆盖树数：{len(trees)}（{', '.join(trees)}）\n")

    # 1. Verdict overview
    md.append("## 1. 预登记停止规则总览\n")
    md.append("门槛：相对整树单一配方曲线，同时间小 ≥ 2%，或不更大却快 ≥ 20%，且过半树（`> 50%`）达标；固定规则另须通过留一树交叉验证（LOOCV）且最差一棵不劣于最佳单配方 > 1%。\n")
    md.append("| 切片（时间 / 体积 / 候选池） | Oracle 达标树 | Oracle 过半 | 固定规则 LOOCV 达标 | 单用 PPMd7 胜出树数 |")
    md.append("| --- | ---: | :---: | :---: | ---: |")
    for key, sl in summary["slices"].items():
        loocv_pass = any(v["meets_fixed_rule_bar"] for v in sl["loocv"].values())
        md.append(
            f"| `{key}` | {sl['oracle_pass_count']} / {sl['total_trees']} | "
            f"{'是' if sl['oracle_meets_majority'] else '否'} | "
            f"{'是' if loocv_pass else '否'} | {len(sl['standalone_ppmd_wins_trees'])} |"
        )
    md.append("")
    if summary.get("wall_vs_cpu_disagree_no_ppmd") or summary.get("wall_vs_cpu_disagree_with_ppmd"):
        md.append(
            "> **墙钟 vs CPU 时间结论分歧提示**：墙钟时间与 CPU 时间的过半判定不一致。"
            "按既定口径主判定以实跑墙钟为准，但须将此差异明确提交用户裁定。\n"
        )
    else:
        md.append("- 墙钟时间与 CPU 时间在 `raw_sum` 下的过半判定一致。\n")

    # 2. Per-tree 5-class breakdown & Oracle headroom (wall vs cpu, with/without PPMd)
    md.append("## 2. 逐树五类占比与 Oracle 余量（`raw_sum`）\n")
    md.append("| 树 | 原始 MiB | 五类字节占比（src/exe/str/oth/cmp） | 墙钟无 PPMd（小 / 快） | 墙钟含 PPMd（小 / 快） | CPU 含 PPMd（小 / 快） | 单用 PPMd 赢 |")
    md.append("| --- | ---: | --- | ---: | ---: | ---: | :---: |")
    s_wall_no = summary["slices"]["wall__raw_sum__no_ppmd"]["per_tree"]
    s_wall_pp = summary["slices"]["wall__raw_sum__with_ppmd"]["per_tree"]
    s_cpu_pp = summary["slices"]["cpu__raw_sum__with_ppmd"]["per_tree"]

    for t in trees:
        all_any = next(iter(by_tree[t].get("all", {}).values()), None)
        tot_in = int(all_any["input_bytes"]) if all_any else 0
        shares = []
        for cls in CLASS_ORDER:
            c_any = next(iter(by_tree[t].get(cls, {}).values()), None)
            cb = int(c_any["input_bytes"]) if c_any else 0
            shares.append(f"{(cb / tot_in * 100.0) if tot_in else 0:.0f}%")
        wn = s_wall_no[t]["oracle_vs_non_ppmd"]
        wp = s_wall_pp[t]["oracle_vs_non_ppmd"]
        cp = s_cpu_pp[t]["oracle_vs_non_ppmd"]
        sp = s_wall_pp[t].get("standalone_ppmd_vs_non_ppmd")
        sp_txt = "是" if (sp and sp["passes"]) else "否"
        md.append(
            f"| `{t}` | {fmt_mib(tot_in)} | {' / '.join(shares)} | "
            f"{wn['best_size_gain_pct']:.2f}% / {wn['best_time_gain_pct']:.1f}% | "
            f"{wp['best_size_gain_pct']:.2f}% / {wp['best_time_gain_pct']:.1f}% | "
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
        md.append("### 4.1 整树 PPMd7 编码与解码对比\n")
        md.append("| 树 | 方法 | 归档 MiB（估索引） | 编码墙钟 s | 解码墙钟 s | 编码 CPU s | 解码 CPU s | 峰值内存 MiB | 线程 / 受限 |")
        md.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |")
        for r in sorted(ppmd_rows, key=lambda x: (x["tree"], x["method"])):
            md.append(
                f"| `{r['tree']}` | `{r['method']}` | {fmt_mib(r['archive_bytes'])} | "
                f"{agg_time(r['encode_s']):.3f} | {agg_time(r['decode_s']):.3f} | "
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
        if len(clamped) > 40:
            md.append(f"\n（其余 {len(clamped) - 40} 条见原始 `raw.jsonl`。）")
    else:
        md.append("本次测量无任何条目因内存预算减少线程。\n")
    md.append("")

    # 5. LOOCV summary
    md.append("## 5. 固定规则留一树交叉验证（LOOCV，墙钟 `raw_sum`）\n")
    for label, key in (("不带 PPMd7", "wall__raw_sum__no_ppmd"), ("带 PPMd7", "wall__raw_sum__with_ppmd")):
        md.append(f"### 5.1 {label}\n")
        loocv = summary["slices"][key]["loocv"]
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

    # 6. Multi-weight seed-score-r0 reference rankings (whole-tree single methods)
    md.append("## 6. 多组参考权重下的 `seed-score-r0` 单一配方平均排名（不预设默认权重）\n")
    all_methods = sorted({m for t in trees for m in by_tree[t].get("all", {}).keys()})
    if all_methods:
        md.append("| 权重组 | 第 1 名 | 第 2 名 | 第 3 名 |")
        md.append("| --- | --- | --- | --- |")
        for plabel, a, b in SCORE_PRESETS:
            scored: List[Tuple[float, str]] = []
            for m in all_methods:
                vals = []
                for t in trees:
                    r = by_tree[t].get("all", {}).get(m)
                    if r is None:
                        continue
                    best_t = min(
                        log_score(int(x["archive_bytes"]), agg_time(x["encode_s"]), agg_time(x["decode_s"]), a, b)
                        for x in by_tree[t]["all"].values()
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

    # 7. Step 3 offline estimate vs real sequential measurement (if provided)
    if real_rows:
        md.append("## 7. 第 3 步实跑校验（离线估算 vs 按类依次实跑）\n")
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

    # Generate SVG charts per tree (both wall and cpu)
    if charts_dir is not None:
        charts_dir.mkdir(parents=True, exist_ok=True)
        for t in trees:
            all_map = by_tree[t].get("all", {})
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
                sl_no = summary["slices"][f"{axis}__raw_sum__no_ppmd"]["per_tree"][t]["mixed_frontier"]
                sl_pp = summary["slices"][f"{axis}__raw_sum__with_ppmd"]["per_tree"][t]["mixed_frontier"]
                render_pareto_svg(
                    t,
                    axis_title,
                    single_pts,
                    ppmd_pts,
                    [(p["time"], p["bytes"]) for p in sl_no],
                    [(p["time"], p["bytes"]) for p in sl_pp],
                    charts_dir / f"{t}_{axis}.svg",
                )
        md.append(f"## 8. Pareto 曲线图\n\n已为全部 {len(trees)} 棵树生成墙钟与 CPU 双版 SVG 图表于 `{charts_dir.as_posix()}/`。\n")

    text = "\n".join(md)
    out_md.parent.mkdir(parents=True, exist_ok=True)
    out_md.write_text(text, encoding="utf-8")
    return text


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate V2-F2 Markdown report and SVG Pareto charts")
    ap.add_argument("jsonl", nargs="+", type=Path, help="Step-2 schema=1 JSONL file(s)")
    ap.add_argument("--summary", type=Path, help="Optional precomputed summary.json")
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
        summary = json.loads(args.summary.read_text(encoding="utf-8"))
    else:
        bad = [r for r in rows if not r.get("ok")]
        slices = {}
        for ta in ("wall", "cpu"):
            for sm in ("raw_sum", "adjusted_index"):
                for inc in (False, True):
                    slices[f"{ta}__{sm}__{'with_ppmd' if inc else 'no_ppmd'}"] = analyze_dataset(
                        rows, time_axis=ta, size_mode=sm, include_ppmd=inc
                    )
        summary = {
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

    real_rows: List[Dict[str, Any]] = []
    if args.real_combos and args.real_combos.exists():
        for line in args.real_combos.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                real_rows.append(json.loads(line))

    generate_report(rows, summary, real_rows=real_rows, out_md=args.out_md, charts_dir=args.charts_dir)
    print(f"Report written to {args.out_md}" + (f" (charts in {args.charts_dir})" if args.charts_dir else ""))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
