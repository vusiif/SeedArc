# SPDX-License-Identifier: GPL-3.0-or-later
"""Deterministic unit tests for V2-F2 classification, analyzer stop rules, LOOCV guards,
wall-vs-CPU disagreement detection, and report/SVG generation.
"""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, Dict, List

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from mixed_recipes_analyze import (  # noqa: E402
    analyze_dataset,
    evaluate_vs_single_frontier,
    pareto_frontier,
)
from mixed_recipes_common import SCHEMA_VERSION, classify_path  # noqa: E402
from mixed_recipes_report import generate_report  # noqa: E402


def make_row(
    tree: str,
    cls: str,
    method: str,
    *,
    archive_bytes: int,
    index_bytes: int = 500,
    wall: float = 10.0,
    cpu: float = 20.0,
    dec_wall: float = 1.0,
    dec_cpu: float = 2.0,
    input_bytes: int = 1_000_000,
    jobs: int = 4,
    limited_by: str = "cores",
) -> Dict[str, Any]:
    return {
        "schema": SCHEMA_VERSION,
        "run_id": "unit-test",
        "tree": tree,
        "class": cls,
        "files": 10,
        "input_bytes": input_bytes,
        "list_sha256": "0" * 64,
        "method": method,
        "method_version": "test",
        "format": "ppmd7-probe" if method.startswith("ppmd7-") else "sarc2",
        "front_tables": False,
        "archive_bytes": archive_bytes,
        "index_bytes": index_bytes,
        "index_bytes_estimated": method.startswith("ppmd7-"),
        "encode_s": [wall, wall * 1.02],
        "decode_s": [dec_wall, dec_wall * 1.01],
        "encode_cpu_s": [cpu, cpu * 1.01],
        "decode_cpu_s": [dec_cpu, dec_cpu * 1.01],
        "encode_peak_mib": 128.0,
        "decode_peak_mib": 64.0,
        "jobs": jobs,
        "jobs_requested": "auto",
        "jobs_limited_by": limited_by,
        "jobs_reduced_by_memory": limited_by in ("memory", "memory_over_budget"),
        "machine": "test-host",
        "ok": True,
    }


