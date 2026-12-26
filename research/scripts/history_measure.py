#!/usr/bin/env python3
"""Size measurement runner for V2-F1 (archive-history-r0).

Measures storage methods A, B, C, D, G on S1, S2, S3 under --format sarc2:
  - A: independent full archive per snapshot, summed across all snapshots.
  - B: initial compress + incremental `append --in-place --into sXX --tier <tier>`
       operating on a working copy inside the experiment work directory.
       Deletion list size is estimated separately (raw UTF-8, +4B/entry, zstd-3).
  - C: all distinct file versions stored by B compressed in a single generation.
  - D: modified files compressed with `zstd --patch-from=<prev>` vs standalone `zstd`
       at levels 3 and 9, with byte-for-byte decode verification.
  - G: isolated `git repack` (default and tight) containing only the 21 snapshots (S1, S2).

Main results for A, B, C use `--front-tables off`.
Default `--front-tables` overhead is measured separately and excluded from pass/fail gates.
All subprocesses run at low priority on Windows (BELOW_NORMAL_PRIORITY_CLASS).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import pathlib
import platform
import shutil
import subprocess
import sys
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
    write_file_with_mtime,
)

try:
    from compression import zstd as pyzstd  # Python 3.14+ stdlib
except ImportError:
    pyzstd = None


LOW_PRIO_FLAGS = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def run_cmd(
    cmd: List[str],
    *,
    cwd: Optional[pathlib.Path] = None,
    input_bytes: Optional[bytes] = None,
) -> subprocess.CompletedProcess:
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        input=input_bytes,
        capture_output=True,
        creationflags=LOW_PRIO_FLAGS,
        check=False,
    )


def sanitize_cmd(cmd: List[str], seedarc_exe: pathlib.Path, work_dir: pathlib.Path, repo_dir: pathlib.Path) -> List[str]:
    """Replace machine-specific absolute paths with symbolic placeholders for public logs."""
    out = []
    s_exe = str(seedarc_exe)
    s_work = str(work_dir)
    s_repo = str(repo_dir)
    for tok in cmd:
        if tok == s_exe:
            out.append("<seedarc>")
        elif tok.startswith(s_work):
            rel = tok[len(s_work):].lstrip("\\/").replace("\\", "/")
            out.append(f"<work>/{rel}")
        elif tok.startswith(s_repo):
            rel = tok[len(s_repo):].lstrip("\\/").replace("\\", "/")
            out.append(f"<repo>/{rel}" if rel else "<repo>")
        elif tok.startswith("--patch-from="):
            val = tok[len("--patch-from="):]
            if val.startswith(s_work):
                rel = val[len(s_work):].lstrip("\\/").replace("\\", "/")
                out.append(f"--patch-from=<work>/{rel}")
            else:
                out.append("--patch-from=<file>")
        else:
            out.append(tok)
    return out


class JsonlWriter:
    def __init__(self, path: pathlib.Path) -> None:
        self.path = path
        self.path.parent.mkdir(parents=True, exist_ok=True)

    def write(self, rec: dict) -> None:
        with self.path.open("a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(rec, ensure_ascii=False) + "\n")


def seedarc_describe(seedarc_exe: pathlib.Path, archive: pathlib.Path) -> dict:
    r = run_cmd([str(seedarc_exe), "describe", str(archive)])
    if r.returncode != 0:
        raise RuntimeError(f"describe failed ({r.returncode}): {r.stderr.decode('utf-8', 'replace')}")
    return json.loads(r.stdout.decode("utf-8"))


def seedarc_verify(seedarc_exe: pathlib.Path, archive: pathlib.Path, jobs: int) -> Tuple[bool, int]:
    r = run_cmd([str(seedarc_exe), "verify", str(archive), "--jobs", str(jobs)])
    return (r.returncode == 0, r.returncode)


def estimate_deletion_list(deleted_paths: List[str], zstd_exe: str) -> dict:
    if not deleted_paths:
        return {"count": 0, "utf8_bytes": 0, "raw_est_bytes": 0, "zstd3_bytes": 0}
    utf8_bytes = sum(len(p.encode("utf-8")) for p in deleted_paths)
    raw_est = sum(len(p.encode("utf-8")) + 4 for p in deleted_paths)
    payload = ("\n".join(deleted_paths) + "\n").encode("utf-8")
    if pyzstd is not None:
        zstd3_bytes = len(pyzstd.compress(payload, level=3))
    else:
        r = run_cmd([zstd_exe, "-q", "-3", "-c"], input_bytes=payload)
        if r.returncode != 0:
            raise RuntimeError(f"zstd deletion list failed: {r.stderr}")
        zstd3_bytes = len(r.stdout)
    return {
        "count": len(deleted_paths),
        "utf8_bytes": utf8_bytes,
        "raw_est_bytes": raw_est,
        "zstd3_bytes": zstd3_bytes,
    }


def export_snapshot_dir(
    dataset: str,
    snap: SnapshotMeta,
    dest_dir: pathlib.Path,
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
) -> pathlib.Path:
    if dataset == "S3":
        assert s3_gen is not None
        return s3_gen.snapshot_dir(snap.index)
    assert reader is not None
    if dest_dir.exists():
        shutil.rmtree(dest_dir)
    dest_dir.mkdir(parents=True, exist_ok=True)
    export_git_files(reader, snap, snap.files.keys(), dest_dir)
    return dest_dir


def stage_subset_dir(
    dataset: str,
    snap: SnapshotMeta,
    rel_paths: List[str],
    dest_dir: pathlib.Path,
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
) -> None:
    if dest_dir.exists():
        shutil.rmtree(dest_dir)
    dest_dir.mkdir(parents=True, exist_ok=True)
    if dataset == "S3":
        assert s3_gen is not None
        src_root = s3_gen.snapshot_dir(snap.index)
        for rel in rel_paths:
            src = src_root / pathlib.PurePosixPath(rel)
            dst = dest_dir / pathlib.PurePosixPath(rel)
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
    else:
        assert reader is not None
        export_git_files(reader, snap, rel_paths, dest_dir)


def read_snapshot_file_bytes(
    dataset: str,
    snap: SnapshotMeta,
    rel: str,
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
) -> bytes:
    if dataset == "S3":
        assert s3_gen is not None
        return (s3_gen.snapshot_dir(snap.index) / pathlib.PurePosixPath(rel)).read_bytes()
    assert reader is not None
    return reader.read_blob(snap.files[rel].blob_id)


def verify_b_reconstruction(
    seedarc_exe: pathlib.Path,
    b_archive: pathlib.Path,
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    extract_dir: pathlib.Path,
    jobs: int,
) -> dict:
    """Extract B and reconstruct the latest snapshot (s_last) byte-for-byte."""
    if extract_dir.exists():
        shutil.rmtree(extract_dir)
    r = run_cmd([str(seedarc_exe), "extract", str(b_archive), "-o", str(extract_dir), "--jobs", str(jobs)])
    if r.returncode != 0:
        return {"ok": False, "reason": f"extract rc={r.returncode}: {r.stderr.decode('utf-8', 'replace')}"}

    # Logical overlay: start with s01 files (at root, excluding s02..sNN dirs), then apply s02..sNN
    step_prefixes = {d.label for d in diffs[1:]}
    logical: Dict[str, pathlib.Path] = {}
    for p in extract_dir.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(extract_dir).as_posix()
        top = rel.split("/", 1)[0]
        if top not in step_prefixes:
            logical[rel] = p

    for d in diffs[1:]:
        for dp in d.deleted:
            logical.pop(dp, None)
        step_dir = extract_dir / d.label
        if step_dir.exists():
            for p in step_dir.rglob("*"):
                if p.is_file():
                    rel = p.relative_to(step_dir).as_posix()
                    logical[rel] = p

    target = snapshots[-1]
    expected_paths = set(target.files.keys())
    actual_paths = set(logical.keys())
    if expected_paths != actual_paths:
        shutil.rmtree(extract_dir, ignore_errors=True)
        return {
            "ok": False,
            "reason": f"path mismatch: missing={len(expected_paths - actual_paths)}, extra={len(actual_paths - expected_paths)}",
        }

    mismatches = 0
    for rel, entry in target.files.items():
        if sha256_file(logical[rel]) != entry.sha256:
            mismatches += 1
    shutil.rmtree(extract_dir, ignore_errors=True)
    return {"ok": mismatches == 0, "checked_files": len(expected_paths), "hash_mismatches": mismatches}


def _prune_empty_parents(path: pathlib.Path, stop_at: pathlib.Path) -> None:
    cur = path.parent
    while cur != stop_at and cur.is_relative_to(stop_at):
        try:
            cur.rmdir()
        except OSError:
            break
        cur = cur.parent


def measure_method_a_batch(
    *,
    writer: JsonlWriter,
    seedarc_exe: pathlib.Path,
    repo_dir: pathlib.Path,
    work_dir: pathlib.Path,
    dataset: str,
    combos: List[Tuple[str, str, Optional[set[int]]]],  # (tier, front_tables, allowed_0based_indices_or_None)
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
    jobs: int,
) -> None:
    """Measure Method A across all (tier, front_tables) combos with a single incremental checkout."""
    snap_tmp = work_dir / "tmp_snap_a"
    arc_dir = work_dir / "tmp_arc_a"
    if snap_tmp.exists():
        shutil.rmtree(snap_tmp)
    if arc_dir.exists():
        shutil.rmtree(arc_dir)
    arc_dir.mkdir(parents=True, exist_ok=True)

    totals: Dict[Tuple[str, str], dict] = {}
    for tier, ft, allowed in combos:
        totals[(tier, ft)] = {
            "snapshots_measured": 0,
            "is_full_21": allowed is None,
            "total_raw_bytes": 0,
            "total_archive_bytes": 0,
            "total_trailer_stored_bytes": 0,
            "all_verify_ok": True,
        }

    for idx0, (snap, diff) in enumerate(zip(snapshots, diffs)):
        if dataset == "S3":
            assert s3_gen is not None
            src_dir = s3_gen.snapshot_dir(snap.index)
        else:
            assert reader is not None
            if idx0 == 0:
                snap_tmp.mkdir(parents=True, exist_ok=True)
                export_git_files(reader, snap, snap.files.keys(), snap_tmp)
            else:
                for dp in diff.deleted:
                    p = snap_tmp / pathlib.PurePosixPath(dp)
                    p.unlink(missing_ok=True)
                    _prune_empty_parents(p, snap_tmp)
                export_git_files(reader, snap, diff.added + diff.modified, snap_tmp)
            # Sanity check: exact file count matches git tree
            disk_files = sum(1 for p in snap_tmp.rglob("*") if p.is_file())
            if disk_files != len(snap.files):
                raise RuntimeError(
                    f"Incremental checkout mismatch on {dataset}/{snap.label}: disk={disk_files} != expected={len(snap.files)}"
                )
            src_dir = snap_tmp

        for tier, ft, allowed in combos:
            if allowed is not None and idx0 not in allowed:
                continue
            arc_path = arc_dir / f"{dataset}_{tier}_{ft}_{snap.label}.sarc"
            arc_path.unlink(missing_ok=True)
            cmd = [
                str(seedarc_exe),
                "compress",
                str(src_dir),
                "-o",
                str(arc_path),
                "--format",
                "sarc2",
                "--tier",
                tier,
                "--jobs",
                str(jobs),
            ]
            if ft == "off":
                cmd.extend(["--front-tables", "off"])

            t0 = time.perf_counter()
            r = run_cmd(cmd)
            elapsed = time.perf_counter() - t0
            if r.returncode != 0:
                raise RuntimeError(
                    f"Method A compress failed on {dataset}/{tier}/{ft}/{snap.label}: {r.stderr.decode('utf-8', 'replace')}"
                )

            arc_bytes = arc_path.stat().st_size
            arc_sha = sha256_file(arc_path)
            desc = seedarc_describe(seedarc_exe, arc_path)
            verify_ok, verify_rc = seedarc_verify(seedarc_exe, arc_path, jobs)
            ft_actual = desc["generations"][0]["front_tables"]
            trailer_stored = desc.get("trailer_stored_bytes", 0)

            st = totals[(tier, ft)]
            st["snapshots_measured"] += 1
            st["total_raw_bytes"] += snap.total_bytes()
            st["total_archive_bytes"] += arc_bytes
            st["total_trailer_stored_bytes"] += trailer_stored
            st["all_verify_ok"] = st["all_verify_ok"] and verify_ok

            writer.write(
                {
                    "kind": "method_a_snapshot",
                    "dataset": dataset,
                    "tier": tier,
                    "front_tables_mode": ft,
                    "front_tables_actual": ft_actual,
                    "snapshot": snap.label,
                    "commit": snap.commit,
                    "files": len(snap.files),
                    "raw_bytes": snap.total_bytes(),
                    "manifest_sha256": snap.manifest_sha256(),
                    "archive_bytes": arc_bytes,
                    "trailer_stored_bytes": trailer_stored,
                    "archive_sha256": arc_sha,
                    "content_fingerprint": desc["generations"][0]["content_fingerprint"],
                    "verify_ok": verify_ok,
                    "verify_rc": verify_rc,
                    "wall_s_local_uncontrolled": round(elapsed, 3),
                    "cmd": sanitize_cmd(cmd, seedarc_exe, work_dir, repo_dir),
                }
            )
            arc_path.unlink(missing_ok=True)
        print(f"  [{dataset}] A {snap.label}/{len(snapshots):02d} done", flush=True)

    if snap_tmp.exists():
        shutil.rmtree(snap_tmp, ignore_errors=True)
    if arc_dir.exists():
        shutil.rmtree(arc_dir, ignore_errors=True)

    for tier, ft, _ in combos:
        st = totals[(tier, ft)]
        writer.write(
            {
                "kind": "method_a_summary",
                "dataset": dataset,
                "tier": tier,
                "front_tables_mode": ft,
                **st,
            }
        )


def measure_method_b(
    *,
    writer: JsonlWriter,
    seedarc_exe: pathlib.Path,
    zstd_exe: str,
    repo_dir: pathlib.Path,
    work_dir: pathlib.Path,
    dataset: str,
    tier: str,
    front_tables: str,  # "off" or "default"
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
    jobs: int,
    verify_reconstruct: bool = True,
) -> dict:
    b_dir = work_dir / f"b_{dataset}_{tier}_{front_tables}"
    if b_dir.exists():
        shutil.rmtree(b_dir)
    b_dir.mkdir(parents=True, exist_ok=True)
    b_archive = b_dir / f"{dataset}_{tier}_{front_tables}_history.sarc"
    stage_dir = work_dir / "tmp_stage_b"

    del_utf8_total = 0
    del_raw_est_total = 0
    del_zstd3_total = 0
    del_count_total = 0
    prev_size = 0
    step_deltas: List[dict] = []

    for snap, diff in zip(snapshots, diffs):
        if diff.step_index == 1:
            src_dir = export_snapshot_dir(dataset, snap, stage_dir, reader, s3_gen)
            cmd = [
                str(seedarc_exe),
                "compress",
                str(src_dir),
                "-o",
                str(b_archive),
                "--format",
                "sarc2",
                "--tier",
                tier,
                "--jobs",
                str(jobs),
            ]
            if front_tables == "off":
                cmd.extend(["--front-tables", "off"])
            t0 = time.perf_counter()
            r = run_cmd(cmd)
            elapsed = time.perf_counter() - t0
            if r.returncode != 0:
                raise RuntimeError(f"Method B initial compress failed: {r.stderr.decode('utf-8', 'replace')}")
            cur_size = b_archive.stat().st_size
            delta_bytes = cur_size
            del_info = {"count": 0, "utf8_bytes": 0, "raw_est_bytes": 0, "zstd3_bytes": 0}
            changed_paths = diff.added
        else:
            changed_paths = sorted(diff.added + diff.modified)
            del_info = estimate_deletion_list(diff.deleted, zstd_exe)
            del_count_total += del_info["count"]
            del_utf8_total += del_info["utf8_bytes"]
            del_raw_est_total += del_info["raw_est_bytes"]
            del_zstd3_total += del_info["zstd3_bytes"]

            if changed_paths:
                stage_subset_dir(dataset, snap, changed_paths, stage_dir, reader, s3_gen)
                cmd = [
                    str(seedarc_exe),
                    "append",
                    str(b_archive),
                    str(stage_dir),
                    "--in-place",
                    "--into",
                    diff.label,
                    "--tier",
                    tier,
                    "--jobs",
                    str(jobs),
                ]
                if front_tables == "off":
                    cmd.extend(["--front-tables", "off"])
                t0 = time.perf_counter()
                r = run_cmd(cmd)
                elapsed = time.perf_counter() - t0
                if r.returncode != 0:
                    raise RuntimeError(
                        f"Method B append failed on {dataset}/{tier}/{diff.label}: {r.stderr.decode('utf-8', 'replace')}"
                    )
                cur_size = b_archive.stat().st_size
                delta_bytes = cur_size - prev_size
            else:
                cmd = []
                elapsed = 0.0
                cur_size = prev_size
                delta_bytes = 0

        raw_added_bytes = sum(snap.files[p].size for p in diff.added)
        raw_mod_bytes = sum(snap.files[p].size for p in diff.modified)
        step_rec = {
            "kind": "method_b_step",
            "dataset": dataset,
            "tier": tier,
            "front_tables_mode": front_tables,
            "step": diff.step_index,
            "snapshot": diff.label,
            "commit": snap.commit,
            "added_files": len(diff.added),
            "modified_files": len(diff.modified),
            "deleted_files": len(diff.deleted),
            "unchanged_files": diff.unchanged,
            "raw_added_bytes": raw_added_bytes,
            "raw_modified_bytes": raw_mod_bytes,
            "archive_bytes_after": cur_size,
            "archive_delta_bytes": delta_bytes,
            "deletion_list": del_info,
            "exact_renames": diff.exact_renames,
            "exact_rename_bytes": diff.exact_rename_bytes,
            "reused_any_history": diff.reused_any_history,
            "reused_any_history_bytes": diff.reused_any_history_bytes,
            "mtime_only_changes": diff.mtime_only_changes,
            "wall_s_local_uncontrolled": round(elapsed, 3),
            "cmd": sanitize_cmd(cmd, seedarc_exe, work_dir, repo_dir) if cmd else [],
        }
        writer.write(step_rec)
        step_deltas.append(step_rec)
        prev_size = cur_size

    if stage_dir.exists():
        shutil.rmtree(stage_dir, ignore_errors=True)

    desc = seedarc_describe(seedarc_exe, b_archive)
    verify_ok, verify_rc = seedarc_verify(seedarc_exe, b_archive, jobs)
    b_sha = sha256_file(b_archive)
    ft_on_gens = sum(1 for g in desc["generations"] if g.get("front_tables"))

    reconstruct = {"ok": None, "skipped": True}
    if verify_reconstruct:
        reconstruct = verify_b_reconstruction(
            seedarc_exe, b_archive, snapshots, diffs, work_dir / "tmp_extract_b", jobs
        )

    b_archive.unlink(missing_ok=True)
    shutil.rmtree(b_dir, ignore_errors=True)

    summary = {
        "kind": "method_b_summary",
        "dataset": dataset,
        "tier": tier,
        "front_tables_mode": front_tables,
        "generations": len(desc["generations"]),
        "front_tables_on_generations": ft_on_gens,
        "archive_bytes": prev_size,
        "trailer_stored_bytes": desc.get("trailer_stored_bytes", 0),
        "deletion_count_total": del_count_total,
        "deletion_utf8_bytes": del_utf8_total,
        "deletion_raw_est_bytes": del_raw_est_total,
        "deletion_zstd3_bytes": del_zstd3_total,
        "total_with_del_raw_est": prev_size + del_raw_est_total,
        "total_with_del_zstd3": prev_size + del_zstd3_total,
        "archive_sha256": b_sha,
        "verify_ok": verify_ok,
        "verify_rc": verify_rc,
        "reconstruct_latest": reconstruct,
        "total_exact_renames": sum(d.exact_renames for d in diffs[1:]),
        "total_exact_rename_bytes": sum(d.exact_rename_bytes for d in diffs[1:]),
        "total_reused_any_history": sum(d.reused_any_history for d in diffs[1:]),
        "total_reused_any_history_bytes": sum(d.reused_any_history_bytes for d in diffs[1:]),
    }
    writer.write(summary)
    return summary


def measure_method_c(
    *,
    writer: JsonlWriter,
    seedarc_exe: pathlib.Path,
    repo_dir: pathlib.Path,
    work_dir: pathlib.Path,
    dataset: str,
    tier: str,
    front_tables: str,  # "off" or "default"
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
    jobs: int,
) -> dict:
    """Stage exact same set of file versions as B into one directory tree and compress once."""
    c_stage = work_dir / f"tmp_stage_c_{dataset}"
    if not c_stage.exists():
        c_stage.mkdir(parents=True, exist_ok=True)
        # s01 at root
        snap0 = snapshots[0]
        if dataset == "S3":
            assert s3_gen is not None
            src0 = s3_gen.snapshot_dir(1)
            for rel in snap0.files:
                dst = c_stage / pathlib.PurePosixPath(rel)
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src0 / pathlib.PurePosixPath(rel), dst)
        else:
            assert reader is not None
            export_git_files(reader, snap0, snap0.files.keys(), c_stage)
        # s02..sNN under sXX/
        for snap, diff in zip(snapshots[1:], diffs[1:]):
            changed = sorted(diff.added + diff.modified)
            if not changed:
                continue
            sub = c_stage / diff.label
            stage_subset_dir(dataset, snap, changed, sub, reader, s3_gen)

    arc_path = work_dir / f"c_{dataset}_{tier}_{front_tables}.sarc"
    arc_path.unlink(missing_ok=True)
    cmd = [
        str(seedarc_exe),
        "compress",
        str(c_stage),
        "-o",
        str(arc_path),
        "--format",
        "sarc2",
        "--tier",
        tier,
        "--jobs",
        str(jobs),
    ]
    if front_tables == "off":
        cmd.extend(["--front-tables", "off"])

    t0 = time.perf_counter()
    r = run_cmd(cmd)
    elapsed = time.perf_counter() - t0
    if r.returncode != 0:
        raise RuntimeError(f"Method C compress failed on {dataset}/{tier}: {r.stderr.decode('utf-8', 'replace')}")

    arc_bytes = arc_path.stat().st_size
    arc_sha = sha256_file(arc_path)
    desc = seedarc_describe(seedarc_exe, arc_path)
    verify_ok, verify_rc = seedarc_verify(seedarc_exe, arc_path, jobs)
    arc_path.unlink(missing_ok=True)

    summary = {
        "kind": "method_c_summary",
        "dataset": dataset,
        "tier": tier,
        "front_tables_mode": front_tables,
        "front_tables_actual": desc["generations"][0]["front_tables"],
        "files": desc["files"],
        "raw_bytes": desc["raw_bytes"],
        "alias_files": desc.get("alias_files", 0),
        "alias_bytes": desc.get("alias_bytes", 0),
        "archive_bytes": arc_bytes,
        "trailer_stored_bytes": desc.get("trailer_stored_bytes", 0),
        "archive_sha256": arc_sha,
        "content_fingerprint": desc["generations"][0]["content_fingerprint"],
        "verify_ok": verify_ok,
        "verify_rc": verify_rc,
        "wall_s_local_uncontrolled": round(elapsed, 3),
        "cmd": sanitize_cmd(cmd, seedarc_exe, work_dir, repo_dir),
    }
    writer.write(summary)
    return summary


def measure_method_d(
    *,
    writer: JsonlWriter,
    zstd_exe: str,
    work_dir: pathlib.Path,
    dataset: str,
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    reader: Optional[GitBlobReader],
    s3_gen: Optional[S3Generator],
    levels: List[int],
    verify_all_decodes: bool = True,
) -> dict:
    """Measure zstd --patch-from vs standalone zstd on all modified files (M)."""
    d_tmp = work_dir / f"tmp_d_{dataset}"
    if d_tmp.exists():
        shutil.rmtree(d_tmp)
    d_tmp.mkdir(parents=True, exist_ok=True)

    old_f = d_tmp / "old.bin"
    new_f = d_tmp / "new.bin"
    plain_f = d_tmp / "plain.zst"
    patch_f = d_tmp / "patch.zst"
    dec_f = d_tmp / "dec.bin"

    results_by_level: Dict[int, dict] = {}

    # Compute standalone zstd sizes for s01 and A using stdlib compression.zstd (fast, same libzstd)
    # and for M using exact zstd.exe CLI for apples-to-apples plain vs --patch-from.
    for lvl in levels:
        s01_zstd_bytes = 0
        if pyzstd is not None:
            for rel in snapshots[0].files:
                data = read_snapshot_file_bytes(dataset, snapshots[0], rel, reader, s3_gen)
                s01_zstd_bytes += len(pyzstd.compress(data, level=lvl))

        added_zstd_bytes_total = 0
        mod_raw_bytes_total = 0
        mod_plain_bytes_total = 0
        mod_patch_bytes_total = 0
        mod_best_bytes_total = 0  # sum(min(plain, patch))
        mod_count = 0
        decode_checked = 0
        decode_failed = 0
        per_step_stats = []
        # Also track per-path breakdown for S3 (so we can see sqlite vs log vs docx vs big binary!)
        by_category: Dict[str, Dict[str, int]] = {}

        for step_idx in range(1, len(snapshots)):
            prev_snap = snapshots[step_idx - 1]
            cur_snap = snapshots[step_idx]
            diff = diffs[step_idx]

            step_added_zstd = 0
            if pyzstd is not None:
                for rel in diff.added:
                    data = read_snapshot_file_bytes(dataset, cur_snap, rel, reader, s3_gen)
                    step_added_zstd += len(pyzstd.compress(data, level=lvl))
            added_zstd_bytes_total += step_added_zstd

            step_mod_raw = 0
            step_mod_plain = 0
            step_mod_patch = 0
            step_mod_best = 0

            for rel in diff.modified:
                old_bytes = read_snapshot_file_bytes(dataset, prev_snap, rel, reader, s3_gen)
                new_bytes = read_snapshot_file_bytes(dataset, cur_snap, rel, reader, s3_gen)
                old_f.write_bytes(old_bytes)
                new_f.write_bytes(new_bytes)

                r1 = run_cmd([zstd_exe, "-q", f"-{lvl}", "--long=27", "-f", str(new_f), "-o", str(plain_f)])
                if r1.returncode != 0:
                    raise RuntimeError(f"zstd plain failed on {rel}: {r1.stderr.decode('utf-8', 'replace')}")
                plain_sz = plain_f.stat().st_size

                r2 = run_cmd(
                    [zstd_exe, "-q", f"-{lvl}", "--long=27", f"--patch-from={old_f}", "-f", str(new_f), "-o", str(patch_f)]
                )
                if r2.returncode != 0:
                    raise RuntimeError(f"zstd patch failed on {rel}: {r2.stderr.decode('utf-8', 'replace')}")
                patch_sz = patch_f.stat().st_size

                if verify_all_decodes:
                    r3 = run_cmd(
                        [zstd_exe, "-q", "-d", "--long=27", f"--patch-from={old_f}", "-f", str(patch_f), "-o", str(dec_f)]
                    )
                    decode_checked += 1
                    if r3.returncode != 0 or dec_f.read_bytes() != new_bytes:
                        decode_failed += 1

                best_sz = min(plain_sz, patch_sz)
                step_mod_raw += len(new_bytes)
                step_mod_plain += plain_sz
                step_mod_patch += patch_sz
                step_mod_best += best_sz
                mod_count += 1

                if dataset == "S3":
                    cat = rel
                    c = by_category.setdefault(cat, {"count": 0, "raw": 0, "plain": 0, "patch": 0, "best": 0})
                    c["count"] += 1
                    c["raw"] += len(new_bytes)
                    c["plain"] += plain_sz
                    c["patch"] += patch_sz
                    c["best"] += best_sz

            mod_raw_bytes_total += step_mod_raw
            mod_plain_bytes_total += step_mod_plain
            mod_patch_bytes_total += step_mod_patch
            mod_best_bytes_total += step_mod_best
            per_step_stats.append(
                {
                    "step": diff.step_index,
                    "snapshot": diff.label,
                    "added_zstd_bytes": step_added_zstd,
                    "mod_files": len(diff.modified),
                    "mod_raw_bytes": step_mod_raw,
                    "mod_plain_bytes": step_mod_plain,
                    "mod_patch_bytes": step_mod_patch,
                    "mod_best_bytes": step_mod_best,
                }
            )

        rec = {
            "kind": "method_d_summary",
            "dataset": dataset,
            "zstd_level": lvl,
            "long_window_log": 27,
            "modified_files_total": mod_count,
            "modified_raw_bytes": mod_raw_bytes_total,
            "s01_zstd_bytes_stdlib": s01_zstd_bytes,
            "added_zstd_bytes_stdlib": added_zstd_bytes_total,
            "mod_plain_zstd_bytes": mod_plain_bytes_total,
            "mod_patch_zstd_bytes": mod_patch_bytes_total,
            "mod_best_zstd_bytes": mod_best_bytes_total,
            "mod_saving_bytes_raw": mod_plain_bytes_total - mod_patch_bytes_total,
            "mod_saving_bytes_best": mod_plain_bytes_total - mod_best_bytes_total,
            "mod_saving_ratio_best": (
                (mod_plain_bytes_total - mod_best_bytes_total) / mod_plain_bytes_total
                if mod_plain_bytes_total > 0
                else 0.0
            ),
            "full_zstd_plain_total": s01_zstd_bytes + added_zstd_bytes_total + mod_plain_bytes_total,
            "full_zstd_saving_ratio_best": (
                (mod_plain_bytes_total - mod_best_bytes_total)
                / (s01_zstd_bytes + added_zstd_bytes_total + mod_plain_bytes_total)
                if (s01_zstd_bytes + added_zstd_bytes_total + mod_plain_bytes_total) > 0
                else 0.0
            ),
            "decode_checked": decode_checked,
            "decode_failed": decode_failed,
            "per_step": per_step_stats,
            "by_file_s3": by_category if dataset == "S3" else {},
        }
        writer.write(rec)
        results_by_level[lvl] = rec

    shutil.rmtree(d_tmp, ignore_errors=True)
    return results_by_level


def measure_method_g(
    *,
    writer: JsonlWriter,
    work_dir: pathlib.Path,
    dataset: str,
    snapshots: List[SnapshotMeta],
    reader: GitBlobReader,
) -> dict:
    """Build an isolated bare git repo containing ONLY these 21 snapshots and run git repack."""
    g_repo = work_dir / f"tmp_git_g_{dataset}.git"
    if g_repo.exists():
        shutil.rmtree(g_repo)
    r_init = run_cmd(["git", "init", "--bare", "-q", str(g_repo)])
    if r_init.returncode != 0:
        raise RuntimeError(f"git init failed: {r_init.stderr.decode('utf-8', 'replace')}")

    # Stream snapshots into git fast-import
    fi = subprocess.Popen(
        ["git", "-C", str(g_repo), "fast-import", "--quiet"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        creationflags=LOW_PRIO_FLAGS,
    )
    assert fi.stdin is not None
    blob_marks: Dict[str, int] = {}
    next_mark = 1
    for snap in snapshots:
        for rel in sorted(snap.files):
            e = snap.files[rel]
            if e.blob_id not in blob_marks:
                data = reader.read_blob(e.blob_id)
                mark = next_mark
                next_mark += 1
                blob_marks[e.blob_id] = mark
                fi.stdin.write(f"blob\nmark :{mark}\ndata {len(data)}\n".encode("ascii"))
                fi.stdin.write(data)
                fi.stdin.write(b"\n")
        commit_ts = max((e.mtime for e in snap.files.values()), default=1700000000)
        msg = f"snapshot {snap.label} ({snap.commit})".encode("utf-8")
        fi.stdin.write(
            (
                f"commit refs/heads/main\n"
                f"committer SeedArc Bench <bench@local> {commit_ts} +0000\n"
                f"data {len(msg)}\n"
            ).encode("ascii")
        )
        fi.stdin.write(msg)
        fi.stdin.write(b"\ndeleteall\n")
        for rel in sorted(snap.files):
            e = snap.files[rel]
            mark = blob_marks[e.blob_id]
            # Quote path safely if needed
            qpath = rel.replace("\\", "\\\\").replace('"', '\\"')
            fi.stdin.write(f'M 100644 :{mark} "{qpath}"\n'.encode("utf-8"))
        fi.stdin.write(b"\n")
    fi.stdin.write(b"done\n")
    fi.stdin.close()
    _, err = fi.communicate()
    if fi.returncode != 0:
        raise RuntimeError(f"git fast-import failed ({fi.returncode}): {err.decode('utf-8', 'replace')}")

    def pack_bytes() -> Tuple[int, int]:
        pack_dir = g_repo / "objects" / "pack"
        pack_sz = sum(p.stat().st_size for p in pack_dir.glob("*.pack"))
        idx_sz = sum(p.stat().st_size for p in pack_dir.glob("*.idx"))
        return pack_sz, idx_sz

    # 1. Default repack
    r1 = run_cmd(["git", "-C", str(g_repo), "repack", "-a", "-d", "-q"])
    if r1.returncode != 0:
        raise RuntimeError(f"git repack default failed: {r1.stderr.decode('utf-8', 'replace')}")
    def_pack, def_idx = pack_bytes()

    # 2. Tight repack (--depth=250 --window=250 -f)
    r2 = run_cmd(["git", "-C", str(g_repo), "repack", "-a", "-d", "-f", "--depth=250", "--window=250", "-q"])
    if r2.returncode != 0:
        raise RuntimeError(f"git repack tight failed: {r2.stderr.decode('utf-8', 'replace')}")
    tight_pack, tight_idx = pack_bytes()

    # Verify with git fsck --full
    r_fsck = run_cmd(["git", "-C", str(g_repo), "fsck", "--full", "--strict"])
    fsck_ok = r_fsck.returncode == 0

    shutil.rmtree(g_repo, ignore_errors=True)

    rec = {
        "kind": "method_g_summary",
        "dataset": dataset,
        "snapshots": len(snapshots),
        "unique_blobs": len(blob_marks),
        "repack_default_pack_bytes": def_pack,
        "repack_default_idx_bytes": def_idx,
        "repack_default_total_bytes": def_pack + def_idx,
        "repack_tight_pack_bytes": tight_pack,
        "repack_tight_idx_bytes": tight_idx,
        "repack_tight_total_bytes": tight_pack + tight_idx,
        "fsck_ok": fsck_ok,
    }
    writer.write(rec)
    return rec


def main() -> int:
    ap = argparse.ArgumentParser(description="V2-F1 archive-history-r0 size measurement runner")
    ap.add_argument("--seedarc", type=pathlib.Path, required=True)
    ap.add_argument("--zstd", default="zstd")
    ap.add_argument("--repo", type=pathlib.Path, default=pathlib.Path("."))
    ap.add_argument("--work", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    ap.add_argument("--datasets", nargs="+", default=["S1", "S2", "S3"], choices=["S1", "S2", "S3"])
    ap.add_argument("--tiers", nargs="+", default=["fastest", "medium"], choices=["fastest", "medium"])
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--smoke", action="store_true")
    args = ap.parse_args()

    seedarc_exe = args.seedarc.resolve()
    repo_dir = args.repo.resolve()
    work_dir = args.work.resolve()
    out_path = args.out.resolve()

    if out_path.exists():
        out_path.unlink()
    work_dir.mkdir(parents=True, exist_ok=True)
    writer = JsonlWriter(out_path)

    # Record run metadata (without local paths or usernames)
    zstd_ver = run_cmd([args.zstd, "--version"]).stdout.decode("utf-8", "replace").strip()
    seedarc_ver = run_cmd([str(seedarc_exe), "--version"]).stdout.decode("utf-8", "replace").strip()
    git_ver = run_cmd(["git", "--version"]).stdout.decode("utf-8", "replace").strip()
    head_commit = run_cmd(["git", "-C", str(repo_dir), "rev-parse", "HEAD"]).stdout.decode("ascii").strip()

    writer.write(
        {
            "kind": "run_header",
            "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "smoke": args.smoke,
            "datasets": args.datasets,
            "tiers": args.tiers,
            "jobs": args.jobs,
            "repo_head": head_commit,
            "base_commit": BASE_COMMIT,
            "s3_seed": S3_SEED,
            "seedarc_version": seedarc_ver,
            "seedarc_sha256": sha256_file(seedarc_exe),
            "zstd_version": zstd_ver,
            "git_version": git_ver,
            "python_version": platform.python_version(),
            "os": platform.platform(),
            "cpu_count": os.cpu_count(),
            "low_priority": LOW_PRIO_FLAGS != 0,
            "scripts_sha256": {
                "history_datasets.py": sha256_file(SCRIPT_DIR / "history_datasets.py"),
                "history_measure.py": sha256_file(SCRIPT_DIR / "history_measure.py"),
            },
        }
    )

    s3_gen: Optional[S3Generator] = None
    with GitBlobReader(repo_dir) as reader:
        for ds in args.datasets:
            print(f"\n=== Preparing dataset {ds} (smoke={args.smoke}) ===", flush=True)
            if ds in ("S1", "S2"):
                snaps = load_git_snapshots(repo_dir, ds, reader, smoke=args.smoke)
            else:
                s3_gen = S3Generator(work_dir / "s3_cache", smoke=args.smoke)
                snaps = s3_gen.build_all()

            diffs = compute_step_diffs(snaps)
            writer.write(
                {
                    "kind": "dataset_summary",
                    "dataset": ds,
                    "snapshots": len(snaps),
                    "commits": [s.commit for s in snaps],
                    "s01_files": len(snaps[0].files),
                    "s01_raw_bytes": snaps[0].total_bytes(),
                    "last_files": len(snaps[-1].files),
                    "last_raw_bytes": snaps[-1].total_bytes(),
                    "sum_raw_bytes": sum(s.total_bytes() for s in snaps),
                    "sum_added_files": sum(len(d.added) for d in diffs[1:]),
                    "sum_modified_files": sum(len(d.modified) for d in diffs[1:]),
                    "sum_deleted_files": sum(len(d.deleted) for d in diffs[1:]),
                    "sum_exact_renames": sum(d.exact_renames for d in diffs[1:]),
                    "sum_exact_rename_bytes": sum(d.exact_rename_bytes for d in diffs[1:]),
                    "sum_reused_any_history": sum(d.reused_any_history for d in diffs[1:]),
                    "sum_reused_any_history_bytes": sum(d.reused_any_history_bytes for d in diffs[1:]),
                    "sum_mtime_only_changes": sum(d.mtime_only_changes for d in diffs[1:]),
                    "avg_file_bytes_all_snaps": round(
                        sum(s.total_bytes() for s in snaps) / max(1, sum(len(s.files) for s in snaps)), 2
                    ),
                }
            )

            # Method A across all (tier, front_tables) combos using one incremental checkout
            a_combos: List[Tuple[str, str, Optional[set[int]]]] = []
            for tier in args.tiers:
                a_combos.append((tier, "off", None))
                if ds in ("S1", "S2") and tier == "medium" and not args.smoke:
                    a_combos.append((tier, "default", {0, len(snaps) - 1}))
                else:
                    a_combos.append((tier, "default", None))
            print(f"[{ds}] Method A (all combos, incremental checkout)...", flush=True)
            measure_method_a_batch(
                writer=writer,
                seedarc_exe=seedarc_exe,
                repo_dir=repo_dir,
                work_dir=work_dir,
                dataset=ds,
                combos=a_combos,
                snapshots=snaps,
                diffs=diffs,
                reader=reader if ds != "S3" else None,
                s3_gen=s3_gen if ds == "S3" else None,
                jobs=args.jobs,
            )

            for tier in args.tiers:
                print(f"[{ds}][{tier}] Method B (front-tables off, in-place)...", flush=True)
                measure_method_b(
                    writer=writer,
                    seedarc_exe=seedarc_exe,
                    zstd_exe=args.zstd,
                    repo_dir=repo_dir,
                    work_dir=work_dir,
                    dataset=ds,
                    tier=tier,
                    front_tables="off",
                    snapshots=snaps,
                    diffs=diffs,
                    reader=reader if ds != "S3" else None,
                    s3_gen=s3_gen if ds == "S3" else None,
                    jobs=args.jobs,
                    verify_reconstruct=True,
                )

                print(f"[{ds}][{tier}] Method C (front-tables off)...", flush=True)
                measure_method_c(
                    writer=writer,
                    seedarc_exe=seedarc_exe,
                    repo_dir=repo_dir,
                    work_dir=work_dir,
                    dataset=ds,
                    tier=tier,
                    front_tables="off",
                    snapshots=snaps,
                    diffs=diffs,
                    reader=reader if ds != "S3" else None,
                    s3_gen=s3_gen if ds == "S3" else None,
                    jobs=args.jobs,
                )

                # Separate default --front-tables overhead recording (not part of pass/fail gates)
                print(f"[{ds}][{tier}] Default front-tables overhead (B, C)...", flush=True)
                measure_method_b(
                    writer=writer,
                    seedarc_exe=seedarc_exe,
                    zstd_exe=args.zstd,
                    repo_dir=repo_dir,
                    work_dir=work_dir,
                    dataset=ds,
                    tier=tier,
                    front_tables="default",
                    snapshots=snaps,
                    diffs=diffs,
                    reader=reader if ds != "S3" else None,
                    s3_gen=s3_gen if ds == "S3" else None,
                    jobs=args.jobs,
                    verify_reconstruct=False,
                )
                measure_method_c(
                    writer=writer,
                    seedarc_exe=seedarc_exe,
                    repo_dir=repo_dir,
                    work_dir=work_dir,
                    dataset=ds,
                    tier=tier,
                    front_tables="default",
                    snapshots=snaps,
                    diffs=diffs,
                    reader=reader if ds != "S3" else None,
                    s3_gen=s3_gen if ds == "S3" else None,
                    jobs=args.jobs,
                )

            # Cleanup C staging for this dataset
            c_stage = work_dir / f"tmp_stage_c_{ds}"
            if c_stage.exists():
                shutil.rmtree(c_stage, ignore_errors=True)

            print(f"[{ds}] Method D (zstd --patch-from, levels 3 & 9)...", flush=True)
            measure_method_d(
                writer=writer,
                zstd_exe=args.zstd,
                work_dir=work_dir,
                dataset=ds,
                snapshots=snaps,
                diffs=diffs,
                reader=reader if ds != "S3" else None,
                s3_gen=s3_gen if ds == "S3" else None,
                levels=[3, 9],
                verify_all_decodes=True,
            )

            if ds in ("S1", "S2"):
                print(f"[{ds}] Method G (isolated git repack)...", flush=True)
                measure_method_g(
                    writer=writer,
                    work_dir=work_dir,
                    dataset=ds,
                    snapshots=snaps,
                    reader=reader,
                )

            if ds == "S3" and s3_gen is not None:
                # Keep S3 clean after measuring
                shutil.rmtree(work_dir / "s3_cache", ignore_errors=True)

    writer.write(
        {
            "kind": "run_footer",
            "finished_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        }
    )
    print("\nAll measurements finished cleanly.", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
