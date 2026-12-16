# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-073 (kindprobe-store-r0 §5.3 / E4): Run seedarc_kind_scan over locally approved folders
listed in a git-ignored sources.json and aggregate format/payload distributions.

Privacy boundary:
  - Per-file JSONL and sources.json live strictly under git-ignored research/local/kindprobe-store/.
  - Printed/saved summary JSON contains only aggregate counts and byte totals by payload/format
    (never file paths, directory names, or private folder names).
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def run_scan(scanner: Path, sources_path: Path, out_dir: Path) -> dict:
    sources = json.loads(sources_path.read_text(encoding="utf-8"))
    bases: dict[str, str] = sources["bases"]
    excludes: list[str] = sources.get("exclude", [])
    exclude_substrs: list[str] = sources.get("exclude_substr", [])
    exclude_suffixes: list[str] = sources.get("exclude_suffix", [])

    out_dir.mkdir(parents=True, exist_ok=True)
    exclude_file = out_dir / "excludes.txt"
    exclude_file.write_text("\n".join(excludes) + "\n", encoding="utf-8")

    part_files: list[Path] = []
    base_summaries: dict[str, dict] = {}
    t0 = time.perf_counter()

    for label, raw_root in bases.items():
        part_out = out_dir / f"scan-{label}.jsonl"
        cmd = [
            str(scanner),
            raw_root,
            "--label",
            label,
            "--exclude-file",
            str(exclude_file),
            "--out",
            str(part_out),
            "--summary",
        ]
        for sub in exclude_substrs:
            cmd += ["--exclude-substr", sub]
        for suf in exclude_suffixes:
            cmd += ["--exclude-suffix", suf]

        proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", check=False)
        if proc.returncode != 0:
            raise RuntimeError(
                f"seedarc_kind_scan failed on label={label} (rc={proc.returncode}): {proc.stderr}"
            )
        lines = [ln for ln in proc.stderr.splitlines() if ln.strip()]
        base_summaries[label] = json.loads(lines[-1])
        part_files.append(part_out)

    merged = out_dir / "scan.jsonl"
    with merged.open("wb") as dst:
        for pf in part_files:
            with pf.open("rb") as src:
                while chunk := src.read(1 << 20):
                    dst.write(chunk)

    wall_s = time.perf_counter() - t0
    return aggregate(merged, sources_path, base_summaries, wall_s)


def aggregate(
    scan_jsonl: Path, sources_path: Path, base_summaries: dict[str, dict], wall_s: float
) -> dict:
    by_payload = defaultdict(lambda: {"files": 0, "bytes": 0, "limited_files": 0, "limited_bytes": 0})
    by_bucket = defaultdict(lambda: {"files": 0, "bytes": 0, "ge4k_files": 0, "ge4k_bytes": 0})
    by_format = defaultdict(
        lambda: {
            "files": 0,
            "bytes": 0,
            "ge4k_files": 0,
            "ge4k_bytes": 0,
            "max_file_bytes": 0,
            "payloads": defaultdict(lambda: {"files": 0, "bytes": 0}),
            "limited_files": 0,
            "limited_bytes": 0,
        }
    )
    total_files = 0
    total_bytes = 0
    error_rows = 0
    ruleset_ids: set[str] = set()

    with scan_jsonl.open("r", encoding="utf-8") as f:
        for line in f:
            if not line.strip():
                continue
            row = json.loads(line)
            if "ruleset_id" in row:
                ruleset_ids.add(row["ruleset_id"])
            if "error" in row:
                error_rows += 1
                continue

            size = int(row["size"])
            payload = row["payload"]
            limited = bool(row["limited"])
            fmt = row["format"] if row["format"] is not None else "<unrecognized>"

            total_files += 1
            total_bytes += size

            p = by_payload[payload]
            p["files"] += 1
            p["bytes"] += size
            if limited:
                p["limited_files"] += 1
                p["limited_bytes"] += size

            if payload == "compressed" and not limited:
                bucket = "skip_candidate (compressed & !limited)"
            elif limited:
                bucket = f"keep_limited ({payload}, limited)"
            else:
                bucket = f"keep_{payload}"
            b = by_bucket[bucket]
            b["files"] += 1
            b["bytes"] += size
            if size >= 4096:
                b["ge4k_files"] += 1
                b["ge4k_bytes"] += size

            fm = by_format[fmt]
            fm["files"] += 1
            fm["bytes"] += size
            if size >= 4096:
                fm["ge4k_files"] += 1
                fm["ge4k_bytes"] += size
            if size > fm["max_file_bytes"]:
                fm["max_file_bytes"] = size
            fm["payloads"][payload]["files"] += 1
            fm["payloads"][payload]["bytes"] += size
            if limited:
                fm["limited_files"] += 1
                fm["limited_bytes"] += size

    formats_sorted = []
    for fmt, data in sorted(by_format.items(), key=lambda kv: (-kv[1]["bytes"], kv[0])):
        formats_sorted.append(
            {
                "format": fmt,
                "files": data["files"],
                "bytes": data["bytes"],
                "ge4k_files": data["ge4k_files"],
                "ge4k_bytes": data["ge4k_bytes"],
                "max_file_bytes": data["max_file_bytes"],
                "limited_files": data["limited_files"],
                "limited_bytes": data["limited_bytes"],
                "payloads": dict(data["payloads"]),
            }
        )

    return {
        "ruleset_ids": sorted(ruleset_ids),
        "sources_sha256": sha256_file(sources_path),
        "scan_jsonl_sha256": sha256_file(scan_jsonl),
        "wall_s": round(wall_s, 3),
        "total_files": total_files,
        "total_bytes": total_bytes,
        "error_rows": error_rows,
        "by_base": base_summaries,
        "by_payload": dict(by_payload),
        "by_bucket": dict(by_bucket),
        "formats": formats_sorted,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--scanner", type=Path, required=True)
    ap.add_argument("--sources", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, required=True)
    args = ap.parse_args()

    summary = run_scan(args.scanner, args.sources, args.out_dir)
    summary_path = args.out_dir / "e4-summary.json"
    summary_path.write_text(json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Print concise aggregate report (no file paths)
    print(f"Total files: {summary['total_files']:,}  bytes: {summary['total_bytes'] / (1024**3):.2f} GiB  errors: {summary['error_rows']}  wall: {summary['wall_s']:.2f}s")
    print("\n--- By Decision Bucket ---")
    for k, v in sorted(summary["by_bucket"].items(), key=lambda kv: -kv[1]["bytes"]):
        pct = (100.0 * v["bytes"] / summary["total_bytes"]) if summary["total_bytes"] else 0.0
        print(f"  {k:42s}  files={v['files']:7,d}  bytes={v['bytes']/(1024**2):10.1f} MiB ({pct:5.2f}%)")

    print("\n--- Top 35 Formats by Bytes ---")
    for row in summary["formats"][:35]:
        pct = (100.0 * row["bytes"] / summary["total_bytes"]) if summary["total_bytes"] else 0.0
        pstr = ",".join(f"{k}:{v['bytes']/(1024**2):.0f}M" for k, v in sorted(row["payloads"].items(), key=lambda kv: -kv[1]["bytes"]))
        print(
            f"  {row['format']:22s}  files={row['files']:6,d}  bytes={row['bytes']/(1024**2):9.1f} MiB ({pct:5.2f}%)  "
            f"lim={row['limited_files']:4d}  [{pstr}]"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
