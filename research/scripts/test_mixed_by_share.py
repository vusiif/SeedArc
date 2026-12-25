# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit and live-archive tests for mixed-by-share-r0 scripts."""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from mixed_by_share_analyze import (  # noqa: E402
    evaluate_share_mixing,
    evaluate_single_recipe_gaps,
)
from mixed_by_share_frames import (  # noqa: E402
    assert_same_framing,
    frame_uses_b,
    read_sarc2_frames,
    simulate_share_mix,
)


class TestMixedByShare(unittest.TestCase):
    def test_frame_selection_formula(self) -> None:
        # Exact floor((i+1)*p) > floor(i*p) over 8 frames
        p14 = [frame_uses_b(i, Fraction(1, 4)) for i in range(8)]
        p12 = [frame_uses_b(i, Fraction(1, 2)) for i in range(8)]
        p34 = [frame_uses_b(i, Fraction(3, 4)) for i in range(8)]
        self.assertEqual(p14, [False, False, False, True, False, False, False, True])
        self.assertEqual(p12, [False, True, False, True, False, True, False, True])
        self.assertEqual(p34, [False, True, True, True, False, True, True, True])
        self.assertEqual(sum(p14), 2)
        self.assertEqual(sum(p12), 4)
        self.assertEqual(sum(p34), 6)

    def test_framing_mismatch_rejected(self) -> None:
        a = {"archive_bytes": 1000, "index_bytes": 200, "frames": [{"raw": 500, "stored": 400, "group": 0}, {"raw": 500, "stored": 400, "group": 0}]}
        b = {"archive_bytes": 900, "index_bytes": 200, "frames": [{"raw": 600, "stored": 350, "group": 0}, {"raw": 400, "stored": 350, "group": 0}]}
        with self.assertRaises(ValueError):
            assert_same_framing(a, b)

    def test_criterion_1_single_recipe_gaps(self) -> None:
        # Gap 1 filled (time <= 1.5x, size drop <= 3%); Gap 2 NOT filled (size drop 5% > 3%)
        def row(m: str, bytes_: int, wall: float) -> dict:
            return {"tree": "t1", "class": "all", "method": m, "archive_bytes": bytes_, "encode_s": [wall], "encode_cpu_s": [wall * 2], "ok": True}

        rows = [
            row("z12", 10000, 10.0),
            row("z13", 9900, 14.0),   # 1.4x, -1.0% -> ok
            row("z14", 9800, 20.0),   # 1.43x, -1.01% -> ok
            row("z15", 9700, 29.0),   # 1.45x, -1.02% -> ok
            row("l1", 9500, 32.0),    # 1.10x, -2.06% -> ok
            row("l5", 9000, 38.0),    # 1.19x, -5.26% -> FAIL (> 3%!)
        ]
        res = evaluate_single_recipe_gaps(
            rows, gap1_methods=["z12", "z13", "z14", "z15"], gap2_methods=["z15", "l1", "l5"]
        )
        self.assertTrue(res["gap1"]["filled"])
        self.assertFalse(res["gap2"]["filled"])
        self.assertFalse(res["criterion_1_single_sufficient"])

    def test_criterion_2_small_tree_excluded_and_dominance(self) -> None:
        # 8-frame tree passes both linear and non-dominance; 4-frame tree is excluded from judgment.
        def mk_info(nframes: int, per_stored: int) -> dict:
            idx = 400
            frames = [{"index": i, "raw": 32 << 20, "stored": per_stored, "group": 0} for i in range(nframes)]
            return {"archive_bytes": nframes * per_stored + idx, "index_bytes": idx, "frame_count": nframes, "frames": frames}

        frames_db = {
            "big8": {"A": mk_info(8, 1000), "B": mk_info(8, 800)},
            "small4": {"A": mk_info(4, 1000), "B": mk_info(4, 800)},
        }
        single_rows = [
            {"tree": "big8", "class": "all", "method": "A", "archive_bytes": 8400, "encode_cpu_s": [10.0], "ok": True},
            {"tree": "big8", "class": "all", "method": "B", "archive_bytes": 6800, "encode_cpu_s": [30.0], "ok": True},
            {"tree": "small4", "class": "all", "method": "A", "archive_bytes": 4400, "encode_cpu_s": [5.0], "ok": True},
            {"tree": "small4", "class": "all", "method": "B", "archive_bytes": 3600, "encode_cpu_s": [15.0], "ok": True},
        ]
        res = evaluate_share_mixing(frames_db, single_rows, pairs=[("AB", "A", "B")])
        self.assertEqual(res["judged_case_count"], 3)
        self.assertEqual(res["excluded_small_case_count"], 3)
        self.assertTrue(res["criterion_2_no_loss_ok"])
        self.assertEqual(res["non_dominated_fraction"], 1.0)

    def test_real_sarc2_multiframe_reader(self) -> None:
        seedarc = (SCRIPT_DIR.parent.parent.parent / "SeedArc-v2" / "build" / "msvc-vs2026-release" / "cli" / "Release" / "seedarc.exe")
        if not seedarc.exists():
            self.skipTest(f"local seedarc.exe not present at {seedarc}")
        with tempfile.TemporaryDirectory(prefix="seedarc-share-test-") as td:
            tmp = Path(td)
            src = tmp / "tree"
            src.mkdir()
            # Create ~3.5 MiB across 4 files and pack with /block-1MiB so we get >= 3 frames quickly
            for i in range(4):
                (src / f"part_{i}.txt").write_bytes((f"block {i} line " + "abcdef0123456789 " * 30 + "\n").encode() * 1800)
            a_path = tmp / "a.sarc"
            b_path = tmp / "b.sarc"
            for r, out in (
                ("solid/zstd-9/g1-r0/frame-32MiB/block-1MiB/dedup/x86", a_path),
                ("solid/lzma2-5-sdk/g1-r0/frame-32MiB/block-1MiB/dedup/x86", b_path),
            ):
                subprocess.run(
                    [str(seedarc), "compress", str(src), "-o", str(out), "--format", "sarc2", "--front-tables", "off", "--recipe", r],
                    check=True, capture_output=True,
                )
            ia = read_sarc2_frames(a_path)
            ib = read_sarc2_frames(b_path)
            desc_a = json.loads(subprocess.check_output([str(seedarc), "describe", str(a_path)], text=True))
            self.assertEqual(ia["frame_count"], desc_a["frames"])
            self.assertEqual(ia["archive_bytes"], desc_a["archive_bytes"])
            self.assertGreaterEqual(ia["frame_count"], 3)
            assert_same_framing(ia, ib)
            sims = simulate_share_mix(ia, ib, cpu_time_a=1.0, cpu_time_b=5.0)
            self.assertEqual(len(sims), 3)


if __name__ == "__main__":
    unittest.main()
