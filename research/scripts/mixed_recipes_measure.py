# SPDX-License-Identifier: GPL-3.0-or-later
"""Measurement runner for V2-F2 (mixed-recipes-r0).

Measures per-class and whole-tree compression/verification for the fixed candidate pool
(Zstd, LZMA2-SDK, 5 current tiers, and standalone PPMd7) using:
  - SeedArc format version 2: `--format sarc2 --front-tables off`
  - Actual worker count and memory-budget clamping tracking
  - Wall-clock AND CPU time arrays (`encode_s`, `decode_s`, `encode_cpu_s`, `decode_cpu_s`)
  - Shared `schema = 1` JSONL output (compatible with F5, F6, F7)

Modes:
  --check-recipes   Verify all 15 SeedArc recipes/tiers are accepted and match `describe`.
  --smoke           Run a fast local end-to-end smoke test on a synthetic 5-class tree.
  --mode matrix     Measure all trees under `--trees-dir` (or listed via `--trees`).
  --mode verify-combos
                    Re-run selected combinations and single recipes sequentially for real.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from mixed_recipes_common import (  # noqa: E402
    CANDIDATE_RECIPES,
    CLASS_ORDER,
    COMPRESSED_CLASS_RECIPE,
    COMPRESSIBLE_CLASSES,
    PPMD_CANDIDATES,
    PPMD_CLASSES,
    PPMD_INDEX_REF_RECIPE,
    SARC2_FIXED_HEADER_FOOTER_BYTES,
    SCHEMA_VERSION,
    TIER_CONTROLS,
    classify_path,
    scan_tree_manifest,
    sha256_file,
)

WORKERS_RE = re.compile(
    r"^workers:\s*(\d+)(?:\s*\((auto),\s*limited by\s+([^)]+)\))?\s*$", re.MULTILINE
)


def _win32_proc_metrics(proc: subprocess.Popen[bytes]) -> Tuple[Optional[float], Optional[float]]:
    """Query (cpu_s, peak_rss_mib) on Windows before closing the process handle."""
    if os.name != "nt":
        return None, None
    import ctypes
    from ctypes import wintypes

    class FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]

    class PROCESS_MEMORY_COUNTERS(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
        ]

    handle = int(proc._handle)  # type: ignore[attr-defined]
    cpu_s: Optional[float] = None
    peak_mib: Optional[float] = None
    ct, et, kt, ut = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    if ctypes.windll.kernel32.GetProcessTimes(
        wintypes.HANDLE(handle),
        ctypes.byref(ct),
        ctypes.byref(et),
        ctypes.byref(kt),
        ctypes.byref(ut),
    ):
        k100 = (kt.dwHighDateTime << 32) | kt.dwLowDateTime
        u100 = (ut.dwHighDateTime << 32) | ut.dwLowDateTime
        cpu_s = round((k100 + u100) / 1e7, 4)

    pmc = PROCESS_MEMORY_COUNTERS()
    pmc.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS)
    if ctypes.windll.psapi.GetProcessMemoryInfo(
        wintypes.HANDLE(handle), ctypes.byref(pmc), pmc.cb
    ):
        peak_mib = round(pmc.PeakWorkingSetSize / (1024.0 * 1024.0), 3)
    return cpu_s, peak_mib


def run_timed(argv: Sequence[str], env: Optional[Dict[str, str]] = None) -> Dict[str, Any]:
    """Run subprocess and collect wall_s, cpu_s, peak_mib, exit_code, stdout, stderr."""
    t0 = time.monotonic()
    proc = subprocess.Popen(
        [str(a) for a in argv],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    assert proc.stdout is not None and proc.stderr is not None
    if os.name == "posix":
        out_b, err_b = proc.communicate()
        # Note: communicate() already reaps via waitpid, so we use wait4 before communicate
        # by reading pipes first then calling os.wait4. Let's do that cleanly below!
        raise AssertionError("unreachable")
    out_b, err_b = proc.communicate()
    wall_s = round(time.monotonic() - t0, 4)
    cpu_s, peak_mib = _win32_proc_metrics(proc)
    return {
        "exit": proc.returncode,
        "wall_s": wall_s,
        "cpu_s": cpu_s,
        "peak_mib": peak_mib,
        "stdout": out_b.decode("utf-8", errors="replace"),
        "stderr": err_b.decode("utf-8", errors="replace"),
    }


def run_timed_portable(argv: Sequence[str], env: Optional[Dict[str, str]] = None) -> Dict[str, Any]:
    """Portable timed execution: os.wait4 on POSIX, Win32 APIs on Windows."""
    if os.name != "posix":
        return run_timed(argv, env=env)
    import selectors

    t0 = time.monotonic()
    proc = subprocess.Popen(
        [str(a) for a in argv],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )
    assert proc.stdout is not None and proc.stderr is not None
    out_chunks: List[bytes] = []
    err_chunks: List[bytes] = []
    sel = selectors.DefaultSelector()
    sel.register(proc.stdout, selectors.EVENT_READ, out_chunks)
    sel.register(proc.stderr, selectors.EVENT_READ, err_chunks)
    try:
        while sel.get_map():
            for key, _ in sel.select():
                data = os.read(key.fileobj.fileno(), 65536)
                if data:
                    key.data.append(data)
                else:
                    sel.unregister(key.fileobj)
                    key.fileobj.close()
    finally:
        sel.close()
    _, status, usage = os.wait4(proc.pid, 0)
    wall_s = round(time.monotonic() - t0, 4)
    exit_code = os.waitstatus_to_exitcode(status)
    proc.returncode = exit_code
    cpu_s = round(usage.ru_utime + usage.ru_stime, 4)
    # Linux ru_maxrss is in KiB.
    peak_mib = round(usage.ru_maxrss / 1024.0, 3)
    return {
        "exit": exit_code,
        "wall_s": wall_s,
        "cpu_s": cpu_s,
        "peak_mib": peak_mib,
        "stdout": b"".join(out_chunks).decode("utf-8", errors="replace"),
        "stderr": b"".join(err_chunks).decode("utf-8", errors="replace"),
    }


def parse_seedarc_workers(stdout: str, requested_jobs: str) -> Tuple[int, str, bool]:
    """Parse `workers: N (auto, limited by <reason>)` from `seedarc compress` stdout."""
    m = WORKERS_RE.search(stdout)
    if not m:
        raise ValueError(f"could not parse workers line from seedarc output:\n{stdout[-400:]}")
    workers = int(m.group(1))
    if m.group(2) == "auto":
        limited_by = m.group(3).strip()
    else:
        limited_by = "explicit" if requested_jobs != "auto" else "unknown"
    reduced_by_mem = limited_by in ("memory", "memory_over_budget")
    return workers, limited_by, reduced_by_mem


def materialize_class_dirs(tree_root: Path, staging_root: Path) -> Dict[str, Optional[Path]]:
    """Split `tree_root` into 5 class directories under `staging_root` using hard links."""
    class_dirs: Dict[str, Optional[Path]] = {c: None for c in CLASS_ORDER}
    counts: Dict[str, int] = {c: 0 for c in CLASS_ORDER}
    for p in sorted(tree_root.rglob("*")):
        if p.is_symlink():
            raise ValueError(f"symlink rejected: {p}")
        if not p.is_file():
            continue
        rel = p.relative_to(tree_root)
        cls = classify_path(rel.as_posix())
        dst_dir = staging_root / cls
        dst = dst_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.link(p, dst)
        except OSError:
            shutil.copy2(p, dst)
        counts[cls] += 1
    for c in CLASS_ORDER:
        if counts[c] > 0:
            class_dirs[c] = staging_root / c
    return class_dirs


def check_all_recipes(seedarc: Path) -> None:
    """Verify all 10 candidate recipes, 5 tiers, and compressed-class recipe with `describe`."""
    with tempfile.TemporaryDirectory(prefix="seedarc-recipe-check-") as td:
        tmp = Path(td)
        sample = tmp / "sample"
        sample.mkdir()
        (sample / "hello.txt").write_bytes(b"SeedArc mixed-recipes recipe validation\n" * 128)
        arch = tmp / "out.sarc"

        to_check: List[Tuple[str, List[str], str]] = []
        for r in CANDIDATE_RECIPES:
            to_check.append((r, ["--recipe", r], r))
        to_check.append((COMPRESSED_CLASS_RECIPE, ["--recipe", COMPRESSED_CLASS_RECIPE],
                         COMPRESSED_CLASS_RECIPE))
        for tier_name, expected in TIER_CONTROLS:
            to_check.append((f"tier:{tier_name}", ["--tier", tier_name], expected))

        for label, flag_args, expected_recipe in to_check:
            if arch.exists():
                arch.unlink()
            c = run_timed_portable([
                str(seedarc), "compress", str(sample), "-o", str(arch),
                "--format", "sarc2", "--front-tables", "off", "--jobs", "auto", *flag_args
            ])
            if c["exit"] != 0:
                raise RuntimeError(f"compress failed for {label}: {c['stderr']}")
            d = run_timed_portable([str(seedarc), "describe", str(arch)])
            if d["exit"] != 0:
                raise RuntimeError(f"describe failed for {label}: {d['stderr']}")
            desc = json.loads(d["stdout"])
            if desc["format_version"] != 2:
                raise RuntimeError(f"{label}: expected format_version 2, got {desc['format_version']}")
            if desc["generations"][0]["front_tables"] is not False:
                raise RuntimeError(f"{label}: front_tables should be false")
            if desc["recipe"] != expected_recipe:
                raise RuntimeError(
                    f"{label}: canonical recipe mismatch: got {desc['recipe']!r}, expected {expected_recipe!r}"
                )
            v = run_timed_portable([str(seedarc), "verify", str(arch), "--jobs", "auto"])
            if v["exit"] != 0:
                raise RuntimeError(f"verify failed for {label}: {v['stderr']}")
            workers, limited_by, mem_red = parse_seedarc_workers(c["stdout"], "auto")
            print(
                f"OK  {label:64s}  v2={desc['format_version']}  arch={desc['archive_bytes']} B  "
                f"idx={desc['trailer_stored_bytes'] + SARC2_FIXED_HEADER_FOOTER_BYTES} B  "
                f"workers={workers} ({limited_by}, mem_reduced={mem_red})"
            )


def measure_seedarc_once(
    seedarc: Path,
    src_dir: Path,
    work_dir: Path,
    *,
    recipe: Optional[str],
    tier: Optional[str],
    jobs: str,
    reps: int,
    run_id: str,
    tree_name: str,
    class_name: str,
    files: int,
    input_bytes: int,
    list_sha256: str,
    method_version: str,
    machine: str,
) -> Dict[str, Any]:
    assert (recipe is None) != (tier is None)
    flag = ["--recipe", recipe] if recipe is not None else ["--tier", tier]
    arch = work_dir / "tmp_measure.sarc"

    encode_s: List[float] = []
    decode_s: List[float] = []
    encode_cpu_s: List[float] = []
    decode_cpu_s: List[float] = []
    encode_peaks: List[float] = []
    decode_peaks: List[float] = []

    archive_bytes: Optional[int] = None
    index_bytes: Optional[int] = None
    canonical_method: Optional[str] = None
    workers_used: Optional[int] = None
    limited_by: Optional[str] = None
    reduced_by_mem = False
    ok = True
    error_msg: Optional[str] = None

    for rep in range(reps):
        if arch.exists():
            arch.unlink()
        c = run_timed_portable([
            str(seedarc), "compress", str(src_dir), "-o", str(arch),
            "--format", "sarc2", "--front-tables", "off", "--jobs", jobs, *flag
        ])
        if c["exit"] != 0 or not arch.exists():
            ok = False
            error_msg = f"rep {rep} compress exit={c['exit']}: {c['stderr'].strip()}"
            break
        encode_s.append(c["wall_s"])
        if c["cpu_s"] is not None:
            encode_cpu_s.append(c["cpu_s"])
        if c["peak_mib"] is not None:
            encode_peaks.append(c["peak_mib"])

        w, lb, red = parse_seedarc_workers(c["stdout"], jobs)
        workers_used = w
        limited_by = lb
        reduced_by_mem = reduced_by_mem or red

        d = run_timed_portable([str(seedarc), "describe", str(arch)])
        if d["exit"] != 0:
            ok = False
            error_msg = f"rep {rep} describe exit={d['exit']}: {d['stderr'].strip()}"
            break
        desc = json.loads(d["stdout"])
        ab = int(desc["archive_bytes"])
        ib = int(desc["trailer_stored_bytes"]) + SARC2_FIXED_HEADER_FOOTER_BYTES
        if archive_bytes is not None and ab != archive_bytes:
            ok = False
            error_msg = f"non-deterministic archive_bytes: {archive_bytes} vs {ab}"
            break
        archive_bytes = ab
        index_bytes = ib
        canonical_method = str(desc["recipe"])

        v = run_timed_portable([str(seedarc), "verify", str(arch), "--jobs", jobs])
        if v["exit"] != 0:
            ok = False
            error_msg = f"rep {rep} verify exit={v['exit']}: {v['stderr'].strip()}"
            break
        decode_s.append(v["wall_s"])
        if v["cpu_s"] is not None:
            decode_cpu_s.append(v["cpu_s"])
        if v["peak_mib"] is not None:
            decode_peaks.append(v["peak_mib"])

    if arch.exists():
        arch.unlink()

    row: Dict[str, Any] = {
        "schema": SCHEMA_VERSION,
        "run_id": run_id,
        "tree": tree_name,
        "class": class_name,
        "files": files,
        "input_bytes": input_bytes,
        "list_sha256": list_sha256,
        "method": canonical_method or (recipe if recipe is not None else f"tier:{tier}"),
        "method_version": method_version,
        "format": "sarc2",
        "front_tables": False,
        "archive_bytes": archive_bytes,
        "index_bytes": index_bytes,
        "index_bytes_estimated": False,
        "encode_s": encode_s,
        "decode_s": decode_s,
        "encode_cpu_s": encode_cpu_s,
        "decode_cpu_s": decode_cpu_s,
        "encode_peak_mib": max(encode_peaks) if encode_peaks else None,
        "decode_peak_mib": max(decode_peaks) if decode_peaks else None,
        "jobs": workers_used,
        "jobs_requested": jobs,
        "jobs_limited_by": limited_by,
        "jobs_reduced_by_memory": reduced_by_mem,
        "machine": machine,
        "ok": ok,
    }
    if tier is not None:
        row["tier"] = tier
    if error_msg is not None:
        row["error"] = error_msg
    return row


def measure_ppmd7_once(
    ppmd_probe: Path,
    src_dir: Path,
    work_dir: Path,
    *,
    method_name: str,
    order: int,
    mem_mib: int,
    frame_mib: int,
    est_index_bytes: int,
    jobs: str,
    reps: int,
    run_id: str,
    tree_name: str,
    class_name: str,
    files: int,
    input_bytes: int,
    list_sha256: str,
    method_version: str,
    machine: str,
) -> Dict[str, Any]:
    bundle = work_dir / "tmp_measure.ppmd7"

    encode_s: List[float] = []
    decode_s: List[float] = []
    encode_cpu_s: List[float] = []
    decode_cpu_s: List[float] = []
    encode_peaks: List[float] = []
    decode_peaks: List[float] = []

    payload_bytes: Optional[int] = None
    workers_used: Optional[int] = None
    limited_by: Optional[str] = None
    reduced_by_mem = False
    ok = True
    error_msg: Optional[str] = None

    for rep in range(reps):
        if bundle.exists():
            bundle.unlink()
        c = run_timed_portable([
            str(ppmd_probe), "encode", str(src_dir), "-o", str(bundle),
            "--order", str(order), "--mem-mib", str(mem_mib),
            "--frame-mib", str(frame_mib), "--jobs", jobs
        ])
        if c["exit"] != 0 or not bundle.exists():
            ok = False
            error_msg = f"rep {rep} ppmd7 encode exit={c['exit']}: {c['stderr'].strip()}"
            break
        ej = json.loads(c["stdout"])
        pb = int(ej["payload_bytes"])
        if payload_bytes is not None and pb != payload_bytes:
            ok = False
            error_msg = f"non-deterministic ppmd7 payload_bytes: {payload_bytes} vs {pb}"
            break
        payload_bytes = pb
        workers_used = int(ej["workers"])
        limited_by = str(ej["limited_by"])
        reduced_by_mem = reduced_by_mem or (limited_by in ("memory", "memory_over_budget"))

        encode_s.append(c["wall_s"])
        if c["cpu_s"] is not None:
            encode_cpu_s.append(c["cpu_s"])
        if c["peak_mib"] is not None:
            encode_peaks.append(c["peak_mib"])

        v = run_timed_portable([
            str(ppmd_probe), "verify", str(bundle), str(src_dir), "--jobs", jobs
        ])
        if v["exit"] != 0:
            ok = False
            error_msg = f"rep {rep} ppmd7 verify exit={v['exit']}: {v['stderr'].strip()}"
            break
        vj = json.loads(v["stdout"])
        if not vj.get("ok"):
            ok = False
            error_msg = f"rep {rep} ppmd7 verify ok=false"
            break
        decode_s.append(v["wall_s"])
        if v["cpu_s"] is not None:
            decode_cpu_s.append(v["cpu_s"])
        if v["peak_mib"] is not None:
            decode_peaks.append(v["peak_mib"])

    if bundle.exists():
        bundle.unlink()

    archive_bytes = (payload_bytes + est_index_bytes) if payload_bytes is not None else None
    row: Dict[str, Any] = {
        "schema": SCHEMA_VERSION,
        "run_id": run_id,
        "tree": tree_name,
        "class": class_name,
        "files": files,
        "input_bytes": input_bytes,
        "list_sha256": list_sha256,
        "method": method_name,
        "method_version": method_version,
        "format": "ppmd7-probe",
        "front_tables": False,
        "archive_bytes": archive_bytes,
        "payload_bytes": payload_bytes,
        "index_bytes": est_index_bytes,
        "index_bytes_estimated": True,
        "encode_s": encode_s,
        "decode_s": decode_s,
        "encode_cpu_s": encode_cpu_s,
        "decode_cpu_s": decode_cpu_s,
        "encode_peak_mib": max(encode_peaks) if encode_peaks else None,
        "decode_peak_mib": max(decode_peaks) if decode_peaks else None,
        "jobs": workers_used,
        "jobs_requested": jobs,
        "jobs_limited_by": limited_by,
        "jobs_reduced_by_memory": reduced_by_mem,
        "machine": machine,
        "ok": ok,
    }
    if error_msg is not None:
        row["error"] = error_msg
    return row


def measure_tree(
    tree_name: str,
    tree_root: Path,
    *,
    seedarc: Path,
    ppmd_probe: Path,
    work_dir: Path,
    out_fp,
    run_id: str,
    seedarc_version: str,
    ppmd_version: str,
    machine: str,
    jobs: str,
    reps: int,
    candidate_recipes: Sequence[str] = CANDIDATE_RECIPES,
    tier_controls: Sequence[Tuple[str, str]] = TIER_CONTROLS,
    ppmd_candidates: Sequence[Tuple[str, int, int, int]] = PPMD_CANDIDATES,
) -> int:
    """Measure one tree (all + 5 classes). Returns count of failed rows."""
    failures = 0

    def emit(row: Dict[str, Any]) -> None:
        nonlocal failures
        out_fp.write(json.dumps(row, sort_keys=True) + "\n")
        out_fp.flush()
        if not row.get("ok"):
            failures += 1

    # 1. Whole-tree ("all") measurements.
    all_files, all_bytes, all_sha, _ = scan_tree_manifest(tree_root)
    all_zstd3_index_bytes: Optional[int] = None
    for recipe in candidate_recipes:
        row = measure_seedarc_once(
            seedarc, tree_root, work_dir,
            recipe=recipe, tier=None, jobs=jobs, reps=reps,
            run_id=run_id, tree_name=tree_name, class_name="all",
            files=all_files, input_bytes=all_bytes, list_sha256=all_sha,
            method_version=seedarc_version, machine=machine,
        )
        if recipe == PPMD_INDEX_REF_RECIPE and row["ok"]:
            all_zstd3_index_bytes = int(row["index_bytes"])
        emit(row)

    for tier_name, _ in tier_controls:
        row = measure_seedarc_once(
            seedarc, tree_root, work_dir,
            recipe=None, tier=tier_name, jobs=jobs, reps=reps,
            run_id=run_id, tree_name=tree_name, class_name="all",
            files=all_files, input_bytes=all_bytes, list_sha256=all_sha,
            method_version=seedarc_version, machine=machine,
        )
        emit(row)

    if all_zstd3_index_bytes is not None:
        for method_name, order, mem_mib, frame_mib in ppmd_candidates:
            row = measure_ppmd7_once(
                ppmd_probe, tree_root, work_dir,
                method_name=method_name, order=order, mem_mib=mem_mib, frame_mib=frame_mib,
                est_index_bytes=all_zstd3_index_bytes, jobs=jobs, reps=reps,
                run_id=run_id, tree_name=tree_name, class_name="all",
                files=all_files, input_bytes=all_bytes, list_sha256=all_sha,
                method_version=ppmd_version, machine=machine,
            )
            emit(row)

    # 2. Split into 5 classes and measure each non-empty class.
    staging = work_dir / f"classes_{tree_name}"
    if staging.exists():
        shutil.rmtree(staging)
    class_dirs = materialize_class_dirs(tree_root, staging)
    try:
        for cls in CLASS_ORDER:
            cdir = class_dirs[cls]
            if cdir is None:
                continue
            c_files, c_bytes, c_sha, _ = scan_tree_manifest(cdir)
            if cls == "compressed":
                row = measure_seedarc_once(
                    seedarc, cdir, work_dir,
                    recipe=COMPRESSED_CLASS_RECIPE, tier=None, jobs=jobs, reps=reps,
                    run_id=run_id, tree_name=tree_name, class_name=cls,
                    files=c_files, input_bytes=c_bytes, list_sha256=c_sha,
                    method_version=seedarc_version, machine=machine,
                )
                emit(row)
                continue

            zstd3_idx: Optional[int] = None
            for recipe in candidate_recipes:
                row = measure_seedarc_once(
                    seedarc, cdir, work_dir,
                    recipe=recipe, tier=None, jobs=jobs, reps=reps,
                    run_id=run_id, tree_name=tree_name, class_name=cls,
                    files=c_files, input_bytes=c_bytes, list_sha256=c_sha,
                    method_version=seedarc_version, machine=machine,
                )
                if recipe == PPMD_INDEX_REF_RECIPE and row["ok"]:
                    zstd3_idx = int(row["index_bytes"])
                emit(row)

            if cls in PPMD_CLASSES and zstd3_idx is not None:
                for method_name, order, mem_mib, frame_mib in ppmd_candidates:
                    row = measure_ppmd7_once(
                        ppmd_probe, cdir, work_dir,
                        method_name=method_name, order=order, mem_mib=mem_mib, frame_mib=frame_mib,
                        est_index_bytes=zstd3_idx, jobs=jobs, reps=reps,
                        run_id=run_id, tree_name=tree_name, class_name=cls,
                        files=c_files, input_bytes=c_bytes, list_sha256=c_sha,
                        method_version=ppmd_version, machine=machine,
                    )
                    emit(row)
    finally:
        if staging.exists():
            shutil.rmtree(staging)

    return failures


def run_verify_combos(
    combos_spec: Path,
    trees_dir: Path,
    *,
    seedarc: Path,
    ppmd_probe: Path,
    work_dir: Path,
    out_jsonl: Path,
    run_id: str,
    seedarc_version: str,
    ppmd_version: str,
    machine: str,
    jobs: str,
    reps: int,
) -> int:
    """Step 3: re-run top mixed combinations (class by class sequentially) and best single recipes."""
    spec = json.loads(combos_spec.read_text(encoding="utf-8"))
    ppmd_by_name = {m[0]: m for m in PPMD_CANDIDATES}
    tier_by_recipe = {r: t for t, r in TIER_CONTROLS}
    failures = 0

    with out_jsonl.open("a", encoding="utf-8") as out_fp:
        for item in spec["runs"]:
            tree_name = item["tree"]
            tree_root = trees_dir / tree_name
            kind = item["kind"]  # "single" or "mixed"
            label = item["label"]

            if kind == "single":
                method = item["method"]
                f_cnt, f_bytes, f_sha, _ = scan_tree_manifest(tree_root)
                if method in ppmd_by_name:
                    _, order, mem_mib, frame_mib = ppmd_by_name[method]
                    est_idx = int(item.get("est_index_bytes", 0))
                    row = measure_ppmd7_once(
                        ppmd_probe, tree_root, work_dir,
                        method_name=method, order=order, mem_mib=mem_mib, frame_mib=frame_mib,
                        est_index_bytes=est_idx, jobs=jobs, reps=reps,
                        run_id=run_id, tree_name=tree_name, class_name="all",
                        files=f_cnt, input_bytes=f_bytes, list_sha256=f_sha,
                        method_version=ppmd_version, machine=machine,
                    )
                else:
                    tier = tier_by_recipe.get(method)
                    row = measure_seedarc_once(
                        seedarc, tree_root, work_dir,
                        recipe=None if tier else method, tier=tier, jobs=jobs, reps=reps,
                        run_id=run_id, tree_name=tree_name, class_name="all",
                        files=f_cnt, input_bytes=f_bytes, list_sha256=f_sha,
                        method_version=seedarc_version, machine=machine,
                    )
                row["combo_kind"] = "single"
                row["combo_label"] = label
                out_fp.write(json.dumps(row, sort_keys=True) + "\n")
                out_fp.flush()
                if not row["ok"]:
                    failures += 1
                continue

            # Mixed combination: materialize classes once, run each class sequentially per rep.
            assignment: Dict[str, str] = item["assignment"]
            est_idx_map: Dict[str, int] = item.get("est_index_bytes_by_class", {})
            staging = work_dir / f"combo_{tree_name}_{label}"
            if staging.exists():
                shutil.rmtree(staging)
            class_dirs = materialize_class_dirs(tree_root, staging)
            try:
                all_files, all_bytes, all_sha, _ = scan_tree_manifest(tree_root)
                enc_wall_reps: List[float] = []
                dec_wall_reps: List[float] = []
                enc_cpu_reps: List[float] = []
                dec_cpu_reps: List[float] = []
                enc_peak_all: List[float] = []
                dec_peak_all: List[float] = []
                total_arch_bytes: Optional[int] = None
                total_idx_bytes: Optional[int] = None
                any_est_idx = False
                any_mem_red = False
                max_jobs_used = 0
                ok = True
                per_class_details: Dict[str, Any] = {}

                for rep in range(reps):
                    t_enc_sum = 0.0
                    t_dec_sum = 0.0
                    c_enc_sum = 0.0
                    c_dec_sum = 0.0
                    arch_sum = 0
                    idx_sum = 0
                    for cls in CLASS_ORDER:
                        cdir = class_dirs[cls]
                        if cdir is None:
                            continue
                        method = COMPRESSED_CLASS_RECIPE if cls == "compressed" else assignment[cls]
                        cf, cb, cs, _ = scan_tree_manifest(cdir)
                        if method in ppmd_by_name:
                            _, order, mem_mib, frame_mib = ppmd_by_name[method]
                            any_est_idx = True
                            r = measure_ppmd7_once(
                                ppmd_probe, cdir, work_dir,
                                method_name=method, order=order, mem_mib=mem_mib, frame_mib=frame_mib,
                                est_index_bytes=int(est_idx_map.get(cls, 0)),
                                jobs=jobs, reps=1, run_id=run_id, tree_name=tree_name,
                                class_name=cls, files=cf, input_bytes=cb, list_sha256=cs,
                                method_version=ppmd_version, machine=machine,
                            )
                        else:
                            r = measure_seedarc_once(
                                seedarc, cdir, work_dir,
                                recipe=method, tier=None, jobs=jobs, reps=1,
                                run_id=run_id, tree_name=tree_name, class_name=cls,
                                files=cf, input_bytes=cb, list_sha256=cs,
                                method_version=seedarc_version, machine=machine,
                            )
                        if not r["ok"]:
                            ok = False
                            break
                        t_enc_sum += r["encode_s"][0]
                        t_dec_sum += r["decode_s"][0]
                        if r["encode_cpu_s"]:
                            c_enc_sum += r["encode_cpu_s"][0]
                        if r["decode_cpu_s"]:
                            c_dec_sum += r["decode_cpu_s"][0]
                        if r["encode_peak_mib"] is not None:
                            enc_peak_all.append(r["encode_peak_mib"])
                        if r["decode_peak_mib"] is not None:
                            dec_peak_all.append(r["decode_peak_mib"])
                        arch_sum += int(r["archive_bytes"])
                        idx_sum += int(r["index_bytes"])
                        max_jobs_used = max(max_jobs_used, int(r["jobs"] or 0))
                        any_mem_red = any_mem_red or bool(r["jobs_reduced_by_memory"])
                        if rep == 0:
                            per_class_details[cls] = {
                                "method": method,
                                "archive_bytes": r["archive_bytes"],
                                "index_bytes": r["index_bytes"],
                                "jobs": r["jobs"],
                                "jobs_limited_by": r["jobs_limited_by"],
                            }
                    if not ok:
                        break
                    enc_wall_reps.append(round(t_enc_sum, 4))
                    dec_wall_reps.append(round(t_dec_sum, 4))
                    enc_cpu_reps.append(round(c_enc_sum, 4))
                    dec_cpu_reps.append(round(c_dec_sum, 4))
                    total_arch_bytes = arch_sum
                    total_idx_bytes = idx_sum

                row = {
                    "schema": SCHEMA_VERSION,
                    "run_id": run_id,
                    "tree": tree_name,
                    "class": "mixed_real",
                    "combo_kind": "mixed",
                    "combo_label": label,
                    "assignment": assignment,
                    "files": all_files,
                    "input_bytes": all_bytes,
                    "list_sha256": all_sha,
                    "method": "mixed:" + label,
                    "method_version": f"{seedarc_version}+{ppmd_version}",
                    "format": "sarc2+ppmd7" if any_est_idx else "sarc2",
                    "front_tables": False,
                    "archive_bytes": total_arch_bytes,
                    "index_bytes": total_idx_bytes,
                    "index_bytes_estimated": any_est_idx,
                    "encode_s": enc_wall_reps,
                    "decode_s": dec_wall_reps,
                    "encode_cpu_s": enc_cpu_reps,
                    "decode_cpu_s": dec_cpu_reps,
                    "encode_peak_mib": max(enc_peak_all) if enc_peak_all else None,
                    "decode_peak_mib": max(dec_peak_all) if dec_peak_all else None,
                    "jobs": max_jobs_used,
                    "jobs_requested": jobs,
                    "jobs_reduced_by_memory": any_mem_red,
                    "per_class": per_class_details,
                    "machine": machine,
                    "ok": ok,
                }
                out_fp.write(json.dumps(row, sort_keys=True) + "\n")
                out_fp.flush()
                if not ok:
                    failures += 1
            finally:
                if staging.exists():
                    shutil.rmtree(staging)

    return failures


def build_synthetic_smoke_trees(root: Path) -> List[Path]:
    """Create 3 small deterministic synthetic trees with all 5 classes for local smoke testing."""
    trees: List[Path] = []
    # Fixed deterministic pseudo-random bytes (LCG) for compressed/incompressible class.
    def prng_bytes(seed: int, n: int) -> bytes:
        out = bytearray(n)
        x = seed & 0xFFFFFFFF
        for i in range(n):
            x = (1664525 * x + 1013904223) & 0xFFFFFFFF
            out[i] = (x >> 16) & 0xFF
        return bytes(out)

    specs = [
        ("smoke-text-heavy", 4, 1, 2, 1, 1),
        ("smoke-bin-heavy", 1, 4, 1, 2, 1),
        ("smoke-balanced", 2, 2, 2, 2, 2),
    ]
    for name, n_src, n_exe, n_str, n_oth, n_cmp in specs:
        tdir = root / name
        (tdir / "src").mkdir(parents=True)
        (tdir / "bin").mkdir(parents=True)
        (tdir / "data").mkdir(parents=True)
        (tdir / "misc").mkdir(parents=True)
        (tdir / "media").mkdir(parents=True)
        for i in range(n_src):
            text = (
                f"// File {name}-{i}\n"
                + "static int compute_sum(int a, int b) { return a + b * 3; }\n" * 600
            ).encode("utf-8")
            (tdir / "src" / f"mod_{i}.c").write_bytes(text)
        for i in range(n_exe):
            # Synthetic repetitive binary table with x86-like call opcodes
            blob = (b"\x55\x48\x89\xe5\xe8\x10\x00\x00\x00\x5d\xc3" * 2500) + bytes([i]) * 1024
            (tdir / "bin" / f"lib_{i}.dll").write_bytes(blob)
        for i in range(n_str):
            lines = [f'{{"id":{k},"name":"item_{i}_{k%37}","score":{k*1.25:.2f},"ok":true}}\n'
                     for k in range(450)]
            (tdir / "data" / f"records_{i}.jsonl").write_bytes("".join(lines).encode("utf-8"))
        for i in range(n_oth):
            blob = (f"RECORD-{i}: " + "alpha beta gamma delta epsilon " * 80 + "\n").encode("ascii") * 15
            (tdir / "misc" / f"blob_{i}.dat").write_bytes(blob)
        for i in range(n_cmp):
            (tdir / "media" / f"asset_{i}.zip").write_bytes(prng_bytes(100 + i * 17, 32768))
        trees.append(tdir)
    return trees


def main() -> int:
    ap = argparse.ArgumentParser(description="V2-F2 mixed-recipes measurement runner")
    ap.add_argument("--seedarc", type=Path, required=True, help="Path to seedarc CLI executable")
    ap.add_argument("--ppmd-probe", type=Path, help="Path to seedarc_ppmd7_probe executable")
    ap.add_argument("--check-recipes", action="store_true", help="Validate all recipes via describe")
    ap.add_argument("--smoke", action="store_true", help="Run local synthetic smoke test")
    ap.add_argument("--mode", choices=("matrix", "verify-combos"), help="Measurement mode")
    ap.add_argument("--trees-dir", type=Path, help="Directory containing one subfolder per tree")
    ap.add_argument("--trees", nargs="*", help="Optional subset of tree names under --trees-dir")
    ap.add_argument("--combos-spec", type=Path, help="JSON spec for --mode verify-combos")
    ap.add_argument("--output", type=Path, help="Output .jsonl path")
    ap.add_argument("--work-dir", type=Path, help="Scratch working directory")
    ap.add_argument("--run-id", default="mixed-recipes-dev")
    ap.add_argument("--method-version", default="unknown")
    ap.add_argument("--machine", default="local")
    ap.add_argument("--jobs", default="auto")
    ap.add_argument("--reps", type=int, default=2)
    args = ap.parse_args()

    if args.check_recipes:
        check_all_recipes(args.seedarc)
        if not args.smoke and not args.mode:
            return 0

    if not args.ppmd_probe:
        ap.error("--ppmd-probe is required for --smoke or --mode")

    seedarc_ver = f"{args.method_version} (sha256:{sha256_file(args.seedarc)[:12]})"
    ppmd_ver = f"{args.method_version} (sha256:{sha256_file(args.ppmd_probe)[:12]})"

    if args.smoke:
        with tempfile.TemporaryDirectory(prefix="seedarc-f2-smoke-") as td:
            tmp = Path(td)
            trees_root = tmp / "trees"
            trees_root.mkdir()
            trees = build_synthetic_smoke_trees(trees_root)
            out_path = args.output or (tmp / "smoke.jsonl")
            out_path.parent.mkdir(parents=True, exist_ok=True)
            if out_path.exists():
                out_path.unlink()
            # Smoke uses a fast representative subset across Zstd, LZMA2, tiers, and PPMd7.
            smoke_recipes = (
                "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86",
                "solid/zstd-15/g1-r0/frame-32MiB/dedup/x86",
                "solid/lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86",
                "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86",
                "solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86",
            )
            smoke_tiers = (
                ("fastest", "solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store"),
                ("medium", "solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store"),
                ("smallest", "solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86"),
            )
            smoke_ppmd = (
                ("ppmd7-o6-64MiB/frame-32MiB", 6, 64, 32),
                ("ppmd7-o16-192MiB/frame-32MiB", 16, 192, 32),
            )
            work = tmp / "work"
            work.mkdir()
            fails = 0
            with out_path.open("w", encoding="utf-8") as fp:
                for t in trees:
                    fails += measure_tree(
                        t.name, t,
                        seedarc=args.seedarc, ppmd_probe=args.ppmd_probe, work_dir=work,
                        out_fp=fp, run_id=args.run_id,
                        seedarc_version=seedarc_ver, ppmd_version=ppmd_ver,
                        machine=args.machine, jobs=args.jobs, reps=args.reps,
                        candidate_recipes=smoke_recipes, tier_controls=smoke_tiers,
                        ppmd_candidates=smoke_ppmd,
                    )
            rows = [json.loads(l) for l in out_path.read_text(encoding="utf-8").splitlines() if l.strip()]
            print(f"SMOKE DONE: trees={len(trees)} rows={len(rows)} failures={fails} out={out_path}")
            return 1 if fails else 0

    if args.mode == "matrix":
        if not args.trees_dir or not args.output:
            ap.error("--mode matrix requires --trees-dir and --output")
        work = args.work_dir or Path(tempfile.mkdtemp(prefix="seedarc-f2-work-"))
        work.mkdir(parents=True, exist_ok=True)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        tree_names = args.trees or sorted(p.name for p in args.trees_dir.iterdir() if p.is_dir())
        fails = 0
        with args.output.open("a", encoding="utf-8") as fp:
            for name in tree_names:
                fails += measure_tree(
                    name, args.trees_dir / name,
                    seedarc=args.seedarc, ppmd_probe=args.ppmd_probe, work_dir=work,
                    out_fp=fp, run_id=args.run_id,
                    seedarc_version=seedarc_ver, ppmd_version=ppmd_ver,
                    machine=args.machine, jobs=args.jobs, reps=args.reps,
                )
        return 1 if fails else 0

    if args.mode == "verify-combos":
        if not args.combos_spec or not args.trees_dir or not args.output:
            ap.error("--mode verify-combos requires --combos-spec, --trees-dir, and --output")
        work = args.work_dir or Path(tempfile.mkdtemp(prefix="seedarc-f2-combos-"))
        work.mkdir(parents=True, exist_ok=True)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        fails = run_verify_combos(
            args.combos_spec, args.trees_dir,
            seedarc=args.seedarc, ppmd_probe=args.ppmd_probe, work_dir=work,
            out_jsonl=args.output, run_id=args.run_id,
            seedarc_version=seedarc_ver, ppmd_version=ppmd_ver,
            machine=args.machine, jobs=args.jobs, reps=args.reps,
        )
        return 1 if fails else 0

    ap.error("specify --check-recipes, --smoke, or --mode")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
