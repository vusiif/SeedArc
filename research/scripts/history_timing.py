#!/usr/bin/env python3
"""Timing and peak-memory benchmark for V2-F1 Step 3 (archive-history-r0).

Designed for exclusive Linux runs (e.g. India server, Python 3.12+, --jobs 4),
and also supports Windows for local --smoke verification.

Measures (under --format sarc2 --front-tables off, explicit --tier on every append):
  Primary gate (latest snapshot extraction):
    - extract_a_last:           seedarc extract A_last.sarc
    - extract_b_latest_paths:   seedarc extract B.sarc -- <exact live paths of s_last>
    - extract_b_all:            seedarc extract B.sarc (all 21 generations; upper bound)
    (each measured with default recheck AND with --no-recheck)
  Mid-history snapshot extraction (s11 / middle snapshot):
    - extract_a_mid vs extract_b_mid_paths
  Operational comparisons (informational, no pass/fail gate):
    - compress_a_last vs append_b_last (incremental --in-place append of last snapshot)
    - verify_a_last vs verify_b
    - list_a_last vs list_b
    - describe_a_last vs describe_b

Uses alternating round order (A, B, A, B, ...) after a warm-up pass and records
every round's wall-clock seconds and peak RSS (Linux os.wait4 ru_maxrss) / peak
working set (Windows psapi). Pure Python 3.12+ stdlib.
"""

from __future__ import annotations

import argparse
import ctypes
import datetime
import hashlib
import json
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Dict, List, Optional, Tuple

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from history_datasets import (  # noqa: E402
    BASE_COMMIT,
    S3_SEED,
    GitBlobReader,
    S3Generator,
    SnapshotMeta,
    StepDiff,
    compute_step_diffs,
    export_git_files,
    load_git_snapshots,
)


if os.name == "nt":
    from ctypes import wintypes

    class _MemCounters(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
            (n, ctypes.c_size_t)
            for n in ("peak", "now", "a", "b", "c", "d", "pagefile", "peak_pagefile")
        ]

    _get_proc_mem = ctypes.WinDLL("psapi").GetProcessMemoryInfo
    _get_proc_mem.argtypes = [wintypes.HANDLE, ctypes.POINTER(_MemCounters), wintypes.DWORD]


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def run_timed(cmd: List[str], *, low_priority: bool = False) -> Tuple[int, float, float, str]:
    """Run command, returning (exit_code, wall_seconds, peak_mib, stderr_tail)."""
    kwargs: dict = {}
    if os.name == "nt" and low_priority:
        kwargs["creationflags"] = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)

    with tempfile.TemporaryFile() as err_f:
        t0 = time.perf_counter()
        p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=err_f, **kwargs)
        if os.name != "nt":
            _, status, usage = os.wait4(p.pid, 0)
            rc = os.waitstatus_to_exitcode(status)
            peak_bytes = usage.ru_maxrss * 1024  # Linux ru_maxrss is in KiB
        else:
            rc = p.wait()
            c = _MemCounters()
            c.cb = ctypes.sizeof(c)
            _get_proc_mem(int(p._handle), ctypes.byref(c), c.cb)
            peak_bytes = int(c.peak)
        secs = time.perf_counter() - t0
        err_f.seek(0)
        err_txt = err_f.read().decode("utf-8", "replace")[-2000:]
    return rc, secs, peak_bytes / (1024 * 1024), err_txt


def run_checked(cmd: List[str], *, low_priority: bool = False) -> Tuple[float, float]:
    rc, secs, peak_mib, err = run_timed(cmd, low_priority=low_priority)
    if rc != 0:
        raise RuntimeError(f"Command failed (rc={rc}): {cmd[:8]} ...\n{err}")
    return secs, peak_mib