class TestMixedRecipesAnalyze(unittest.TestCase):
    def test_classification_rules(self) -> None:
        self.assertEqual(classify_path("src/main.cpp"), "source_text")
        self.assertEqual(classify_path("Makefile"), "source_text")
        self.assertEqual(classify_path("lib/foo.ts"), "source_text")  # TypeScript, NOT video .ts
        self.assertEqual(classify_path("bin/app.exe"), "executable_lib")
        self.assertEqual(classify_path("rust/libcore.rlib"), "executable_lib")
        self.assertEqual(classify_path("db/data.sqlite"), "structured")
        self.assertEqual(classify_path("db/cities500.tsv"), "structured")
        self.assertEqual(classify_path("archive/a.tar.gz"), "compressed")
        self.assertEqual(classify_path("docs/book.epub"), "compressed")
        self.assertEqual(classify_path("silesia/nci"), "other_compressible")

    def test_stop_rule_exact_boundaries(self) -> None:
        single = pareto_frontier([(10.0, 10000, "m_single")])
        # 1.99% smaller (9801 vs 10000) -> FAIL
        ev_fail_size = evaluate_vs_single_frontier(single, [(10.0, 9801, {})])
        self.assertFalse(ev_fail_size["passes"])
        # 2.00% smaller (9800 vs 10000) at <= time -> PASS
        ev_pass_size = evaluate_vs_single_frontier(single, [(10.0, 9800, {})])
        self.assertTrue(ev_pass_size["passes"])
        # 19.9% faster (8.01 vs 10.0) at <= size -> FAIL
        ev_fail_time = evaluate_vs_single_frontier(single, [(8.01, 10000, {})])
        self.assertFalse(ev_fail_time["passes"])
        # 20.0% faster (8.00 vs 10.0) at <= size -> PASS
        ev_pass_time = evaluate_vs_single_frontier(single, [(8.00, 10000, {})])
        self.assertTrue(ev_pass_time["passes"])
        # Faster but slightly larger (10001 > 10000) -> FAIL
        ev_fail_larger = evaluate_vs_single_frontier(single, [(5.00, 10001, {})])
        self.assertFalse(ev_fail_larger["passes"])

    def test_wall_vs_cpu_disagreement_and_adjusted_index(self) -> None:
        # Construct 3 trees where per-class splitting hurts wall time (e.g. underfilled threads)
        # so wall fails, while CPU time passes >= 20% faster at <= size!
        rows: List[Dict[str, Any]] = []
        m_fast = "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86"
        m_slow = "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86"
        for t in ("t1", "t2", "t3"):
            rows.append(make_row(t, "all", m_fast, archive_bytes=120000, index_bytes=1000, wall=4.0, cpu=16.0))
            rows.append(make_row(t, "all", m_slow, archive_bytes=100000, index_bytes=1000, wall=10.0, cpu=40.0))
            # Source benefits from slow; exe gets same size with fast!
            # Wall sum: 6.0 + 5.0 = 11.0s (> 10.0s, fails wall); CPU sum: 12.0 + 8.0 = 20.0s (50% faster than 40s, passes CPU!)
            rows.append(make_row(t, "source_text", m_fast, archive_bytes=70000, index_bytes=1000, wall=2.0, cpu=8.0))
            rows.append(make_row(t, "source_text", m_slow, archive_bytes=50000, index_bytes=1000, wall=6.0, cpu=12.0))
            rows.append(make_row(t, "executable_lib", m_fast, archive_bytes=50000, index_bytes=1000, wall=5.0, cpu=8.0))
            rows.append(make_row(t, "executable_lib", m_slow, archive_bytes=50000, index_bytes=1000, wall=8.0, cpu=28.0))

        sl_wall = analyze_dataset(rows, time_axis="wall", size_mode="raw_sum", include_ppmd=False)
        sl_cpu = analyze_dataset(rows, time_axis="cpu", size_mode="raw_sum", include_ppmd=False)
        self.assertFalse(sl_wall["oracle_meets_majority"])
        self.assertTrue(sl_cpu["oracle_meets_majority"])

        # Check adjusted_index deducts 1000 B extra index (raw 100000 -> adjusted 99000)
        sl_cpu_adj = analyze_dataset(rows, time_axis="cpu", size_mode="adjusted_index", include_ppmd=False)
        adj_bytes = [p["bytes"] for p in sl_cpu_adj["per_tree"]["t1"]["mixed_frontier"]]
        self.assertIn(99000, adj_bytes)

    def test_standalone_ppmd_attribution_and_loocv_worst_guard(self) -> None:
        rows: List[Dict[str, Any]] = []
        m_z = "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86"
        m_p = "ppmd7-o6-64MiB/frame-32MiB"
        # t1 & t2: PPMd wins by 10% alone AND mixed; t3: mixing with PPMd on source regresses 5% (> 1% worst guard!)
        for t in ("t1", "t2"):
            rows.append(make_row(t, "all", m_z, archive_bytes=100000, wall=10.0, cpu=10.0))
            rows.append(make_row(t, "all", m_p, archive_bytes=90000, wall=10.0, cpu=10.0))
            rows.append(make_row(t, "source_text", m_z, archive_bytes=60000, wall=5.0, cpu=5.0))
            rows.append(make_row(t, "source_text", m_p, archive_bytes=50000, wall=5.0, cpu=5.0))
            rows.append(make_row(t, "executable_lib", m_z, archive_bytes=40000, wall=5.0, cpu=5.0))

        rows.append(make_row("t3", "all", m_z, archive_bytes=100000, wall=10.0, cpu=10.0))
        rows.append(make_row("t3", "all", m_p, archive_bytes=110000, wall=10.0, cpu=10.0))
        rows.append(make_row("t3", "source_text", m_z, archive_bytes=60000, wall=5.0, cpu=5.0))
        rows.append(make_row("t3", "source_text", m_p, archive_bytes=65000, wall=5.0, cpu=5.0))
        rows.append(make_row("t3", "executable_lib", m_z, archive_bytes=40000, wall=5.0, cpu=5.0))

        sl = analyze_dataset(rows, time_axis="wall", size_mode="raw_sum", include_ppmd=True)
        # Standalone PPMd wins on t1, t2 (2/3)
        self.assertEqual(sorted(sl["standalone_ppmd_wins_trees"]), ["t1", "t2"])
        # LOOCV: when t3 is held out, training on (t1, t2) picks PPMd on source_text, which is
        # 105000 / 100000 = 1.05x (> 1.01 worst guard) on t3 -> meets_fixed_rule_bar MUST be False!
        self.assertGreater(sl["loocv"]["size_focused"]["worst_size_ratio"], 1.01)
        self.assertFalse(sl["loocv"]["size_focused"]["meets_fixed_rule_bar"])

    def test_report_and_svg_generation(self) -> None:
        rows = [
            make_row("t1", "all", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86", archive_bytes=120000, wall=2.0, cpu=4.0),
            make_row("t1", "all", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86", archive_bytes=95000, wall=12.0, cpu=24.0, limited_by="memory", jobs=1),
            make_row("t1", "all", "ppmd7-o6-64MiB/frame-32MiB", archive_bytes=92000, wall=10.0, cpu=20.0, dec_wall=9.5, dec_cpu=19.0),
            make_row("t1", "source_text", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86", archive_bytes=60000, wall=1.0, cpu=2.0),
            make_row("t1", "source_text", "ppmd7-o6-64MiB/frame-32MiB", archive_bytes=45000, wall=4.0, cpu=8.0, dec_wall=4.0, dec_cpu=8.0),
            make_row("t1", "executable_lib", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86", archive_bytes=45000, wall=1.0, cpu=2.0),
        ]
        slices = {}
        for ta in ("wall", "cpu"):
            for sm in ("raw_sum", "adjusted_index"):
                for inc in (False, True):
                    slices[f"{ta}__{sm}__{'with_ppmd' if inc else 'no_ppmd'}"] = analyze_dataset(
                        rows, time_axis=ta, size_mode=sm, include_ppmd=inc
                    )
        summary = {
            "rows_total": len(rows),
            "rows_failed": 0,
            "wall_vs_cpu_disagree_no_ppmd": False,
            "wall_vs_cpu_disagree_with_ppmd": False,
            "slices": slices,
        }
        with tempfile.TemporaryDirectory() as td:
            out_md = Path(td) / "report.md"
            charts = Path(td) / "charts"
            text = generate_report(rows, summary, real_rows=[], out_md=out_md, charts_dir=charts)
            self.assertIn("内存预算导致降线程记录（共 1 条）", text)
            self.assertIn("整树 PPMd7 编码、解码及含自检总耗时对比", text)
            self.assertIn("### 5.1 不带 PPMd7", text)
            self.assertIn("### 5.2 带 PPMd7", text)
            self.assertIn("## 7. 第 3 步实跑校验", text)
            self.assertIn("## 9. 对照附录", text)
            self.assertTrue((charts / "t1_wall.svg").exists())
            self.assertTrue((charts / "t1_cpu.svg").exists())
            self.assertIn("<svg", (charts / "t1_wall.svg").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
