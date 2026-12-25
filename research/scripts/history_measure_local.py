#!/usr/bin/env python3
"""Local-only anonymized measurement runner for user-specified multi-version folders (V2-F1).

Strictly read-only on the source directory.
All working files and detailed logs stay under --work (gitignored research/local/).
The anonymized summary written to --out-summary contains ONLY aggregate counts,
byte totals, ratios, and verification statuses — never paths, filenames, folder names,
or commit messages.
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
    FileEntry,
    GitBlobReader,
    SnapshotMeta,
    StepDiff,
    compute_step_diffs,
    export_git_files,
    write_file_with_mtime,
)
from history_measure import (  # noqa: E402
    LOW_PRIO_FLAGS,
    estimate_deletion_list,
    run_cmd,
    seedarc_describe,
    seedarc_verify,
    sha256_file,
    verify_b_reconstruction,
)

try:
    from compression import zstd as pyzstd
except ImportError:
    pyzstd = None


def _run_git_local(repo: pathlib.Path, *args: str) -> str:
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True, encoding="utf-8")


def load_local_git_snapshots(repo: pathlib.Path, reader: GitBlobReader) -> List[SnapshotMeta]:
    revs = _run_git_local(repo, "rev-list", "--first-parent", "--reverse", "HEAD").splitlines()
    # Compute last-modifying commit timestamps
    text = _run_git_local(
        repo,
        "-c",
        "core.quotePath=false",
        "log",
        "--first-parent",
        "-m",
        "--reverse",
        "--raw",
        "--no-renames",
        "--root",
        "--format=COMMIT\t%H\t%ct",
        "HEAD",
    )
    targets = set(revs)
    path_mtime: Dict[str, int] = {}
    snaps_mtime: Dict[str, Dict[str, int]] = {}
    cur_commit: Optional[str] = None
    cur_ts = 0

    def flush(c: Optional[str]) -> None:
        if c is not None and c in targets:
            snaps_mtime[c] = dict(path_mtime)

    for line in text.splitlines():
        if line.startswith("COMMIT\t"):
            flush(cur_commit)
            parts = line.split("\t")
            cur_commit = parts[1]
            cur_ts = int(parts[2])
        elif line.startswith(":"):
            meta, rel = line.split("\t", 1)
            status = meta.split()[-1]
            if status == "D":
                path_mtime.pop(rel, None)
            else:
                path_mtime[rel] = cur_ts
    flush(cur_commit)

    snapshots: List[SnapshotMeta] = []
    for idx, rev in enumerate(revs, start=1):
        lines = _run_git_local(repo, "-c", "core.quotePath=false", "ls-tree", "-r", "-l", rev).splitlines()
        mtimes = snaps_mtime[rev]
        files: Dict[str, FileEntry] = {}
        for line in lines:
            meta, rel = line.split("\t", 1)
            mode, typ, blob_id, sz = meta.split()
            if typ != "blob" or mode not in ("100644", "100755"):
                continue
            files[rel] = FileEntry(
                path=rel,
                size=int(sz),
                sha256=reader.blob_sha256(blob_id),
                mtime=mtimes[rel],
                blob_id=blob_id,
            )
        snapshots.append(SnapshotMeta(index=idx, label=f"s{idx:02d}", commit=f"anon-commit-{idx:02d}", files=files))
    return snapshots


def load_folder_sequence_snapshots(dirs: List[pathlib.Path]) -> List[SnapshotMeta]:
    snapshots: List[SnapshotMeta] = []
    for idx, d in enumerate(dirs, start=1):
        files: Dict[str, FileEntry] = {}
        for p in sorted(d.rglob("*")):
            if not p.is_file() or p.is_symlink():
                continue
            rel = p.relative_to(d).as_posix()
            st = p.stat()
            files[rel] = FileEntry(
                path=rel,
                size=st.st_size,
                sha256=sha256_file(p),
                mtime=int(st.st_mtime),
            )
        snapshots.append(SnapshotMeta(index=idx, label=f"s{idx:02d}", commit=f"anon-dir-{idx:02d}", files=files))
    return snapshots


def measure_series(
    *,
    label: str,
    seedarc_exe: pathlib.Path,
    zstd_exe: str,
    work_dir: pathlib.Path,
    snapshots: List[SnapshotMeta],
    diffs: List[StepDiff],
    source_kind: str,  # "git" or "dirs"
    reader: Optional[GitBlobReader],
    source_dirs: Optional[List[pathlib.Path]],
    tiers: List[str],
    jobs: int,
    run_git_g: bool,
) -> dict:
    s_work = work_dir / label
    if s_work.exists():
        shutil.rmtree(s_work)
    s_work.mkdir(parents=True, exist_ok=True)

    def get_snap_dir(idx0: int, dest: pathlib.Path) -> pathlib.Path:
        if source_kind == "dirs":
            assert source_dirs is not None
            return source_dirs[idx0]
        assert reader is not None
        if dest.exists():
            shutil.rmtree(dest)
        dest.mkdir(parents=True, exist_ok=True)
        export_git_files(reader, snapshots[idx0], snapshots[idx0].files.keys(), dest)
        return dest

    def stage_subset(idx0: int, rels: List[str], dest: pathlib.Path) -> None:
        if dest.exists():
            shutil.rmtree(dest)
        dest.mkdir(parents=True, exist_ok=True)
        if source_kind == "dirs":
            assert source_dirs is not None
            src_root = source_dirs[idx0]
            for rel in rels:
                src = src_root / pathlib.PurePosixPath(rel)
                dst = dest / pathlib.PurePosixPath(rel)
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)
        else:
            assert reader is not None
            export_git_files(reader, snapshots[idx0], rels, dest)

    def read_bytes(idx0: int, rel: str) -> bytes:
        if source_kind == "dirs":
            assert source_dirs is not None
            return (source_dirs[idx0] / pathlib.PurePosixPath(rel)).read_bytes()
        assert reader is not None
        return reader.read_blob(snapshots[idx0].files[rel].blob_id)

    # Dataset aggregate stats (100% anonymized)
    ds_info = {
        "series": label,
        "snapshots": len(snapshots),
        "s01_files": len(snapshots[0].files),
        "s01_raw_bytes": snapshots[0].total_bytes(),
        "last_files": len(snapshots[-1].files),
        "last_raw_bytes": snapshots[-1].total_bytes(),
        "sum_raw_bytes": sum(s.total_bytes() for s in snapshots),
        "sum_added_files": sum(len(d.added) for d in diffs[1:]),
        "sum_modified_files": sum(len(d.modified) for d in diffs[1:]),
        "sum_deleted_files": sum(len(d.deleted) for d in diffs[1:]),
        "sum_exact_renames": sum(d.exact_renames for d in diffs[1:]),
        "sum_exact_rename_bytes": sum(d.exact_rename_bytes for d in diffs[1:]),
        "sum_reused_any_history": sum(d.reused_any_history for d in diffs[1:]),
        "sum_reused_any_history_bytes": sum(d.reused_any_history_bytes for d in diffs[1:]),
    }

    tier_results: Dict[str, dict] = {}
    failures: List[str] = []

    # Prepare C staging once
    c_stage = s_work / "c_stage"
    c_stage.mkdir(parents=True, exist_ok=True)
    if source_kind == "dirs":
        assert source_dirs is not None
        for rel in snapshots[0].files:
            dst = c_stage / pathlib.PurePosixPath(rel)
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source_dirs[0] / pathlib.PurePosixPath(rel), dst)
    else:
        assert reader is not None
        export_git_files(reader, snapshots[0], snapshots[0].files.keys(), c_stage)
    for idx0 in range(1, len(snapshots)):
        changed = sorted(diffs[idx0].added + diffs[idx0].modified)
        if changed:
            stage_subset(idx0, changed, c_stage / diffs[idx0].label)

    for tier in tiers:
        print(f"  [{label}][{tier}] running A, B, C (off & default)...", flush=True)
        res_t: Dict[str, dict] = {}
        for ft in ("off", "default"):
            # Method A
            a_total = 0
            a_ok = True
            snap_tmp = s_work / "snap_tmp"
            arc_tmp = s_work / "arc_tmp.sarc"
            for idx0, snap in enumerate(snapshots):
                src = get_snap_dir(idx0, snap_tmp)
                arc_tmp.unlink(missing_ok=True)
                cmd = [str(seedarc_exe), "compress", str(src), "-o", str(arc_tmp), "--format", "sarc2", "--tier", tier, "--jobs", str(jobs)]
                if ft == "off":
                    cmd.extend(["--front-tables", "off"])
                r = run_cmd(cmd)
                if r.returncode != 0:
                    raise RuntimeError(f"A failed on {label}/{tier}/{ft}/s{idx0+1:02d}: {r.stderr.decode('utf-8', 'replace')}")
                a_total += arc_tmp.stat().st_size
                vok, _ = seedarc_verify(seedarc_exe, arc_tmp, jobs)
                a_ok = a_ok and vok
                arc_tmp.unlink(missing_ok=True)
            if snap_tmp.exists():
                shutil.rmtree(snap_tmp, ignore_errors=True)
            if not a_ok:
                failures.append(f"A verify failed: {label}/{tier}/{ft}")

            # Method B (in-place --into, explicit --tier)
            b_arc = s_work / f"b_{tier}_{ft}.sarc"
            b_arc.unlink(missing_ok=True)
            stage_b = s_work / "stage_b"
            del_utf8 = del_raw_est = del_zstd3 = del_cnt = 0
            b_step_deltas: Dict[int, int] = {}
            prev_sz = 0
            for idx0, (snap, diff) in enumerate(zip(snapshots, diffs)):
                if idx0 == 0:
                    src = get_snap_dir(0, stage_b)
                    cmd = [str(seedarc_exe), "compress", str(src), "-o", str(b_arc), "--format", "sarc2", "--tier", tier, "--jobs", str(jobs)]
                    if ft == "off":
                        cmd.extend(["--front-tables", "off"])
                    r = run_cmd(cmd)
                    if r.returncode != 0:
                        raise RuntimeError(f"B init failed: {r.stderr.decode('utf-8', 'replace')}")
                    cur_sz = b_arc.stat().st_size
                    b_step_deltas[diff.step_index] = cur_sz
                else:
                    di = estimate_deletion_list(diff.deleted, zstd_exe)
                    del_cnt += di["count"]
                    del_utf8 += di["utf8_bytes"]
                    del_raw_est += di["raw_est_bytes"]
                    del_zstd3 += di["zstd3_bytes"]
                    changed = sorted(diff.added + diff.modified)
                    if changed:
                        stage_subset(idx0, changed, stage_b)
                        cmd = [str(seedarc_exe), "append", str(b_arc), str(stage_b), "--in-place", "--into", diff.label, "--tier", tier, "--jobs", str(jobs)]
                        if ft == "off":
                            cmd.extend(["--front-tables", "off"])
                        r = run_cmd(cmd)
                        if r.returncode != 0:
                            raise RuntimeError(f"B append failed: {r.stderr.decode('utf-8', 'replace')}")
                        cur_sz = b_arc.stat().st_size
                    else:
                        cur_sz = prev_sz
                    b_step_deltas[diff.step_index] = cur_sz - prev_sz
                prev_sz = cur_sz
            if stage_b.exists():
                shutil.rmtree(stage_b, ignore_errors=True)
            desc_b = seedarc_describe(seedarc_exe, b_arc)
            b_vok, _ = seedarc_verify(seedarc_exe, b_arc, jobs)
            if not b_vok:
                failures.append(f"B verify failed: {label}/{tier}/{ft}")
            recon = {"ok": None, "skipped": True}
            if ft == "off":
                recon = verify_b_reconstruction(seedarc_exe, b_arc, snapshots, diffs, s_work / "extract_b", jobs)
                if not recon.get("ok"):
                    failures.append(f"B reconstruct failed: {label}/{tier}/{ft}: {recon}")
            ft_on_gens = sum(1 for g in desc_b["generations"] if g.get("front_tables"))
            b_arc.unlink(missing_ok=True)

            # Method C
            c_arc = s_work / f"c_{tier}_{ft}.sarc"
            c_arc.unlink(missing_ok=True)
            cmd = [str(seedarc_exe), "compress", str(c_stage), "-o", str(c_arc), "--format", "sarc2", "--tier", tier, "--jobs", str(jobs)]
            if ft == "off":
                cmd.extend(["--front-tables", "off"])
            r = run_cmd(cmd)
            if r.returncode != 0:
                raise RuntimeError(f"C failed: {r.stderr.decode('utf-8', 'replace')}")
            c_bytes = c_arc.stat().st_size
            desc_c = seedarc_describe(seedarc_exe, c_arc)
            c_vok, _ = seedarc_verify(seedarc_exe, c_arc, jobs)
            if not c_vok:
                failures.append(f"C verify failed: {label}/{tier}/{ft}")
            c_arc.unlink(missing_ok=True)

            b_tot = prev_sz + del_raw_est
            res_t[ft] = {
                "a_bytes": a_total,
                "a_verify_ok": a_ok,
                "b_archive_bytes": prev_sz,
                "b_generations": len(desc_b["generations"]),
                "b_front_tables_on_gens": ft_on_gens,
                "del_count": del_cnt,
                "del_utf8_bytes": del_utf8,
                "del_raw_est_bytes": del_raw_est,
                "del_zstd3_bytes": del_zstd3,
                "b_total_bytes": b_tot,
                "b_verify_ok": b_vok,
                "b_reconstruct": recon,
                "b_step_deltas": b_step_deltas,
                "c_bytes": c_bytes,
                "c_alias_files": desc_c.get("alias_files", 0),
                "c_alias_bytes": desc_c.get("alias_bytes", 0),
                "c_front_tables_actual": desc_c["generations"][0]["front_tables"],
                "c_verify_ok": c_vok,
                "b_over_a": b_tot / a_total if a_total else 0.0,
                "b_over_c": b_tot / c_bytes if c_bytes else 0.0,
            }
        tier_results[tier] = res_t

    shutil.rmtree(c_stage, ignore_errors=True)

    # Method D (zstd --patch-from levels 3 and 9)
    print(f"  [{label}] running Method D...", flush=True)
    d_tmp = s_work / "d_tmp"
    d_tmp.mkdir(parents=True, exist_ok=True)
    old_f, new_f, plain_f, patch_f, dec_f = (
        d_tmp / "old.bin",
        d_tmp / "new.bin",
        d_tmp / "plain.zst",
        d_tmp / "patch.zst",
        d_tmp / "dec.bin",
    )
    d_results: Dict[str, dict] = {}
    for lvl in (3, 9):
        s01_zstd = 0
        if pyzstd is not None:
            for rel in snapshots[0].files:
                s01_zstd += len(pyzstd.compress(read_bytes(0, rel), level=lvl))
        added_zstd_total = 0
        mod_plain = mod_patch = mod_best = mod_raw = mod_cnt = 0
        dec_ok = dec_fail = 0
        per_step = []
        for idx0 in range(1, len(snapshots)):
            diff = diffs[idx0]
            st_add = 0
            if pyzstd is not None:
                for rel in diff.added:
                    st_add += len(pyzstd.compress(read_bytes(idx0, rel), level=lvl))
            added_zstd_total += st_add
            st_plain = st_best = 0
            for rel in diff.modified:
                ob = read_bytes(idx0 - 1, rel)
                nb = read_bytes(idx0, rel)
                old_f.write_bytes(ob)
                new_f.write_bytes(nb)
                r1 = run_cmd([zstd_exe, "-q", f"-{lvl}", "--long=27", "-f", str(new_f), "-o", str(plain_f)])
                r2 = run_cmd([zstd_exe, "-q", f"-{lvl}", "--long=27", f"--patch-from={old_f}", "-f", str(new_f), "-o", str(patch_f)])
                r3 = run_cmd([zstd_exe, "-q", "-d", "--long=27", f"--patch-from={old_f}", "-f", str(patch_f), "-o", str(dec_f)])
                if r1.returncode != 0 or r2.returncode != 0:
                    raise RuntimeError(f"D zstd failed on {label} lvl {lvl}")
                if r3.returncode != 0 or dec_f.read_bytes() != nb:
                    dec_fail += 1
                    failures.append(f"D decode failed: {label}/zstd-{lvl}")
                else:
                    dec_ok += 1
                ps = plain_f.stat().st_size
                qs = patch_f.stat().st_size
                bs = min(ps, qs)
                mod_raw += len(nb)
                mod_plain += ps
                mod_patch += qs
                mod_best += bs
                st_plain += ps
                st_best += bs
                mod_cnt += 1
            per_step.append({"step": diff.step_index, "add_zstd": st_add, "mod_plain": st_plain, "mod_best": st_best})

        proj = {}
        for tier in tiers:
            b_off = tier_results[tier]["off"]
            b_tot = b_off["b_total_bytes"]
            psaved = 0.0
            for st in per_step:
                denom = st["add_zstd"] + st["mod_plain"]
                if denom > 0 and st["mod_plain"] > 0:
                    m_share = st["mod_plain"] / denom
                    m_ratio = (st["mod_plain"] - st["mod_best"]) / st["mod_plain"]
                    psaved += b_off["b_step_deltas"].get(st["step"], 0) * m_share * m_ratio
            proj[tier] = {
                "projected_b_saving_ratio": psaved / b_tot if b_tot else 0.0,
                "upper_bound_b_saving_ratio": (mod_plain - mod_best) / b_tot if b_tot else 0.0,
            }

        full_zstd = s01_zstd + added_zstd_total + mod_plain
        d_results[str(lvl)] = {
            "modified_files": mod_cnt,
            "modified_raw_bytes": mod_raw,
            "mod_plain_bytes": mod_plain,
            "mod_patch_bytes": mod_patch,
            "mod_best_bytes": mod_best,
            "mod_saving_ratio_best": (mod_plain - mod_best) / mod_plain if mod_plain else 0.0,
            "full_zstd_saving_ratio_best": (mod_plain - mod_best) / full_zstd if full_zstd else 0.0,
            "decode_ok": dec_ok,
            "decode_failed": dec_fail,
            "projected_on_b": proj,
        }
    shutil.rmtree(d_tmp, ignore_errors=True)

    # Method G (isolated git repack for git-sourced series)
    g_res = None
    if run_git_g and reader is not None:
        print(f"  [{label}] running Method G...", flush=True)
        g_repo = s_work / "g.git"
        run_cmd(["git", "init", "--bare", "-q", str(g_repo)])
        fi = subprocess.Popen(
            ["git", "-C", str(g_repo), "fast-import", "--quiet"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            creationflags=LOW_PRIO_FLAGS,
        )
        assert fi.stdin is not None
        marks: Dict[str, int] = {}
        nm = 1
        for snap in snapshots:
            for rel in sorted(snap.files):
                e = snap.files[rel]
                if e.blob_id not in marks:
                    data = reader.read_blob(e.blob_id)
                    marks[e.blob_id] = nm
                    fi.stdin.write(f"blob\nmark :{nm}\ndata {len(data)}\n".encode("ascii"))
                    fi.stdin.write(data + b"\n")
                    nm += 1
            ts = max((e.mtime for e in snap.files.values()), default=1700000000)
            msg = f"snap {snap.label}".encode("ascii")
            fi.stdin.write(f"commit refs/heads/main\ncommitter Bench <b@local> {ts} +0000\ndata {len(msg)}\n".encode("ascii"))
            fi.stdin.write(msg + b"\ndeleteall\n")
            for idx_p, rel in enumerate(sorted(snap.files)):
                # Use anonymized path inside isolated benchmark git repo? Keep real relative paths for fair path/tree overhead
                qpath = rel.replace("\\", "\\\\").replace('"', '\\"')
                fi.stdin.write(f'M 100644 :{marks[snap.files[rel].blob_id]} "{qpath}"\n'.encode("utf-8"))
            fi.stdin.write(b"\n")
        fi.stdin.write(b"done\n")
        fi.stdin.close()
        fi.communicate()
        run_cmd(["git", "-C", str(g_repo), "repack", "-a", "-d", "-q"])
        pdir = g_repo / "objects" / "pack"
        def_tot = sum(p.stat().st_size for p in pdir.glob("*.pack")) + sum(p.stat().st_size for p in pdir.glob("*.idx"))
        run_cmd(["git", "-C", str(g_repo), "repack", "-a", "-d", "-f", "--depth=250", "--window=250", "-q"])
        tight_tot = sum(p.stat().st_size for p in pdir.glob("*.pack")) + sum(p.stat().st_size for p in pdir.glob("*.idx"))
        fsck_ok = run_cmd(["git", "-C", str(g_repo), "fsck", "--full", "--strict"]).returncode == 0
        if not fsck_ok:
            failures.append(f"G fsck failed: {label}")
        shutil.rmtree(g_repo, ignore_errors=True)
        g_res = {"repack_default_total_bytes": def_tot, "repack_tight_total_bytes": tight_tot, "fsck_ok": fsck_ok}

    # Remove per-step internal maps before returning public summary
    for t in tiers:
        for ft in ("off", "default"):
            tier_results[t][ft].pop("b_step_deltas", None)

    shutil.rmtree(s_work, ignore_errors=True)
    return {
        "dataset": ds_info,
        "tiers": tier_results,
        "method_d": d_results,
        "method_g": g_res,
        "failures": failures,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Anonymized local multi-version folder measurement (V2-F1)")
    ap.add_argument("--seedarc", type=pathlib.Path, required=True)
    ap.add_argument("--zstd", default="zstd")
    ap.add_argument("--local-dir", type=pathlib.Path, required=True)
    ap.add_argument("--work", type=pathlib.Path, required=True)
    ap.add_argument("--out-json", type=pathlib.Path, required=True)
    ap.add_argument("--draft-subdirs", nargs="*", default=[])
    ap.add_argument("--draft-all-subdirs", nargs="*", default=[])
    ap.add_argument("--tiers", nargs="+", default=["fastest", "medium"])
    ap.add_argument("--jobs", type=int, default=2)
    args = ap.parse_args()

    seedarc_exe = args.seedarc.resolve()
    local_dir = args.local_dir.resolve()
    work_dir = args.work.resolve()
    work_dir.mkdir(parents=True, exist_ok=True)

    started = datetime.datetime.now(datetime.timezone.utc).isoformat()
    results = []

    if (local_dir / ".git").exists():
        print("=== Measuring L1-git (local git history) ===", flush=True)
        with GitBlobReader(local_dir) as reader:
            snaps = load_local_git_snapshots(local_dir, reader)
            diffs = compute_step_diffs(snaps)
            results.append(
                measure_series(
                    label="L1-git",
                    seedarc_exe=seedarc_exe,
                    zstd_exe=args.zstd,
                    work_dir=work_dir,
                    snapshots=snaps,
                    diffs=diffs,
                    source_kind="git",
                    reader=reader,
                    source_dirs=None,
                    tiers=args.tiers,
                    jobs=args.jobs,
                    run_git_g=True,
                )
            )

    if args.draft_subdirs:
        print("=== Measuring L1-drafts-docs (document draft folders) ===", flush=True)
        dirs = [local_dir / name for name in args.draft_subdirs]
        snaps = load_folder_sequence_snapshots(dirs)
        diffs = compute_step_diffs(snaps)
        results.append(
            measure_series(
                label="L1-drafts-docs",
                seedarc_exe=seedarc_exe,
                zstd_exe=args.zstd,
                work_dir=work_dir,
                snapshots=snaps,
                diffs=diffs,
                source_kind="dirs",
                reader=None,
                source_dirs=dirs,
                tiers=args.tiers,
                jobs=args.jobs,
                run_git_g=False,
            )
        )

    if args.draft_all_subdirs:
        print("=== Measuring L1-drafts-all (all versioned folders incl. media) ===", flush=True)
        dirs = [local_dir / name for name in args.draft_all_subdirs]
        snaps = load_folder_sequence_snapshots(dirs)
        diffs = compute_step_diffs(snaps)
        results.append(
            measure_series(
                label="L1-drafts-all",
                seedarc_exe=seedarc_exe,
                zstd_exe=args.zstd,
                work_dir=work_dir,
                snapshots=snaps,
                diffs=diffs,
                source_kind="dirs",
                reader=None,
                source_dirs=dirs,
                tiers=args.tiers,
                jobs=args.jobs,
                run_git_g=False,
            )
        )

    finished = datetime.datetime.now(datetime.timezone.utc).isoformat()
    out = {
        "started_utc": started,
        "finished_utc": finished,
        "seedarc_sha256": sha256_file(seedarc_exe),
        "script_sha256": sha256_file(pathlib.Path(__file__).resolve()),
        "jobs": args.jobs,
        "low_priority": LOW_PRIO_FLAGS != 0,
        "os": platform.platform(),
        "python_version": platform.python_version(),
        "series": results,
    }
    args.out_json.parent.mkdir(parents=True, exist_ok=True)
    args.out_json.write_text(json.dumps(out, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps(out, indent=2, ensure_ascii=False))
    all_fail = sum(len(s["failures"]) for s in results)
    return 1 if all_fail else 0


if __name__ == "__main__":
    raise SystemExit(main())