def compute_logical_archive_paths(
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    target_idx0: int,
) -> Dict[str, str]:
    """Map each logical path alive at snapshots[target_idx0] -> its archive path inside B.sarc."""
    mapping: Dict[str, str] = {}
    # Step 1 (s01) is at archive root
    for rel in snapshots[0].files:
        mapping[rel] = rel
    for i in range(1, target_idx0 + 1):
        d = diffs[i]
        for dp in d.deleted:
            mapping.pop(dp, None)
        for p in d.added:
            mapping[p] = f"{d.label}/{p}"
        for p in d.modified:
            mapping[p] = f"{d.label}/{p}"
    expected = set(snapshots[target_idx0].files.keys())
    if set(mapping.keys()) != expected:
        raise RuntimeError(f"Logical path map mismatch at step {target_idx0 + 1}")
    return mapping


def can_pass_argv(cmd_prefix: List[str], extra_paths: List[str]) -> bool:
    """Guard against OS command-line length limits (Windows 32 KiB, Linux ~1.5 MiB safe)."""
    if os.name == "nt":
        total_chars = sum(len(x) + 3 for x in cmd_prefix) + sum(len(x) + 3 for x in extra_paths)
        return total_chars < 28000
    total_bytes = sum(len(x.encode("utf-8")) + 1 for x in cmd_prefix) + sum(
        len(x.encode("utf-8")) + 1 for x in extra_paths
    )
    return total_bytes < 1_500_000


def verify_extracted_snapshot(
    extract_dir: pathlib.Path,
    snap: SnapshotMeta,
    logical_to_arc: Optional[Dict[str, str]] = None,
) -> Tuple[bool, str]:
    """Verify every file in snap exists in extract_dir with exact SHA-256."""
    actual: Dict[str, pathlib.Path] = {}
    if logical_to_arc is None:
        for p in extract_dir.rglob("*"):
            if p.is_file():
                actual[p.relative_to(extract_dir).as_posix()] = p
    else:
        arc_to_logical = {v: k for k, v in logical_to_arc.items()}
        for p in extract_dir.rglob("*"):
            if p.is_file():
                rel = p.relative_to(extract_dir).as_posix()
                log = arc_to_logical.get(rel)
                if log is None:
                    return False, f"unexpected extracted path: {rel}"
                actual[log] = p

    if set(actual.keys()) != set(snap.files.keys()):
        return (
            False,
            f"path set mismatch: expected={len(snap.files)}, actual={len(actual)}",
        )
    for rel, entry in snap.files.items():
        if sha256_file(actual[rel]) != entry.sha256:
            return False, f"sha256 mismatch on {rel}"
    return True, f"ok ({len(snap.files)} files)"


class JsonlWriter:
    def __init__(self, path: pathlib.Path) -> None:
        self.path = path
        self.path.parent.mkdir(parents=True, exist_ok=True)

    def write(self, obj: dict) -> None:
        with self.path.open("a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(obj, ensure_ascii=False) + "\n")


def stage_snapshot_dir(
    dataset: str,
    snap: SnapshotMeta,
    dest: pathlib.Path,
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
) -> pathlib.Path:
    if dataset == "S3":
        assert s3_gen is not None
        return s3_gen.snapshot_dir(snap.index)
    assert reader is not None
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True, exist_ok=True)
    export_git_files(reader, snap, snap.files.keys(), dest)
    return dest


def stage_subset_dir(
    dataset: str,
    snap: SnapshotMeta,
    rels: List[str],
    dest: pathlib.Path,
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
) -> None:
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True, exist_ok=True)
    if dataset == "S3":
        assert s3_gen is not None
        src_root = s3_gen.snapshot_dir(snap.index)
        for rel in rels:
            dst = dest / pathlib.PurePosixPath(rel)
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_root / pathlib.PurePosixPath(rel), dst)
    else:
        assert reader is not None
        export_git_files(reader, snap, rels, dest)


