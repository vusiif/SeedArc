# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-073 (kindprobe-store-r0 §5): E1 (per-format compress vs store), E2 (mixed solid tree),
and E3 (local wall-clock timing) runner.

Privacy guarantee:
  - Detailed local path mappings live strictly under --work-dir (git-ignored research/local/).
  - Outputs written to --out-dir (raw.jsonl, sample-summary.json) contain ONLY anonymized group
    IDs, counts, byte totals, hashes, timings, and exit codes — never local paths or filenames.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time


FRAME_LIMIT_BY_TIER = {
    "fastest": 32 * 1024 * 1024,
    "faster": 32 * 1024 * 1024,
    "medium": 32 * 1024 * 1024,
    "smaller": 256 * 1024 * 1024,
    "smallest": 1 << 60,
}


def ext_path(p: Path) -> str:
    s = str(p.resolve())
    if os.name == "nt":
        if s.startswith("\\\\?\\"):
            return s
        if s.startswith("\\\\"):
            return "\\\\?\\UNC\\" + s[2:]
        return "\\\\?\\" + s
    return s


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(ext_path(path), "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def sha256_str(s: str) -> str:
    return hashlib.sha256(s.encode("utf-8")).hexdigest()


def resolve_local_path(rel_path: str, bases: dict[str, str]) -> Path:
    label, _, rest = rel_path.partition("/")
    base = Path(bases[label])
    return base / Path(rest)


def safe_dir_name(group_id: str) -> str:
    return (
        group_id.replace(":", "__")
        .replace("<", "")
        .replace(">", "")
        .replace("/", "_")
    )


def select_unique_sample(
    candidates: list[dict],
    bases: dict[str, str],
    seed: str,
    group_id: str,
    cap_bytes: int,
    max_file_bytes: int,
    max_files: int,
    largest_quota_files: int,
    largest_quota_bytes: int,
    dedup: bool,
) -> list[dict]:
    eligible = [r for r in candidates if 0 < int(r["size"]) <= max_file_bytes]
    if not eligible:
        return []

    by_size = sorted(eligible, key=lambda r: (-int(r["size"]), r["path"]))
    selected: list[dict] = []
    seen_paths: set[str] = set()
    seen_hashes: set[str] = set()
    total_bytes = 0

    def try_add(row: dict, limit_bytes: int) -> bool:
        nonlocal total_bytes
        sz = int(row["size"])
        if row["path"] in seen_paths:
            return False
        if total_bytes + sz > limit_bytes or len(selected) >= max_files:
            return False
        local_p = resolve_local_path(row["path"], bases)
        try:
            st_sz = os.stat(ext_path(local_p)).st_size
            if st_sz != sz:
                return False
            h = sha256_file(local_p)
        except OSError:
            return False
        if dedup and h in seen_hashes:
            return False
        seen_paths.add(row["path"])
        seen_hashes.add(h)
        selected.append(
            {
                "rel_path": row["path"],
                "local_path": str(local_p),
                "size": sz,
                "sha256": h,
                "format": row["format"],
                "payload": row["payload"],
                "limited": bool(row["limited"]),
            }
        )
        total_bytes += sz
        return True

    # Phase A: largest files up to largest_quota_files & largest_quota_bytes
    for row in by_size:
        if len(selected) >= largest_quota_files or total_bytes >= largest_quota_bytes:
            break
        try_add(row, min(cap_bytes, largest_quota_bytes))

    # Phase B: deterministic random order for remaining files
    rem = [r for r in eligible if r["path"] not in seen_paths]
    rem.sort(key=lambda r: sha256_str(f"{seed}:e1:{group_id}:{r['path']}"))
    for row in rem:
        if total_bytes >= cap_bytes or len(selected) >= max_files:
            break
        try_add(row, cap_bytes)

    return selected


def load_scan_groups(scan_path: Path, cfg: dict) -> tuple[dict[str, list[dict]], dict[str, list[dict]]]:
    compressed_by_fmt: dict[str, list[dict]] = defaultdict(list)
    control_by_key: dict[str, list[dict]] = defaultdict(list)
    control_wanted = set(cfg["e1_sampling"]["control_groups"])

    with scan_path.open("r", encoding="utf-8") as f:
        for line in f:
            if not line.strip():
                continue
            r = json.loads(line)
            if "error" in r:
                continue
            fmt = r["format"] if r["format"] is not None else "<unrecognized>"
            payload = r["payload"]
            limited = bool(r["limited"])
            if payload == "compressed" and not limited:
                compressed_by_fmt[fmt].append(r)
            else:
                if limited:
                    ck = f"limited:{fmt}"
                else:
                    ck = f"{payload}:{fmt}"
                if ck in control_wanted:
                    control_by_key[ck].append(r)
    return compressed_by_fmt, control_by_key


def run_cmd(cmd: list[str]) -> tuple[int, float, str, str]:
    t0 = time.perf_counter()
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    wall_s = time.perf_counter() - t0
    return proc.returncode, wall_s, proc.stdout, proc.stderr


def describe_archive(probe_exe: Path, archive: Path) -> dict:
    rc, _, out, err = run_cmd([str(probe_exe), "describe", str(archive)])
    if rc != 0:
        raise RuntimeError(f"probe describe failed ({rc}): {err}")
    return json.loads(out.strip().splitlines()[-1])


def pack_and_verify(
    seedarc_exe: Path,
    probe_exe: Path,
    input_path: Path,
    tier: str,
    tmp_archive: Path,
    jobs_mode: str,
    do_verify: bool,
) -> dict:
    if tmp_archive.exists():
        tmp_archive.unlink()
    cmd = [
        str(seedarc_exe),
        "compress",
        str(input_path),
        "-o",
        str(tmp_archive),
        "--tier",
        tier,
        "--jobs",
        jobs_mode,
    ]
    c_rc, c_wall, _, c_err = run_cmd(cmd)
    rec: dict = {
        "compress_exit": c_rc,
        "compress_wall_s": round(c_wall, 4),
        "verify_exit": None,
        "verify_wall_s": None,
    }
    if c_rc != 0:
        rec["compress_error"] = c_err.strip()[:500]
        if tmp_archive.exists():
            tmp_archive.unlink()
        return rec

    desc = describe_archive(probe_exe, tmp_archive)
    rec["describe"] = desc

    if do_verify:
        v_rc, v_wall, _, v_err = run_cmd(
            [str(seedarc_exe), "verify", str(tmp_archive), "--jobs", jobs_mode]
        )
        rec["verify_exit"] = v_rc
        rec["verify_wall_s"] = round(v_wall, 4)
        if v_rc != 0:
            rec["verify_error"] = v_err.strip()[:500]

    if tmp_archive.exists():
        tmp_archive.unlink()
    return rec


def stage_tree_files(files: list[dict], dst_dir: Path, zero_dir: Path | None) -> list[dict]:
    if dst_dir.exists():
        shutil.rmtree(dst_dir)
    dst_dir.mkdir(parents=True, exist_ok=True)
    if zero_dir is not None:
        if zero_dir.exists():
            shutil.rmtree(zero_dir)
        zero_dir.mkdir(parents=True, exist_ok=True)

    staged = []
    for idx, item in enumerate(files):
        name = f"f{idx:05d}.bin"
        dst = dst_dir / name
        with open(ext_path(Path(item["local_path"])), "rb") as src_f, open(ext_path(dst), "wb") as dst_f:
            shutil.copyfileobj(src_f, dst_f, length=1 << 20)
        if zero_dir is not None:
            (zero_dir / name).write_bytes(b"")
        entry = dict(item)
        entry["staged_name"] = name
        entry["staged_path"] = str(dst)
        staged.append(entry)
    return staged


def build_e2_mixed_trees(
    base_tree: Path,
    e1_staged_by_fmt: dict[str, list[dict]],
    cfg: dict,
    work_dir: Path,
) -> dict[str, dict]:
    base_files = sorted(p for p in base_tree.rglob("*") if p.is_file())
    base_bytes = sum(p.stat().st_size for p in base_files)
    top_dirs = sorted(p.name for p in base_tree.iterdir() if p.is_dir())
    if not top_dirs:
        top_dirs = ["_root"]

    pool_fmts = cfg["e2_mixed"]["compressed_pool_formats"]
    seed = cfg["seed"]
    # Build per-format deterministic queues of staged E1 files
    queues: dict[str, list[dict]] = {}
    for fmt in pool_fmts:
        items = list(e1_staged_by_fmt.get(fmt, []))
        items.sort(key=lambda x: sha256_str(f"{seed}:e2:{fmt}:{x['sha256']}"))
        if items:
            queues[fmt] = items

    ratios = sorted(cfg["e2_mixed"]["ratios"])
    # Round-robin across formats to build nested C_5 < C_15 < C_40
    picked: list[dict] = []
    picked_bytes = 0
    fmt_cycle = [f for f in pool_fmts if f in queues]
    idx_by_fmt = {f: 0 for f in fmt_cycle}

    e2_plans: dict[str, dict] = {}
    for ratio in ratios:
        target_c = int(round(base_bytes * ratio / (1.0 - ratio)))
        # Keep adding round-robin until we reach target_c (allowing <= 4 MiB slack or nearest fit)
        made_progress = True
        while picked_bytes < target_c and made_progress:
            made_progress = False
            for fmt in fmt_cycle:
                q = queues[fmt]
                i = idx_by_fmt[fmt]
                # Find next file in this format that doesn't wildly overshoot target_c (allow +8 MiB overshoot max)
                found = None
                while i < len(q):
                    cand = q[i]
                    i += 1
                    if picked_bytes + cand["size"] <= target_c + 8 * 1024 * 1024:
                        found = cand
                        break
                idx_by_fmt[fmt] = i
                if found is not None:
                    picked.append(found)
                    picked_bytes += found["size"]
                    made_progress = True
                    if picked_bytes >= target_c:
                        break

        key = f"mix_{int(round(ratio * 100)):02d}"
        e2_plans[key] = {
            "target_ratio": ratio,
            "base_files": len(base_files),
            "base_bytes": base_bytes,
            "c_files": len(picked),
            "c_bytes": picked_bytes,
            "actual_ratio": round(picked_bytes / (base_bytes + picked_bytes), 5),
            "c_items": list(picked),
            "c_by_format": _count_by_format(picked),
        }

    # Materialize E2 trees using NTFS hardlinks (base_tree + already-copied E1 staged files)
    e2_root = work_dir / "staged" / "e2"
    if e2_root.exists():
        shutil.rmtree(e2_root)
    e2_root.mkdir(parents=True, exist_ok=True)

    for key, plan in e2_plans.items():
        tree_dir = e2_root / key
        tree_dir.mkdir(parents=True, exist_ok=True)
        # Hardlink all base_tree files at identical relative paths
        for bf in base_files:
            rel = bf.relative_to(base_tree)
            dst = tree_dir / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            os.link(ext_path(bf), ext_path(dst))
        # Interleave C files evenly across sorted top_dirs
        c_items = plan["c_items"]
        n_c = len(c_items)
        for ci, item in enumerate(c_items):
            dir_idx = int((ci * len(top_dirs)) / max(1, n_c))
            dir_idx = min(dir_idx, len(top_dirs) - 1)
            target_dir = tree_dir / top_dirs[dir_idx]
            target_dir.mkdir(parents=True, exist_ok=True)
            dst = target_dir / f"__e2_comp_{ci:04d}.bin"
            os.link(ext_path(Path(item["staged_path"])), ext_path(dst))
        plan["tree_dir"] = str(tree_dir)

    return e2_plans


def _count_by_format(items: list[dict]) -> dict[str, dict]:
    out = defaultdict(lambda: {"files": 0, "bytes": 0})
    for it in items:
        f = it["format"] or "<unrecognized>"
        out[f]["files"] += 1
        out[f]["bytes"] += it["size"]
    return dict(out)


def load_done_keys(raw_jsonl: Path) -> set[tuple[str, str, str]]:
    done: set[tuple[str, str, str]] = set()
    if not raw_jsonl.exists():
        return done
    with raw_jsonl.open("r", encoding="utf-8") as f:
        for line in f:
            if not line.strip():
                continue
            r = json.loads(line)
            if r.get("compress_exit") == 0 and r.get("verify_exit") == 0:
                done.add((r["part"], r["group"], r["tier"]))
    return done


def append_jsonl(path: Path, row: dict) -> None:
    with path.open("a", encoding="utf-8") as f:
        f.write(json.dumps(row, ensure_ascii=False) + "\n")
        f.flush()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", type=Path, required=True)
    ap.add_argument("--scan", type=Path, required=True)
    ap.add_argument("--sources", type=Path, required=True)
    ap.add_argument("--seedarc", type=Path, required=True)
    ap.add_argument("--probe", type=Path, required=True)
    ap.add_argument("--base-tree", type=Path, required=True)
    ap.add_argument("--work-dir", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    cfg = json.loads(args.config.read_text(encoding="utf-8"))
    sources = json.loads(args.sources.read_text(encoding="utf-8"))
    bases: dict[str, str] = sources["bases"]
    seed = cfg["seed"]
    samp = cfg["e1_sampling"]

    print("Loading E4 scan.jsonl...", flush=True)
    compressed_by_fmt, control_by_key = load_scan_groups(args.scan, cfg)

    e1_groups: dict[str, dict] = {}
    # 1. Normal compressed groups
    for fmt, rows in sorted(compressed_by_fmt.items(), key=lambda kv: (-sum(r["size"] for r in kv[1]), kv[0])):
        gid = f"compressed:{fmt}"
        picked = select_unique_sample(
            rows,
            bases,
            seed,
            gid,
            samp["group_cap_bytes"],
            samp["max_file_bytes"],
            samp["max_files_per_group"],
            samp["largest_quota_files"],
            samp["largest_quota_bytes"],
            samp["deduplicate_by_sha256"],
        )
        if picked:
            e1_groups[gid] = {
                "kind": "compressed",
                "format": fmt,
                "tiers": cfg["tiers"],
                "exploratory": False,
                "files": picked,
                "total_bytes": sum(x["size"] for x in picked),
            }

    # 2. Control groups (mixed, unknown, limited)
    for ck in samp["control_groups"]:
        rows = control_by_key.get(ck, [])
        gid = f"control:{ck}"
        picked = select_unique_sample(
            rows,
            bases,
            seed,
            gid,
            samp["group_cap_bytes"],
            samp["max_file_bytes"],
            samp["max_files_per_group"],
            samp["largest_quota_files"],
            samp["largest_quota_bytes"],
            samp["deduplicate_by_sha256"],
        )
        if picked:
            e1_groups[gid] = {
                "kind": "control",
                "format": ck,
                "tiers": cfg["tiers"],
                "exploratory": False,
                "files": picked,
                "total_bytes": sum(x["size"] for x in picked),
            }

    # 3. Special large single files (mov, lz4) + exploratory lz4_head128m
    special_single: dict[str, dict] = {}
    if "mov" in compressed_by_fmt:
        mov_rows = sorted(compressed_by_fmt["mov"], key=lambda r: (int(r["size"]), r["path"]))
        mov_row = mov_rows[0]
        mov_p = resolve_local_path(mov_row["path"], bases)
        special_single["special:mov"] = {
            "kind": "compressed_large",
            "format": "mov",
            "tiers": samp["special_large"]["mov"]["tiers"],
            "exploratory": False,
            "local_path": str(mov_p),
            "size": int(mov_row["size"]),
            "rel_path": mov_row["path"],
        }
    if "lz4" in compressed_by_fmt:
        lz4_rows = sorted(compressed_by_fmt["lz4"], key=lambda r: (int(r["size"]), r["path"]))
        lz4_row = lz4_rows[0]
        lz4_p = resolve_local_path(lz4_row["path"], bases)
        special_single["special:lz4"] = {
            "kind": "compressed_large",
            "format": "lz4",
            "tiers": samp["special_large"]["lz4"]["tiers"],
            "exploratory": False,
            "local_path": str(lz4_p),
            "size": int(lz4_row["size"]),
            "rel_path": lz4_row["path"],
        }
        special_single["exploratory:lz4_head128m"] = {
            "kind": "compressed_slice_exploratory",
            "format": "lz4",
            "tiers": samp["special_large"]["lz4_head128m"]["tiers"],
            "exploratory": True,
            "source_local_path": str(lz4_p),
            "size": samp["special_large"]["lz4_head128m"]["slice_bytes"],
        }

    # Print sampling table (anonymized)
    print(f"\n=== E1 Sampling Summary ({len(e1_groups)} normal groups + {len(special_single)} special) ===")
    tot_normal_bytes = 0
    for gid, g in e1_groups.items():
        tot_normal_bytes += g["total_bytes"]
        print(f"  {gid:32s}  files={len(g['files']):4d}  MiB={g['total_bytes']/1048576:7.2f}")
    print(f"  TOTAL normal E1: {tot_normal_bytes/(1024**3):.2f} GiB")
    for gid, s in special_single.items():
        print(f"  {gid:32s}  files=   1  MiB={s['size']/1048576:7.2f}  tiers={','.join(s['tiers'])}  expl={s['exploratory']}")

    if args.dry_run:
        print("\nDry-run complete (no files copied, no compression run).")
        return 0

    # Stage E1 trees
    args.out_dir.mkdir(parents=True, exist_ok=True)
    staged_e1_root = args.work_dir / "staged" / "e1"
    staged_zero_root = args.work_dir / "staged" / "e1_zero"
    staged_by_fmt: dict[str, list[dict]] = {}
    local_manifest: dict = {"e1": {}, "special": {}, "e2": {}}
    public_sample_summary: dict = {"e1": {}, "special": {}, "e2": {}}

    print("\nStaging E1 sample files into local isolated directory...", flush=True)
    for gid, g in e1_groups.items():
        sdir = staged_e1_root / safe_dir_name(gid)
        zdir = staged_zero_root / safe_dir_name(gid)
        staged_files = stage_tree_files(g["files"], sdir, zdir)
        g["tree_dir"] = str(sdir)
        g["zero_dir"] = str(zdir)
        if g["kind"] == "compressed":
            staged_by_fmt[g["format"]] = staged_files
        local_manifest["e1"][gid] = staged_files
        public_sample_summary["e1"][gid] = {
            "kind": g["kind"],
            "format": g["format"],
            "files": len(staged_files),
            "bytes": g["total_bytes"],
            "manifest_sha256": sha256_str(
                "\n".join(f"{x['staged_name']}:{x['size']}:{x['sha256']}" for x in staged_files)
            ),
        }

    # Stage exploratory lz4_head128m slice + single-file zero reference
    single_zero_dir = staged_zero_root / "_single_zero"
    if single_zero_dir.exists():
        shutil.rmtree(single_zero_dir)
    single_zero_dir.mkdir(parents=True, exist_ok=True)
    (single_zero_dir / "f00000.bin").write_bytes(b"")

    if "exploratory:lz4_head128m" in special_single:
        sp = special_single["exploratory:lz4_head128m"]
        slice_dir = staged_e1_root / "exploratory__lz4_head128m"
        if slice_dir.exists():
            shutil.rmtree(slice_dir)
        slice_dir.mkdir(parents=True, exist_ok=True)
        slice_file = slice_dir / "f00000.bin"
        rem = sp["size"]
        with open(ext_path(Path(sp["source_local_path"])), "rb") as src_f, open(
            ext_path(slice_file), "wb"
        ) as dst_f:
            while rem > 0:
                chunk = src_f.read(min(rem, 1 << 20))
                if not chunk:
                    break
                dst_f.write(chunk)
                rem -= len(chunk)
        sp["input_path"] = str(slice_file)
        sp["size"] = slice_file.stat().st_size

    for gid, sp in special_single.items():
        if "input_path" not in sp:
            sp["input_path"] = sp["local_path"]
        public_sample_summary["special"][gid] = {
            "kind": sp["kind"],
            "format": sp["format"],
            "files": 1,
            "bytes": sp["size"],
            "tiers": sp["tiers"],
            "exploratory": sp["exploratory"],
        }

    # Stage E2 mixed trees via hardlinks
    print("Staging E2 mixed trees via NTFS hardlinks...", flush=True)
    e2_plans = build_e2_mixed_trees(args.base_tree, staged_by_fmt, cfg, args.work_dir)
    for k, p in e2_plans.items():
        print(
            f"  E2 {k}: base={p['base_bytes']/1048576:.1f}M + C={p['c_bytes']/1048576:.1f}M "
            f"({p['c_files']} files, actual_ratio={p['actual_ratio']*100:.2f}%)",
            flush=True,
        )
        local_manifest["e2"][k] = p["c_items"]
        public_sample_summary["e2"][k] = {
            "target_ratio": p["target_ratio"],
            "actual_ratio": p["actual_ratio"],
            "base_files": p["base_files"],
            "base_bytes": p["base_bytes"],
            "c_files": p["c_files"],
            "c_bytes": p["c_bytes"],
            "c_by_format": p["c_by_format"],
        }

    (args.work_dir / "sample-manifest.local.json").write_text(
        json.dumps(local_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    (args.out_dir / "sample-summary.json").write_text(
        json.dumps(public_sample_summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )

    raw_jsonl = args.out_dir / "raw.jsonl"
    done = load_done_keys(raw_jsonl)
    tmp_dir = args.work_dir / "tmp_archives"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    tmp_arc = tmp_dir / "work.sarc"
    jobs_mode = cfg.get("jobs_mode", "auto")
    do_verify = bool(cfg.get("verify_every_archive", True))

    # --- Execute E1 zero-byte baselines ---
    print("\n=== Running E1 zero-byte container overhead baselines ===", flush=True)
    for gid, g in e1_groups.items():
        for tier in g["tiers"]:
            if ("e1_zero", gid, tier) in done:
                continue
            res = pack_and_verify(
                args.seedarc, args.probe, Path(g["zero_dir"]), tier, tmp_arc, jobs_mode, do_verify
            )
            row = {"part": "e1_zero", "group": gid, "tier": tier, "kind": g["kind"], "format": g["format"], **res}
            append_jsonl(raw_jsonl, row)
            if res["compress_exit"] != 0 or res["verify_exit"] != 0:
                print(f"  WARN e1_zero {gid} {tier}: {res}", flush=True)
    for tier in cfg["tiers"]:
        if ("e1_zero", "_single_zero", tier) in done:
            continue
        res = pack_and_verify(
            args.seedarc, args.probe, single_zero_dir / "f00000.bin", tier, tmp_arc, jobs_mode, do_verify
        )
        row = {"part": "e1_zero", "group": "_single_zero", "tier": tier, "kind": "zero", "format": "zero", **res}
        append_jsonl(raw_jsonl, row)

    # --- Execute E1 normal groups ---
    print("\n=== Running E1 normal format groups ===", flush=True)
    for gid, g in e1_groups.items():
        for tier in g["tiers"]:
            if ("e1", gid, tier) in done:
                continue
            res = pack_and_verify(
                args.seedarc, args.probe, Path(g["tree_dir"]), tier, tmp_arc, jobs_mode, do_verify
            )
            row = {
                "part": "e1",
                "group": gid,
                "tier": tier,
                "kind": g["kind"],
                "format": g["format"],
                "exploratory": False,
                "sample_files": len(g["files"]),
                "sample_bytes": g["total_bytes"],
                **res,
            }
            append_jsonl(raw_jsonl, row)
            arc_b = res.get("describe", {}).get("archive_bytes", -1)
            ratio = (100.0 * arc_b / g["total_bytes"]) if arc_b >= 0 and g["total_bytes"] > 0 else -1
            print(
                f"  E1 {gid:30s} {tier:8s}  ratio={ratio:6.2f}%  wall={res['compress_wall_s']:7.2f}s  "
                f"c_rc={res['compress_exit']} v_rc={res['verify_exit']}",
                flush=True,
            )

    # --- Execute E2 mixed trees (before huge 6GB lz4 so core results finish fast) ---
    print("\n=== Running E2 mixed solid trees ===", flush=True)
    e2_jobs = [("base", args.base_tree, None)] + [
        (k, Path(p["tree_dir"]), p) for k, p in e2_plans.items()
    ]
    for gname, tree_p, plan in e2_jobs:
        for tier in cfg["e2_mixed"]["tiers"]:
            if ("e2", gname, tier) in done:
                continue
            res = pack_and_verify(
                args.seedarc, args.probe, tree_p, tier, tmp_arc, jobs_mode, do_verify
            )
            row = {
                "part": "e2",
                "group": gname,
                "tier": tier,
                "target_ratio": 0.0 if plan is None else plan["target_ratio"],
                "actual_ratio": 0.0 if plan is None else plan["actual_ratio"],
                "base_bytes": e2_plans["mix_05"]["base_bytes"],
                "c_bytes": 0 if plan is None else plan["c_bytes"],
                "c_files": 0 if plan is None else plan["c_files"],
                **res,
            }
            append_jsonl(raw_jsonl, row)
            arc_b = res.get("describe", {}).get("archive_bytes", -1)
            print(
                f"  E2 {gname:10s} {tier:8s}  arc={arc_b/1048576:7.2f}M  wall={res['compress_wall_s']:7.2f}s  "
                f"c_rc={res['compress_exit']} v_rc={res['verify_exit']}",
                flush=True,
            )

    # --- Execute E1 special large files (mov, lz4_head128m, lz4) ---
    print("\n=== Running E1 special large files (mov, lz4_head128m, lz4) ===", flush=True)
    order = ["exploratory:lz4_head128m", "special:mov", "special:lz4"]
    for gid in order:
        if gid not in special_single:
            continue
        sp = special_single[gid]
        for tier in sp["tiers"]:
            if ("e1_special", gid, tier) in done:
                continue
            res = pack_and_verify(
                args.seedarc, args.probe, Path(sp["input_path"]), tier, tmp_arc, jobs_mode, do_verify
            )
            row = {
                "part": "e1_special",
                "group": gid,
                "tier": tier,
                "kind": sp["kind"],
                "format": sp["format"],
                "exploratory": sp["exploratory"],
                "sample_files": 1,
                "sample_bytes": sp["size"],
                **res,
            }
            append_jsonl(raw_jsonl, row)
            arc_b = res.get("describe", {}).get("archive_bytes", -1)
            ratio = (100.0 * arc_b / sp["size"]) if arc_b >= 0 and sp["size"] > 0 else -1
            print(
                f"  SP {gid:30s} {tier:8s}  ratio={ratio:6.2f}%  wall={res['compress_wall_s']:7.2f}s  "
                f"c_rc={res['compress_exit']} v_rc={res['verify_exit']}",
                flush=True,
            )

    print("\nAll E1-E3 jobs finished!", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
