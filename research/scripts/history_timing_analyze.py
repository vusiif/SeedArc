#!/usr/bin/env python3
"""Analyze raw_timing.jsonl produced by history_timing.py and evaluate Step 3 (<= 2.0x) gate."""

from __future__ import annotations

import argparse
import json
import pathlib
from typing import Dict, List, Optional, Tuple


def fmt_s(v: Optional[float]) -> str:
    return "—" if v is None else f"{v:.3f} s"


def fmt_ratio(num: Optional[float], den: Optional[float]) -> str:
    if num is None or den is None or den <= 0:
        return "—"
    return f"{num / den:.2f}×"


def fmt_mib(v: Optional[float]) -> str:
    return "—" if v is None else f"{v:.0f} MiB"


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze V2-F1 Step 3 timing raw_timing.jsonl")
    ap.add_argument("raw_jsonl", type=pathlib.Path)
    ap.add_argument("--out-md", type=pathlib.Path, default=None)
    args = ap.parse_args()

    rows = [json.loads(l) for l in args.raw_jsonl.read_text(encoding="utf-8").splitlines() if l.strip()]
    ops: Dict[Tuple[str, str, str], dict] = {}
    setups: Dict[Tuple[str, str], dict] = {}
    failures: List[str] = []

    for r in rows:
        k = r.get("kind")
        if k == "setup_summary":
            setups[(r["dataset"], r["tier"])] = r
        elif k == "timing_op":
            ops[(r["dataset"], r["tier"], r["op"])] = r
            if r.get("verify_ok") is False:
                failures.append(f"verify failed: {r['dataset']}/{r['tier']}/{r['op']}: {r.get('note')}")

    lines: List[str] = []
    lines.append("# V2-F1 耗时与峰值内存汇总（由 `history_timing_analyze.py` 生成）\n")
    lines.append(f"- 校验失败数：**{len(failures)}**")
    for f in failures:
        lines.append(f"  - FAIL: {f}")
    lines.append("")

    # 1. Primary gate: latest snapshot extraction (default recheck ON)
    lines.append("## 1. 主判定：取回最新快照耗时（默认重读校验开启，门槛 `<= 2.0×`）\n")
    lines.append("| 数据集 | 档位 | `A_last` 解压 | `B_latest`（按路径取最新） | `B_latest / A` | `B_all`（整包上界） | `B_all / A` | 峰值内存 A / B_latest / B_all |")
    lines.append("| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |")
    for ds in ("S1", "S2", "S3"):
        for tier in ("fastest", "medium"):
            a = ops.get((ds, tier, "extract_a_last"))
            bl = ops.get((ds, tier, "extract_b_latest_paths"))
            ba = ops.get((ds, tier, "extract_b_all"))
            if not a:
                continue
            as_ = a["median_s"]
            bls = bl["median_s"] if bl else None
            bas = ba["median_s"] if ba else None
            m_str = f"{fmt_mib(a['max_peak_mib'])} / {fmt_mib(bl['max_peak_mib'] if bl else None)} / {fmt_mib(ba['max_peak_mib'] if ba else None)}"
            lines.append(
                f"| {ds} | {tier} | {fmt_s(as_)} | {fmt_s(bls)} | **{fmt_ratio(bls, as_)}** | "
                f"{fmt_s(bas)} | {fmt_ratio(bas, as_)} | {m_str} |"
            )
    lines.append("")

    # 2. --no-recheck extraction comparison
    lines.append("## 2. 跳过落盘重读（`--no-recheck`）对比\n")
    lines.append("| 数据集 | 档位 | `A_last` | `B_latest` | `B_latest / A` | `B_all` | `B_all / A` |")
    lines.append("| --- | --- | ---: | ---: | ---: | ---: | ---: |")
    for ds in ("S1", "S2", "S3"):
        for tier in ("fastest", "medium"):
            a = ops.get((ds, tier, "extract_a_last_norecheck"))
            bl = ops.get((ds, tier, "extract_b_latest_paths_norecheck"))
            ba = ops.get((ds, tier, "extract_b_all_norecheck"))
            if not a:
                continue
            as_ = a["median_s"]
            bls = bl["median_s"] if bl else None
            bas = ba["median_s"] if ba else None
            lines.append(
                f"| {ds} | {tier} | {fmt_s(as_)} | {fmt_s(bls)} | {fmt_ratio(bls, as_)} | "
                f"{fmt_s(bas)} | {fmt_ratio(bas, as_)} |"
            )
    lines.append("")

    # 3. Mid-snapshot extraction + incremental append + verify/list/describe
    lines.append("## 3. 中间快照取回、末次增量续写与其他操作耗时\n")
    lines.append("| 数据集 | 档位 | `A_mid` / `B_mid` | `A_last` 全压 / `B` 末步续写 | `verify` A / B | `list` A / B | `describe` A / B |")
    lines.append("| --- | --- | --- | --- | --- | --- | --- |")
    for ds in ("S1", "S2", "S3"):
        for tier in ("fastest", "medium"):
            if (ds, tier) not in setups:
                continue
            def g(name: str) -> Optional[float]:
                rec = ops.get((ds, tier, name))
                return rec["median_s"] if rec else None
            lines.append(
                f"| {ds} | {tier} | {fmt_s(g('extract_a_mid'))} / {fmt_s(g('extract_b_mid_paths'))} ({fmt_ratio(g('extract_b_mid_paths'), g('extract_a_mid'))}) | "
                f"{fmt_s(g('compress_a_last'))} / {fmt_s(g('append_b_last'))} ({fmt_ratio(g('append_b_last'), g('compress_a_last'))}) | "
                f"{fmt_s(g('verify_a_last'))} / {fmt_s(g('verify_b'))} | "
                f"{fmt_s(g('list_a_last'))} / {fmt_s(g('list_b'))} | "
                f"{fmt_s(g('describe_a_last'))} / {fmt_s(g('describe_b'))} |"
            )
    lines.append("")

    # 4. Locked gate check
    lines.append("## 4. 锁定门槛核对（S1 / S2，门槛 `<= 2.0×`）\n")
    for tier in ("fastest", "medium"):
        for ds in ("S1", "S2"):
            a = ops.get((ds, tier, "extract_a_last"))
            bl = ops.get((ds, tier, "extract_b_latest_paths"))
            ba = ops.get((ds, tier, "extract_b_all"))
            if not a:
                continue
            as_ = a["median_s"]
            if bl and bl["median_s"] is not None:
                r = bl["median_s"] / as_
                v = "通过" if r <= 2.0 else "超过 2.0×（需提醒整理或调整做法）"
                lines.append(f"- `{ds}` / `{tier}`：`B_latest / A_last` = **{r:.2f}×** → **{v}**（整包上界 `B_all / A_last` = {fmt_ratio(ba['median_s'] if ba else None, as_)}）")
            elif ba and ba["median_s"] is not None:
                r = ba["median_s"] / as_
                lines.append(f"- `{ds}` / `{tier}`：`B_latest` 因命令行长度上限跳过；整包上界 `B_all / A_last` = **{r:.2f}×**")

    report = "\n".join(lines) + "\n"
    if args.out_md:
        args.out_md.parent.mkdir(parents=True, exist_ok=True)
        args.out_md.write_text(report, encoding="utf-8", newline="\n")
    print(report)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