def measure_dataset_tier(
    *,
    writer: JsonlWriter,
    seedarc_exe: pathlib.Path,
    work_dir: pathlib.Path,
    dataset: str,
    tier: str,
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
    jobs: int,
    rounds: int,
    warmup: int,
    low_priority: bool,
) -> None:
    dt_work = work_dir / f"{dataset}_{tier}"
    if dt_work.exists():
        shutil.rmtree(dt_work)
    dt_work.mkdir(parents=True, exist_ok=True)

    mid_idx0 = len(snapshots) // 2  # s11 for 21 snaps (index 10), s03 for 5 snaps
    last_idx0 = len(snapshots) - 1

    # 1. Prepare ground-truth directories for s_mid, s_last, and delta_last
    mid_dir = stage_snapshot_dir(dataset, snapshots[mid_idx0], dt_work / "src_mid", reader, s3_gen)
    last_dir = stage_snapshot_dir(dataset, snapshots[last_idx0], dt_work / "src_last", reader, s3_gen)
    last_changed = sorted(diffs[last_idx0].added + diffs[last_idx0].modified)
    delta_last_dir = dt_work / "src_delta_last"
    if last_changed:
        stage_subset_dir(dataset, snapshots[last_idx0], last_changed, delta_last_dir, reader, s3_gen)

    # 2. Build archives (untimed setup): A_mid, A_last, B_prev (up to s_{N-1}), B_full (all N)
    a_mid = dt_work / "a_mid.sarc"
    a_last = dt_work / "a_last.sarc"
    b_prev = dt_work / "b_prev.sarc"
    b_full = dt_work / "b_full.sarc"

    run_checked(
        [str(seedarc_exe), "compress", str(mid_dir), "-o", str(a_mid), "--format", "sarc2", "--tier", tier, "--front-tables", "off", "--jobs", str(jobs)],
        low_priority=low_priority,
    )
    run_checked(
        [str(seedarc_exe), "compress", str(last_dir), "-o", str(a_last), "--format", "sarc2", "--tier", tier, "--front-tables", "off", "--jobs", str(jobs)],
        low_priority=low_priority,
    )

    stage_b = dt_work / "stage_b"
    for idx0, (snap, diff) in enumerate(zip(snapshots, diffs)):
        if idx0 == 0:
            s0_dir = stage_snapshot_dir(dataset, snap, stage_b, reader, s3_gen)
            run_checked(
                [str(seedarc_exe), "compress", str(s0_dir), "-o", str(b_full), "--format", "sarc2", "--tier", tier, "--front-tables", "off", "--jobs", str(jobs)],
                low_priority=low_priority,
            )
        else:
            if idx0 == last_idx0:
                shutil.copy2(b_full, b_prev)
            changed = sorted(diff.added + diff.modified)
            if changed:
                stage_subset_dir(dataset, snap, changed, stage_b, reader, s3_gen)
                run_checked(
                    [str(seedarc_exe), "append", str(b_full), str(stage_b), "--in-place", "--into", diff.label, "--tier", tier, "--front-tables", "off", "--jobs", str(jobs)],
                    low_priority=low_priority,
                )
    if stage_b.exists():
        shutil.rmtree(stage_b, ignore_errors=True)

    # Verify setup archives before timing
    for arc in (a_mid, a_last, b_prev, b_full):
        run_checked([str(seedarc_exe), "verify", str(arc), "--jobs", str(jobs)], low_priority=low_priority)

    map_last = compute_logical_archive_paths(snapshots, diffs, last_idx0)
    map_mid = compute_logical_archive_paths(snapshots, diffs, mid_idx0)
    paths_last = sorted(map_last.values())
    paths_mid = sorted(map_mid.values())

    writer.write(
        {
            "kind": "setup_summary",
            "dataset": dataset,
            "tier": tier,
            "snapshots": len(snapshots),
            "mid_snapshot": snapshots[mid_idx0].label,
            "last_snapshot": snapshots[last_idx0].label,
            "a_mid_bytes": a_mid.stat().st_size,
            "a_last_bytes": a_last.stat().st_size,
            "b_prev_bytes": b_prev.stat().st_size,
            "b_full_bytes": b_full.stat().st_size,
            "last_live_files": len(paths_last),
            "mid_live_files": len(paths_mid),
            "last_delta_files": len(last_changed),
        }
    )

    out_dir = dt_work / "out_tmp"
    out_arc = dt_work / "arc_tmp.sarc"

    def clean_tmp() -> None:
        if out_dir.exists():
            shutil.rmtree(out_dir)
        out_arc.unlink(missing_ok=True)

    def build_extract_cmd(archive: pathlib.Path, norecheck: bool, paths: Optional[List[str]]) -> Optional[List[str]]:
        prefix = [str(seedarc_exe), "extract", str(archive), "-o", str(out_dir), "--jobs", str(jobs)]
        if norecheck:
            prefix.append("--no-recheck")
        if paths is None:
            return prefix
        prefix.append("--")
        if not can_pass_argv(prefix, paths):
            return None
        return prefix + paths

    # Define paired/grouped operations to alternate within each round
    def run_op(op_name: str, check_verify: bool = False) -> Optional[Tuple[float, float, Optional[bool], str]]:
        clean_tmp()
        verify_ok: Optional[bool] = None
        note = ""
        if op_name == "extract_a_last":
            cmd = build_extract_cmd(a_last, False, None)
            assert cmd is not None
            s, m = run_checked(cmd, low_priority=low_priority)
            if check_verify:
                verify_ok, note = verify_extracted_snapshot(out_dir, snapshots[last_idx0], None)
        elif op_name == "extract_b_latest_paths":
            cmd = build_extract_cmd(b_full, False, paths_last)
            if cmd is None:
                return None
            s, m = run_checked(cmd, low_priority=low_priority)
            if check_verify:
                verify_ok, note = verify_extracted_snapshot(out_dir, snapshots[last_idx0], map_last)
        elif op_name == "extract_b_all":
            cmd = build_extract_cmd(b_full, False, None)
            assert cmd is not None
            s, m = run_checked(cmd, low_priority=low_priority)
        elif op_name == "extract_a_last_norecheck":
            cmd = build_extract_cmd(a_last, True, None)
            assert cmd is not None
            s, m = run_checked(cmd, low_priority=low_priority)
        elif op_name == "extract_b_latest_paths_norecheck":
            cmd = build_extract_cmd(b_full, True, paths_last)
            if cmd is None:
                return None
            s, m = run_checked(cmd, low_priority=low_priority)
            if check_verify:
                verify_ok, note = verify_extracted_snapshot(out_dir, snapshots[last_idx0], map_last)
        elif op_name == "extract_b_all_norecheck":
            cmd = build_extract_cmd(b_full, True, None)
            assert cmd is not None
            s, m = run_checked(cmd, low_priority=low_priority)
        elif op_name == "extract_a_mid":
            cmd = build_extract_cmd(a_mid, False, None)
            assert cmd is not None
            s, m = run_checked(cmd, low_priority=low_priority)
            if check_verify:
                verify_ok, note = verify_extracted_snapshot(out_dir, snapshots[mid_idx0], None)
        elif op_name == "extract_b_mid_paths":
            cmd = build_extract_cmd(b_full, False, paths_mid)
            if cmd is None:
                return None
            s, m = run_checked(cmd, low_priority=low_priority)
            if check_verify:
                verify_ok, note = verify_extracted_snapshot(out_dir, snapshots[mid_idx0], map_mid)
        elif op_name == "compress_a_last":
            cmd = [
                str(seedarc_exe), "compress", str(last_dir), "-o", str(out_arc),
                "--format", "sarc2", "--tier", tier, "--front-tables", "off", "--jobs", str(jobs),
            ]
            s, m = run_checked(cmd, low_priority=low_priority)
        elif op_name == "append_b_last":
            if not last_changed:
                return None
            shutil.copy2(b_prev, out_arc)  # untimed copy of working archive
            cmd = [
                str(seedarc_exe), "append", str(out_arc), str(delta_last_dir),
                "--in-place", "--into", diffs[last_idx0].label,
                "--tier", tier, "--front-tables", "off", "--jobs", str(jobs),
            ]
            s, m = run_checked(cmd, low_priority=low_priority)
        elif op_name == "verify_a_last":
            s, m = run_checked([str(seedarc_exe), "verify", str(a_last), "--jobs", str(jobs)], low_priority=low_priority)
        elif op_name == "verify_b":
            s, m = run_checked([str(seedarc_exe), "verify", str(b_full), "--jobs", str(jobs)], low_priority=low_priority)
        elif op_name == "list_a_last":
            s, m = run_checked([str(seedarc_exe), "list", str(a_last)], low_priority=low_priority)
        elif op_name == "list_b":
            s, m = run_checked([str(seedarc_exe), "list", str(b_full)], low_priority=low_priority)
        elif op_name == "describe_a_last":
            s, m = run_checked([str(seedarc_exe), "describe", str(a_last)], low_priority=low_priority)
        elif op_name == "describe_b":
            s, m = run_checked([str(seedarc_exe), "describe", str(b_full)], low_priority=low_priority)
        else:
            raise ValueError(op_name)
        clean_tmp()
        return s, m, verify_ok, note

    op_order_even = [
        "extract_a_last",
        "extract_b_latest_paths",
        "extract_b_all",
        "extract_a_last_norecheck",
        "extract_b_latest_paths_norecheck",
        "extract_b_all_norecheck",
        "extract_a_mid",
        "extract_b_mid_paths",
        "compress_a_last",
        "append_b_last",
        "verify_a_last",
        "verify_b",
        "list_a_last",
        "list_b",
        "describe_a_last",
        "describe_b",
    ]
    op_order_odd = [
        "extract_b_latest_paths",
        "extract_b_all",
        "extract_a_last",
        "extract_b_latest_paths_norecheck",
        "extract_b_all_norecheck",
        "extract_a_last_norecheck",
        "extract_b_mid_paths",
        "extract_a_mid",
        "append_b_last",
        "compress_a_last",
        "verify_b",
        "verify_a_last",
        "list_b",
        "list_a_last",
        "describe_b",
        "describe_a_last",
    ]

    # Warm-up passes (untimed, also validates byte-for-byte reconstruction on first warm-up!)
    verified_ops: Dict[str, Tuple[Optional[bool], str]] = {}
    for w in range(max(1, warmup)):
        print(f"  [{dataset}][{tier}] warmup {w + 1}/{max(1, warmup)}...", flush=True)
        for op in op_order_even:
            res = run_op(op, check_verify=(w == 0))
            if res is None:
                if w == 0:
                    verified_ops[op] = (None, "skipped_argv_limit")
                continue
            _, _, vok, note = res
            if w == 0:
                verified_ops[op] = (vok, note)
                if vok is False:
                    raise RuntimeError(f"Extraction verification failed for {dataset}/{tier}/{op}: {note}")

    # Timed rounds with alternating order
    samples_s: Dict[str, List[float]] = {op: [] for op in op_order_even}
    samples_mib: Dict[str, List[float]] = {op: [] for op in op_order_even}

    for r_idx in range(1, rounds + 1):
        order = op_order_even if (r_idx % 2 == 1) else op_order_odd
        print(f"  [{dataset}][{tier}] timed round {r_idx}/{rounds}...", flush=True)
        for op in order:
            res = run_op(op, check_verify=False)
            if res is None:
                continue
            s, m, _, _ = res
            samples_s[op].append(round(s, 6))
            samples_mib[op].append(round(m, 2))

    for op in op_order_even:
        vok, note = verified_ops.get(op, (None, ""))
        ts = samples_s[op]
        ms = samples_mib[op]
        writer.write(
            {
                "kind": "timing_op",
                "dataset": dataset,
                "tier": tier,
                "op": op,
                "jobs": jobs,
                "rounds": len(ts),
                "seconds": ts,
                "median_s": round(statistics.median(ts), 6) if ts else None,
                "peak_mib": ms,
                "max_peak_mib": max(ms) if ms else None,
                "verify_ok": vok,
                "note": note,
            }
        )

    shutil.rmtree(dt_work, ignore_errors=True)


