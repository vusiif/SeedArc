#!/usr/bin/env python3
"""Deterministic dataset builders and snapshot exporters for V2-F1 (archive-history-r0).

Datasets (each 21 snapshots by default, or fewer in --smoke mode):
  - S1: 21 evenly spaced first-parent commits of this git repo ending at BASE_COMMIT.
  - S2: last 21 consecutive first-parent commits ending at BASE_COMMIT.
  - S3: deterministic synthetic "office folder" (fixed SplitMix64 seed) with:
        * SQLite database with small inserts/updates/deletes per step
        * Append-only log files growing at tail per step
        * Real ZIP-packaged office-like files (docx/xlsx/pptx) re-saved after small XML edits
        * Two large binary files (one structured/compressible, one high-entropy) patched in middle
        * Static backdrop documents plus periodic additions and deletions

No personal user files are ever accessed.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import pathlib
import shutil
import sqlite3
import struct
import subprocess
import sys
import zipfile
from dataclasses import dataclass, field
from typing import Dict, Iterable, List, Optional, Tuple

BASE_COMMIT = "f5c9cb4"
S3_SEED = 20261225
S3_BASE_MTIME = 1767225600  # 2026-01-01T00:00:00Z
S3_STEP_SECONDS = 86400     # +1 day per snapshot


class SplitMix64:
    """Portable deterministic 64-bit PRNG independent of Python's random module."""

    def __init__(self, seed: int) -> None:
        self.state = seed & 0xFFFFFFFFFFFFFFFF

    def next_u64(self) -> int:
        self.state = (self.state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        return (z ^ (z >> 31)) & 0xFFFFFFFFFFFFFFFF

    def next_int(self, bound: int) -> int:
        return self.next_u64() % bound

    def next_bytes(self, n: int) -> bytes:
        full_chunks = (n + 7) // 8
        out = bytearray(full_chunks * 8)
        for i in range(full_chunks):
            struct.pack_into("<Q", out, i * 8, self.next_u64())
        return bytes(out[:n])


@dataclass
class FileEntry:
    path: str          # POSIX relative path
    size: int
    sha256: str
    mtime: int         # Unix timestamp in whole seconds
    blob_id: str = ""  # Git blob SHA (for git datasets)


@dataclass
class SnapshotMeta:
    index: int            # 1..N
    label: str            # e.g. s01
    commit: str           # git commit hash or synthetic tag
    files: Dict[str, FileEntry] = field(default_factory=dict)

    def total_bytes(self) -> int:
        return sum(e.size for e in self.files.values())

    def manifest_sha256(self) -> str:
        h = hashlib.sha256()
        for rel in sorted(self.files):
            e = self.files[rel]
            h.update(f"{rel}\t{e.size}\t{e.mtime}\t{e.sha256}\n".encode("utf-8"))
        return h.hexdigest()


@dataclass
class StepDiff:
    step_index: int        # 1..N (1 = initial full snapshot)
    label: str             # s01..s21
    added: List[str]       # newly added paths (or all paths for step 1)
    modified: List[str]    # paths present in prev snapshot with changed content
    deleted: List[str]     # paths present in prev snapshot and absent now
    unchanged: int
    exact_renames: int     # deleted in step & added in step with identical content hash
    exact_rename_bytes: int
    reused_any_history: int       # added paths whose content hash already appeared in any earlier snapshot
    reused_any_history_bytes: int
    mtime_only_changes: int


def _run_git(repo: pathlib.Path, *args: str, binary: bool = False):
    cmd = ["git", "-C", str(repo), *args]
    if binary:
        return subprocess.check_output(cmd)
    return subprocess.check_output(cmd, text=True, encoding="utf-8")


def select_git_commits(repo: pathlib.Path, dataset: str, smoke: bool = False) -> List[str]:
    revs = _run_git(repo, "rev-list", "--first-parent", "--reverse", BASE_COMMIT).splitlines()
    n = len(revs)
    if n < 21:
        raise RuntimeError(f"Expected >= 21 commits on {BASE_COMMIT}, got {n}")
    if dataset == "S1":
        count = 5 if smoke else 21
        if smoke:
            # 5 evenly spaced points from the early small commits (indices 0..4) for fast smoke
            return [revs[i] for i in range(count)]
        idxs = [round((i + 1) * (n - 1) / 21) for i in range(21)]
        return [revs[i] for i in idxs]
    if dataset == "S2":
        if smoke:
            return revs[:5]
        return revs[-21:]
    raise ValueError(f"Unknown git dataset: {dataset}")


def compute_git_mtimes(repo: pathlib.Path, target_commits: List[str]) -> Dict[str, Dict[str, int]]:
    """Compute last-modifying commit timestamp for every path at each target commit.

    Runs a single linear pass over `--first-parent --reverse --raw --no-renames`
    from root up to BASE_COMMIT, so unchanged files always keep their exact prior mtime.
    """
    targets = set(target_commits)
    # `-m --first-parent` ensures merge commits are diffed against their first parent.
    text = _run_git(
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
        BASE_COMMIT,
    )

    path_mtime: Dict[str, int] = {}
    snapshots_mtime: Dict[str, Dict[str, int]] = {}
    cur_commit: Optional[str] = None
    cur_ts: int = 0

    def flush_commit(commit_hash: Optional[str]) -> None:
        if commit_hash is not None and commit_hash in targets:
            snapshots_mtime[commit_hash] = dict(path_mtime)

    for line in text.splitlines():
        if line.startswith("COMMIT\t"):
            flush_commit(cur_commit)
            parts = line.split("\t")
            cur_commit = parts[1]
            cur_ts = int(parts[2])
        elif line.startswith(":"):
            meta, rel_path = line.split("\t", 1)
            status = meta.split()[-1]
            if status == "D":
                path_mtime.pop(rel_path, None)
            else:
                path_mtime[rel_path] = cur_ts

    flush_commit(cur_commit)
    missing = [c for c in target_commits if c not in snapshots_mtime]
    if missing:
        raise RuntimeError(f"Failed to collect mtimes for commits: {missing}")
    return snapshots_mtime


class GitBlobReader:
    """Fast persistent `git cat-file --batch` reader with SHA-256 caching."""

    def __init__(self, repo: pathlib.Path) -> None:
        self.repo = repo
        self.proc = subprocess.Popen(
            ["git", "-C", str(repo), "cat-file", "--batch"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
        )
        self._sha256_cache: Dict[str, str] = {}

    def read_blob(self, blob_id: str) -> bytes:
        assert self.proc.stdin is not None and self.proc.stdout is not None
        self.proc.stdin.write(f"{blob_id}\n".encode("ascii"))
        self.proc.stdin.flush()
        header = self.proc.stdout.readline().decode("ascii").strip()
        parts = header.split()
        if len(parts) < 3 or parts[1] != "blob":
            raise RuntimeError(f"Unexpected cat-file header for {blob_id}: {header}")
        size = int(parts[2])
        data = self.proc.stdout.read(size)
        if len(data) != size:
            raise RuntimeError(f"Short read for blob {blob_id}: {len(data)} != {size}")
        nl = self.proc.stdout.read(1)
        if nl != b"\n":
            raise RuntimeError(f"Missing trailing LF after blob {blob_id}")
        return data

    def blob_sha256(self, blob_id: str) -> str:
        cached = self._sha256_cache.get(blob_id)
        if cached is not None:
            return cached
        h = hashlib.sha256(self.read_blob(blob_id)).hexdigest()
        self._sha256_cache[blob_id] = h
        return h

    def close(self) -> None:
        if self.proc.stdin:
            self.proc.stdin.close()
        self.proc.wait()

    def __enter__(self) -> "GitBlobReader":
        return self

    def __exit__(self, *args) -> None:
        self.close()


def load_git_snapshots(
    repo: pathlib.Path,
    dataset: str,
    reader: GitBlobReader,
    smoke: bool = False,
) -> List[SnapshotMeta]:
    commits = select_git_commits(repo, dataset, smoke=smoke)
    mtimes_by_commit = compute_git_mtimes(repo, commits)
    snapshots: List[SnapshotMeta] = []
    for idx, commit in enumerate(commits, start=1):
        lines = _run_git(
            repo,
            "-c",
            "core.quotePath=false",
            "ls-tree",
            "-r",
            "-l",
            commit,
        ).splitlines()
        mtimes = mtimes_by_commit[commit]
        files: Dict[str, FileEntry] = {}
        for line in lines:
            meta, rel_path = line.split("\t", 1)
            mode, typ, blob_id, size_str = meta.split()
            if typ != "blob" or mode not in ("100644", "100755"):
                raise RuntimeError(f"Unsupported git entry in {commit}: {mode} {typ} {rel_path}")
            size = int(size_str)
            mtime = mtimes.get(rel_path)
            if mtime is None:
                raise RuntimeError(f"Missing mtime for {rel_path} at {commit}")
            sha256 = reader.blob_sha256(blob_id)
            files[rel_path] = FileEntry(
                path=rel_path,
                size=size,
                sha256=sha256,
                mtime=mtime,
                blob_id=blob_id,
            )
        snapshots.append(SnapshotMeta(index=idx, label=f"s{idx:02d}", commit=commit, files=files))
    return snapshots


def write_file_with_mtime(dest: pathlib.Path, data: bytes, mtime: int) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(data)
    os.utime(dest, (mtime, mtime))


def export_git_files(
    reader: GitBlobReader,
    snapshot: SnapshotMeta,
    paths: Iterable[str],
    out_dir: pathlib.Path,
) -> None:
    for rel in paths:
        entry = snapshot.files[rel]
        data = reader.read_blob(entry.blob_id)
        write_file_with_mtime(out_dir / pathlib.PurePosixPath(rel), data, entry.mtime)


# ---------------------------------------------------------------------------
# S3: Deterministic synthetic "office folder"
# ---------------------------------------------------------------------------

def _make_office_zip(
    doc_name: str,
    step: int,
    paragraphs: List[str],
    media_blobs: List[Tuple[str, bytes]],
) -> bytes:
    """Build a deterministic ZIP file resembling docx/xlsx/pptx."""
    buf = io.BytesIO()
    fixed_dt = (2026, 1, 1 + (step % 28), 12, 0, 0)
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        content_types = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="xml" ContentType="application/xml"/>'
            '<Default Extension="bin" ContentType="application/octet-stream"/>'
            "</Types>"
        ).encode("utf-8")
        zi = zipfile.ZipInfo("[Content_Types].xml", date_time=fixed_dt)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(zi, content_types)

        body_xml = (
            f'<?xml version="1.0" encoding="UTF-8"?>\n'
            f'<document name="{doc_name}" revision="{step}">\n'
            + "\n".join(f"  <p id=\"{i}\">{p}</p>" for i, p in enumerate(paragraphs))
            + "\n</document>\n"
        ).encode("utf-8")
        zi_doc = zipfile.ZipInfo("word/document.xml", date_time=fixed_dt)
        zi_doc.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(zi_doc, body_xml)

        for media_name, blob in media_blobs:
            zi_m = zipfile.ZipInfo(f"word/media/{media_name}", date_time=(2026, 1, 1, 0, 0, 0))
            zi_m.compress_type = zipfile.ZIP_STORED  # embedded images in docx are typically stored or already compressed
            zf.writestr(zi_m, blob)
    return buf.getvalue()


def _make_compressible_binary(rng: SplitMix64, total_bytes: int) -> bytearray:
    """Create a structured compressible binary buffer (records + repeated templates + numeric fields)."""
    out = bytearray()
    block_templates = [
        (f"HEADER_BLOCK_{i:02d}|" + ("ABCD1234EFGH5678" * 16) + "\n").encode("ascii")
        for i in range(64)
    ]
    rec_id = 0
    while len(out) < total_bytes:
        tmpl = block_templates[rng.next_int(len(block_templates))]
        prefix = struct.pack("<IIQ", rec_id, rng.next_int(1000), rng.next_u64() & 0xFFFF)
        out.extend(prefix)
        out.extend(tmpl)
        rec_id += 1
    return out[:total_bytes]


def _make_log_lines(rng: SplitMix64, step: int, target_bytes: int, jsonl: bool) -> bytes:
    out = bytearray()
    seq = 0
    levels = ("INFO", "INFO", "INFO", "WARN", "DEBUG", "ERROR")
    mods = ("auth", "sync", "index", "cache", "worker", "storage", "query")
    while len(out) < target_bytes:
        lv = levels[rng.next_int(len(levels))]
        mod = mods[rng.next_int(len(mods))]
        lat = rng.next_int(4500)
        uid = rng.next_int(2000)
        ts = S3_BASE_MTIME + step * S3_STEP_SECONDS + (seq % 86400)
        if jsonl:
            line = (
                f'{{"ts":{ts},"step":{step},"seq":{seq},"level":"{lv}",'
                f'"module":"{mod}","user":{uid},"latency_us":{lat},"ok":{str(lv != "ERROR").lower()}}}\n'
            )
        else:
            line = (
                f"{ts} [{lv:5s}] {mod:8s} step={step:02d} seq={seq:06d} "
                f"user=u{uid:04d} latency_us={lat} status=200 msg=\"processed request batch\"\n"
            )
        out.extend(line.encode("ascii"))
        seq += 1
    return bytes(out)


class S3Generator:
    """Generates deterministic S3 office snapshots into a cache directory."""

    def __init__(self, cache_root: pathlib.Path, smoke: bool = False) -> None:
        self.cache_root = cache_root
        self.smoke = smoke
        self.num_steps = 5 if smoke else 21
        self.scale = 16 if smoke else 1  # divide sizes by 16 in smoke mode

    def build_all(self) -> List[SnapshotMeta]:
        rng = SplitMix64(S3_SEED)
        snap_root = self.cache_root / ("s3_smoke" if self.smoke else "s3_full")
        if snap_root.exists():
            shutil.rmtree(snap_root)
        snap_root.mkdir(parents=True, exist_ok=True)

        # 1. Initialize SQLite database in temp path
        db_work = snap_root / "_work.sqlite"
        conn = sqlite3.connect(str(db_work))
        conn.execute("PRAGMA page_size = 4096")
        conn.execute("PRAGMA journal_mode = DELETE")
        conn.execute(
            "CREATE TABLE records ("
            "id INTEGER PRIMARY KEY, "
            "category TEXT NOT NULL, "
            "title TEXT NOT NULL, "
            "body TEXT NOT NULL, "
            "amount INTEGER NOT NULL, "
            "updated_step INTEGER NOT NULL)"
        )
        conn.execute("CREATE INDEX idx_records_cat ON records(category)")
        init_rows = 600 if self.smoke else 10000
        cats = ("finance", "hr", "eng", "ops", "legal", "sales", "support", "design")
        rows = []
        for rid in range(1, init_rows + 1):
            cat = cats[rng.next_int(len(cats))]
            title = f"Item {rid:06d} - {cat} quarterly ledger entry"
            body = (
                f"Record #{rid:06d} summary for department {cat}. "
                + ("Standard operational notes and audit metadata. " * 12)
                + f"token={rng.next_u64():016x}"
            )
            rows.append((rid, cat, title, body, rng.next_int(1_000_000), 1))
        conn.executemany("INSERT INTO records VALUES (?, ?, ?, ?, ?, ?)", rows)
        conn.commit()
        next_rid = init_rows + 1

        # 2. Initialize logs
        init_log_bytes = (2 * 1024 * 1024) // self.scale
        step_log_bytes = (128 * 1024) // self.scale
        app_log = bytearray(_make_log_lines(rng, 1, init_log_bytes, jsonl=False))
        events_log = bytearray(_make_log_lines(rng, 1, init_log_bytes, jsonl=True))

        # 3. Initialize 3 office ZIP files (docx / xlsx / pptx)
        office_docs = []
        media_size = (1536 * 1024) // self.scale
        para_count = 60 if self.smoke else 400
        for name in ("docs/report.docx", "docs/budget.xlsx", "docs/slides.pptx"):
            paras = [
                f"Section {i:03d}: Quarterly review paragraph with standard business phrasing "
                f"and reference code {rng.next_u64():012x}."
                for i in range(para_count)
            ]
            # 2 static high-entropy media blobs inside each zip
            media = [
                ("img01.bin", rng.next_bytes(media_size)),
                ("img02.bin", rng.next_bytes(media_size // 2)),
            ]
            office_docs.append((name, paras, media))

        # 4. Initialize two large binary files (compressible + high-entropy)
        big_size = (16 * 1024 * 1024) // self.scale
        patch_size = 4096
        big_comp = _make_compressible_binary(rng, big_size)
        big_rand = bytearray(rng.next_bytes(big_size))

        # 5. Static office backdrop (~100 files, ~18 MiB full / ~1.1 MiB smoke)
        static_files: Dict[str, Tuple[bytes, int]] = {}
        n_md = 12 if self.smoke else 45
        n_csv = 8 if self.smoke else 30
        n_assets = 6 if self.smoke else 25
        for i in range(n_md):
            sz = (120 * 1024) // self.scale
            txt = (
                f"# Archive Note {i:03d}\n\n"
                + "\n".join(
                    f"- Bullet {j:04d}: Project milestone documentation ref={rng.next_u64():08x}"
                    for j in range(max(10, sz // 64))
                )
                + "\n"
            ).encode("utf-8")
            static_files[f"docs/archive/note_{i:03d}.md"] = (txt, S3_BASE_MTIME)
        for i in range(n_csv):
            sz = (240 * 1024) // self.scale
            lines = ["id,dept,quarter,value,checksum"]
            for j in range(max(20, sz // 40)):
                lines.append(f"{j},{cats[j % len(cats)]},2026Q{(j % 4) + 1},{rng.next_int(99999)},{rng.next_u64() & 0xFFFFFF:06x}")
            static_files[f"sheets/ledger_{i:03d}.csv"] = (("\n".join(lines) + "\n").encode("ascii"), S3_BASE_MTIME)
        for i in range(n_assets):
            sz = (256 * 1024) // self.scale
            static_files[f"assets/media_{i:03d}.bin"] = (rng.next_bytes(sz), S3_BASE_MTIME)

        # Draft files to be deleted periodically
        drafts_to_delete: Dict[int, List[str]] = {}
        if self.smoke:
            del_steps = (3, 5)
        else:
            del_steps = (5, 10, 15, 20)
        for ds in del_steps:
            p1 = f"docs/drafts/old_draft_s{ds:02d}_a.md"
            p2 = f"docs/drafts/old_draft_s{ds:02d}_b.csv"
            static_files[p1] = ((f"# Draft to delete at step {ds}\n" + "draft line\n" * 400).encode("utf-8"), S3_BASE_MTIME)
            static_files[p2] = (("k,v\n" + "\n".join(f"{k},{k*17}" for k in range(800)) + "\n").encode("ascii"), S3_BASE_MTIME)
            drafts_to_delete[ds] = [p1, p2]

        snapshots: List[SnapshotMeta] = []
        current_files: Dict[str, Tuple[bytes, int]] = dict(static_files)

        for step in range(1, self.num_steps + 1):
            step_mtime = S3_BASE_MTIME + (step - 1) * S3_STEP_SECONDS

            if step > 1:
                # Mutate SQLite: +5 inserts, 10 updates, 2 deletes
                for _ in range(5):
                    cat = cats[rng.next_int(len(cats))]
                    conn.execute(
                        "INSERT INTO records VALUES (?, ?, ?, ?, ?, ?)",
                        (
                            next_rid,
                            cat,
                            f"Item {next_rid:06d} - added step {step}",
                            f"Inserted at step {step} " + ("audit payload " * 12) + f"{rng.next_u64():016x}",
                            rng.next_int(1_000_000),
                            step,
                        ),
                    )
                    next_rid += 1
                for _ in range(10):
                    target_id = 1 + rng.next_int(init_rows)
                    conn.execute(
                        "UPDATE records SET amount = ?, updated_step = ?, body = ? WHERE id = ?",
                        (
                            rng.next_int(1_000_000),
                            step,
                            f"Updated at step {step} " + ("revised operational notes " * 10) + f"{rng.next_u64():016x}",
                            target_id,
                        ),
                    )
                for j in range(2):
                    del_id = 10 + (step - 2) * 3 + j
                    conn.execute("DELETE FROM records WHERE id = ?", (del_id,))
                conn.commit()

                # Append to logs
                app_log.extend(_make_log_lines(rng, step, step_log_bytes, jsonl=False))
                events_log.extend(_make_log_lines(rng, step, step_log_bytes, jsonl=True))

                # Edit a few paragraphs in each office ZIP
                for _, paras, _ in office_docs:
                    for _ in range(3):
                        pidx = rng.next_int(len(paras))
                        paras[pidx] = (
                            f"Section {pidx:03d}: Revised in step {step:02d} with updated figures "
                            f"{rng.next_int(99999)} ref={rng.next_u64():012x}."
                        )

                # Patch 4 KiB in the interior of both large binary files
                off1 = (big_size // 4) + rng.next_int(max(1, big_size // 2 - patch_size))
                big_comp[off1 : off1 + patch_size] = _make_compressible_binary(rng, patch_size)
                off2 = (big_size // 4) + rng.next_int(max(1, big_size // 2 - patch_size))
                big_rand[off2 : off2 + patch_size] = rng.next_bytes(patch_size)

                # Periodic new document
                if step % 2 == 0:
                    new_path = f"docs/updates/memo_s{step:02d}.md"
                    memo = (
                        f"# Weekly Memo Step {step:02d}\n\n"
                        + "\n".join(f"Line {k:04d}: status update {rng.next_u64():012x}" for k in range(300))
                        + "\n"
                    ).encode("utf-8")
                    current_files[new_path] = (memo, step_mtime)

                # Periodic deletions
                for dp in drafts_to_delete.get(step, []):
                    current_files.pop(dp, None)

            # Materialize mutable files for this step
            # Close and reopen or read committed sqlite file directly (DELETE journal mode guarantees clean file)
            conn.commit()
            current_files["data/records.sqlite"] = (db_work.read_bytes(), step_mtime)
            current_files["logs/app.log"] = (bytes(app_log), step_mtime)
            current_files["logs/events.jsonl"] = (bytes(events_log), step_mtime)
            for name, paras, media in office_docs:
                current_files[name] = (_make_office_zip(name, step, paras, media), step_mtime)
            current_files["media/project.bin"] = (bytes(big_comp), step_mtime)
            current_files["data/checkpoint.dat"] = (bytes(big_rand), step_mtime)

            # Write snapshot directory to disk cache
            sdir = snap_root / f"s{step:02d}"
            entries: Dict[str, FileEntry] = {}
            for rel, (data, mtime) in sorted(current_files.items()):
                write_file_with_mtime(sdir / pathlib.PurePosixPath(rel), data, mtime)
                entries[rel] = FileEntry(
                    path=rel,
                    size=len(data),
                    sha256=hashlib.sha256(data).hexdigest(),
                    mtime=mtime,
                )
            snapshots.append(
                SnapshotMeta(
                    index=step,
                    label=f"s{step:02d}",
                    commit=f"s3-seed{S3_SEED}-step{step:02d}",
                    files=entries,
                )
            )

        conn.close()
        db_work.unlink(missing_ok=True)
        return snapshots

    def snapshot_dir(self, step: int) -> pathlib.Path:
        return self.cache_root / ("s3_smoke" if self.smoke else "s3_full") / f"s{step:02d}"


def compute_step_diffs(snapshots: List[SnapshotMeta]) -> List[StepDiff]:
    diffs: List[StepDiff] = []
    seen_hashes: set[str] = set()
    prev: Optional[SnapshotMeta] = None
    for snap in snapshots:
        if prev is None:
            added = sorted(snap.files.keys())
            diffs.append(
                StepDiff(
                    step_index=snap.index,
                    label=snap.label,
                    added=added,
                    modified=[],
                    deleted=[],
                    unchanged=0,
                    exact_renames=0,
                    exact_rename_bytes=0,
                    reused_any_history=0,
                    reused_any_history_bytes=0,
                    mtime_only_changes=0,
                )
            )
            for e in snap.files.values():
                seen_hashes.add(e.sha256)
            prev = snap
            continue

        added: List[str] = []
        modified: List[str] = []
        deleted: List[str] = []
        unchanged = 0
        mtime_only = 0

        for rel, cur_e in snap.files.items():
            old_e = prev.files.get(rel)
            if old_e is None:
                added.append(rel)
            elif old_e.sha256 != cur_e.sha256:
                modified.append(rel)
            else:
                unchanged += 1
                if old_e.mtime != cur_e.mtime:
                    mtime_only += 1
        for rel in prev.files:
            if rel not in snap.files:
                deleted.append(rel)

        added.sort()
        modified.sort()
        deleted.sort()

        deleted_hashes: Dict[str, int] = {}
        for rel in deleted:
            h = prev.files[rel].sha256
            deleted_hashes[h] = deleted_hashes.get(h, 0) + 1

        exact_renames = 0
        exact_rename_bytes = 0
        reused_any = 0
        reused_any_bytes = 0
        del_pool = dict(deleted_hashes)
        for rel in added:
            e = snap.files[rel]
            if del_pool.get(e.sha256, 0) > 0:
                del_pool[e.sha256] -= 1
                exact_renames += 1
                exact_rename_bytes += e.size
            if e.sha256 in seen_hashes:
                reused_any += 1
                reused_any_bytes += e.size

        diffs.append(
            StepDiff(
                step_index=snap.index,
                label=snap.label,
                added=added,
                modified=modified,
                deleted=deleted,
                unchanged=unchanged,
                exact_renames=exact_renames,
                exact_rename_bytes=exact_rename_bytes,
                reused_any_history=reused_any,
                reused_any_history_bytes=reused_any_bytes,
                mtime_only_changes=mtime_only,
            )
        )
        for e in snap.files.values():
            seen_hashes.add(e.sha256)
        prev = snap
    return diffs


def main() -> int:
    """Quick CLI self-check to print dataset summary without packing."""
    import argparse

    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", type=pathlib.Path, default=pathlib.Path("."))
    ap.add_argument("--work", type=pathlib.Path, required=True)
    ap.add_argument("--smoke", action="store_true")
    args = ap.parse_args()

    with GitBlobReader(args.repo) as reader:
        for ds in ("S1", "S2"):
            snaps = load_git_snapshots(args.repo, ds, reader, smoke=args.smoke)
            diffs = compute_step_diffs(snaps)
            print(
                f"{ds}: snaps={len(snaps)}, s01={len(snaps[0].files)}f/{snaps[0].total_bytes():,}B, "
                f"last={len(snaps[-1].files)}f/{snaps[-1].total_bytes():,}B, "
                f"sumA={sum(d.added.__len__() for d in diffs[1:])}, "
                f"sumM={sum(d.modified.__len__() for d in diffs[1:])}, "
                f"sumD={sum(d.deleted.__len__() for d in diffs[1:])}, "
                f"renames={sum(d.exact_renames for d in diffs[1:])}"
            )
    gen = S3Generator(args.work, smoke=args.smoke)
    snaps = gen.build_all()
    diffs = compute_step_diffs(snaps)
    print(
        f"S3: snaps={len(snaps)}, s01={len(snaps[0].files)}f/{snaps[0].total_bytes():,}B, "
        f"last={len(snaps[-1].files)}f/{snaps[-1].total_bytes():,}B, "
        f"sumA={sum(d.added.__len__() for d in diffs[1:])}, "
        f"sumM={sum(d.modified.__len__() for d in diffs[1:])}, "
        f"sumD={sum(d.deleted.__len__() for d in diffs[1:])}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