def main() -> int:
    ap = argparse.ArgumentParser(description="V2-F1 Step 3 timing & peak memory benchmark")
    ap.add_argument("--seedarc", type=pathlib.Path, required=True)
    ap.add_argument("--repo", type=pathlib.Path, default=pathlib.Path("."))
    ap.add_argument("--work", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    ap.add_argument("--datasets", nargs="+", default=["S1", "S2", "S3"], choices=["S1", "S2", "S3"])
    ap.add_argument("--tiers", nargs="+", default=["fastest", "medium"], choices=["fastest", "medium"])
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--warmup", type=int, default=1)
    ap.add_argument("--machine", default="india-linux")
    ap.add_argument("--smoke", action="store_true")
    ap.add_argument("--low-priority", action="store_true")
    args = ap.parse_args()

    seedarc_exe = args.seedarc.resolve()
    repo_dir = args.repo.resolve()
    work_dir = args.work.resolve()
    out_path = args.out.resolve()

    if out_path.exists():
        out_path.unlink()
    work_dir.mkdir(parents=True, exist_ok=True)
    writer = JsonlWriter(out_path)

    seedarc_ver = subprocess.check_output([str(seedarc_exe), "--version"], text=True, encoding="utf-8").strip()
    writer.write(
        {
            "kind": "timing_header",
            "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "smoke": args.smoke,
            "machine": args.machine,
            "datasets": args.datasets,
            "tiers": args.tiers,
            "jobs": args.jobs,
            "rounds": args.rounds,
            "warmup": args.warmup,
            "base_commit": BASE_COMMIT,
            "s3_seed": S3_SEED,
            "seedarc_version": seedarc_ver,
            "seedarc_sha256": sha256_file(seedarc_exe),
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "cpu_count": os.cpu_count(),
            "scripts_sha256": {
                "history_datasets.py": sha256_file(SCRIPT_DIR / "history_datasets.py"),
                "history_timing.py": sha256_file(SCRIPT_DIR / "history_timing.py"),
            },
        }
    )

    s3_gen: Optional[S3Generator] = None
    with GitBlobReader(repo_dir) as reader:
        for ds in args.datasets:
            print(f"\n=== Preparing {ds} (smoke={args.smoke}) ===", flush=True)
            if ds in ("S1", "S2"):
                snaps = load_git_snapshots(repo_dir, ds, reader, smoke=args.smoke)
            else:
                s3_gen = S3Generator(work_dir / "s3_cache", smoke=args.smoke)
                snaps = s3_gen.build_all()
            diffs = compute_step_diffs(snaps)

            for tier in args.tiers:
                measure_dataset_tier(
                    writer=writer,
                    seedarc_exe=seedarc_exe,
                    work_dir=work_dir,
                    dataset=ds,
                    tier=tier,
                    snapshots=snaps,
                    diffs=diffs,
                    reader=reader if ds != "S3" else None,
                    s3_gen=s3_gen if ds == "S3" else None,
                    jobs=args.jobs,
                    rounds=args.rounds,
                    warmup=args.warmup,
                    low_priority=args.low_priority,
                )

            if ds == "S3":
                shutil.rmtree(work_dir / "s3_cache", ignore_errors=True)

    writer.write(
        {
            "kind": "timing_footer",
            "finished_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        }
    )
    print("\nTiming benchmark finished cleanly.", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
