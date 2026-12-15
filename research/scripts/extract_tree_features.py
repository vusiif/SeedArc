# SPDX-License-Identifier: GPL-3.0-or-later
"""Deterministic cheap feature extractor for SeedArc offline parameter search (DEV-071).

    python -I -B research/scripts/extract_tree_features.py <tree_dir>
        [--tier 0|1a|1b] [--max-probe-files 512] [--json-out OUT]

Extracts strictly zero-trial-compression features aligned with core/solid/ pipeline stages:
- Tier 0 (0 extra file reads): paths, sizes, directory concentration, static extension classes,
  and same-size duplicate upper bound (matches core/solid/layout.cpp size-counting).
- Tier 1a (exact whole-file dedup, reads only same-size non-empty candidates): exact dedup ratio
  and unique bytes (matches core/solid/layout.cpp single-group dedup semantics).
- Tier 1b (bounded head probe: top-K largest files >= 4 KiB ordered by (-size, rel_path), reading
  only the first 4096 bytes each, capped at K * 4 KiB): exact ADR-0019 x86 image share, compressed
  format magic share, text share, UTF-8 CJK 3-byte share, and byte-weighted 1st-order entropy /
  high-entropy (>= 7.5 bits/byte) share for incompressible crossover detection.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import sys
import time

HEAD_BYTES = 4096
MiB = 1 << 20

EXT_TEXT_SRC = frozenset({
    '.c', '.h', '.cc', '.cpp', '.cxx', '.hpp', '.hxx', '.hh', '.inc', '.inl',
    '.rs', '.py', '.js', '.mjs', '.cjs', '.ts', '.tsx', '.jsx', '.go', '.java',
    '.kt', '.swift', '.cs', '.rb', '.php', '.pl', '.lua', '.r', '.scala', '.zig',
    '.sh', '.bash', '.zsh', '.ps1', '.bat', '.cmd', '.nu', '.cmake', '.mk',
    '.md', '.markdown', '.txt', '.rst', '.tex', '.org', '.adoc', '.po', '.pot',
    '.json', '.jsonl', '.yaml', '.yml', '.toml', '.ini', '.cfg', '.conf', '.xml',
    '.html', '.htm', '.css', '.scss', '.less', '.svg', '.csv', '.tsv', '.sql',
    '.log', '.diff', '.patch', '.v', '.sv', '.vhdl', '.s', '.asm',
})
EXT_BIN_EXEC = frozenset({
    '.exe', '.dll', '.so', '.dylib', '.sys', '.ocx', '.cpl',
    '.obj', '.o', '.a', '.lib', '.rlib', '.pdb', '.elf', '.bin', '.wasm', '.msi',
})
EXT_COMPRESSED_MEDIA = frozenset({
    '.zip', '.7z', '.rar', '.gz', '.tgz', '.xz', '.txz', '.zst', '.tzst', '.bz2', '.lz4', '.lzma',
    '.cab', '.deb', '.rpm', '.dmg', '.apk', '.ipa', '.jar', '.war', '.whl', '.crate', '.sarc',
    '.png', '.jpg', '.jpeg', '.webp', '.gif', '.avif', '.heic', '.heif', '.jp2',
    '.mp3', '.aac', '.m4a', '.ogg', '.opus', '.flac', '.wma',
    '.mp4', '.mkv', '.avi', '.mov', '.webm', '.wmv', '.flv', '.m4v',
    '.pdf', '.woff', '.woff2', '.pak',
})
EXT_OFFICE_ZIP = frozenset({
    '.docx', '.xlsx', '.pptx', '.docm', '.xlsm', '.pptm', '.odt', '.ods', '.odp', '.epub',
})


def is_x86_image(head: bytes, file_size: int) -> bool:
    """Matches core/codec/x86_filter.hpp (ADR-0019) exactly."""
    if file_size <= HEAD_BYTES or len(head) < HEAD_BYTES:
        return False
    if head[:2] == b'MZ':
        off = struct.unpack_from('<I', head, 0x3C)[0]
        if off <= len(head) - 6 and head[off:off + 4] == b'PE\x00\x00':
            machine = struct.unpack_from('<H', head, off + 4)[0]
            return machine in (0x8664, 0x014C)
        return False
    if head[:4] == b'\x7fELF' and len(head) >= 20:
        etype, machine = struct.unpack_from('<HH', head, 16)
        return etype in (2, 3) and machine in (62, 3)
    if head[:4] == b'\xcf\xfa\xed\xfe' and len(head) >= 8:
        cputype = struct.unpack_from('<I', head, 4)[0]
        return cputype == 0x01000007
    return False


def is_compressed_magic(head: bytes) -> bool:
    """Detect common compressed/media container magics in the first 16+ bytes."""
    if len(head) < 4:
        return False
    if head.startswith((
        b'PK\x03\x04',                 # ZIP / DOCX / XLSX / JAR / WHL / APK
        b'\x89PNG\r\n\x1a\n',          # PNG
        b'\xff\xd8\xff',               # JPEG
        b'GIF87a', b'GIF89a',          # GIF
        b'%PDF-',                      # PDF
        b'\x1f\x8b',                   # GZIP
        b'\x28\xb5\x2f\xfd',           # Zstandard
        b'7z\xbc\xaf\x27\x1c',         # 7-Zip
        b'\xfd7zXZ\x00',               # XZ
        b'BZh',                        # bzip2
        b'Rar!\x1a\x07',               # RAR
        b'fLaC',                       # FLAC
        b'OggS',                       # Ogg / Opus / Vorbis
        b'ID3',                        # MP3 with ID3
        b'wOF2', b'wOFF',              # WOFF2 / WOFF
        b'\x04\x22\x4d\x18',           # LZ4 frame
        b'SARC',                       # SeedArc
    )):
        return True
    if len(head) >= 12 and head[:4] == b'RIFF' and head[8:12] == b'WEBP':
        return True
    if len(head) >= 12 and head[4:8] == b'ftyp':  # MP4 / M4A / MOV / HEIC / AVIF
        return True
    if len(head) >= 4 and head[:4] == b'\x1a\x45\xdf\xa3':  # Matroska / WebM
        return True
    return False


def classify_text_and_cjk(head: bytes):
    """Returns (is_text, utf8_cjk_byte_ratio)."""
    n = len(head)
    if n == 0 or b'\x00' in head:
        return False, 0.0
    printable = 0
    for b in head:
        if b in (9, 10, 13) or 32 <= b <= 126 or b >= 128:
            printable += 1
    is_text = (printable / n) >= 0.95

    # Count valid 3-byte UTF-8 CJK Unified Ideographs / CJK punctuation sequences (lead 0xE3..0xE9).
    cjk_bytes = 0
    i = 0
    while i + 2 < n:
        b0 = head[i]
        if 0xE3 <= b0 <= 0xE9 and 0x80 <= head[i + 1] <= 0xBF and 0x80 <= head[i + 2] <= 0xBF:
            cjk_bytes += 3
            i += 3
        else:
            i += 1
    return is_text, cjk_bytes / n


def byte_entropy_bits(buf: bytes) -> float:
    n = len(buf)
    if n == 0:
        return 0.0
    counts = Counter(buf)
    ent = 0.0
    for c in counts.values():
        p = c / n
        ent -= p * math.log2(p)
    return ent


def open_path(p: Path) -> Path:
    if os.name == 'nt':
        return Path('\\\\?\\' + str(p.resolve()))
    return p


def quantile_sorted(vals, q: float):
    if not vals:
        return 0
    idx = min(len(vals) - 1, int(q * (len(vals) - 1)))
    return vals[idx]


def extract_features(root: Path, tier: str = '1b', max_probe_files: int = 512):
    root = root.resolve()

    # --- Tier 0: strict zero-read metadata walk ---
    t0 = time.monotonic()
    files = []  # (rel_posix, size, full_path)
    dirs = set()
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        filenames.sort()
        dp = Path(dirpath)
        rel_dir = '' if dp == root else dp.relative_to(root).as_posix()
        if rel_dir:
            dirs.add(rel_dir)
        for fn in filenames:
            fp = dp / fn
            st = fp.lstat()
            if not (st.st_mode & 0o170000 == 0o100000):  # regular files only
                continue
            rel = f'{rel_dir}/{fn}' if rel_dir else fn
            files.append((rel, st.st_size, fp))

    files.sort(key=lambda x: x[0])
    non_empty_dirs = set()
    for rel, _, _ in files:
        parts = rel.split('/')
        for k in range(1, len(parts)):
            non_empty_dirs.add('/'.join(parts[:k]))
    empty_dir_count = sum(1 for d in dirs if d not in non_empty_dirs)

    total_bytes = sum(sz for _, sz, _ in files)
    file_count = len(files)
    empty_file_count = sum(1 for _, sz, _ in files if sz == 0)
    sizes_sorted = sorted(sz for _, sz, _ in files)
    denom = total_bytes if total_bytes > 0 else 1

    gt16 = sum(sz for _, sz, _ in files if sz > 16 * MiB)
    gt32 = sum(sz for _, sz, _ in files if sz > 32 * MiB)
    gt64 = sum(sz for _, sz, _ in files if sz > 64 * MiB)

    depths = [rel.count('/') + 1 for rel, _, _ in files]
    dir1_bytes = Counter()
    ext_bytes = Counter()
    size_counts = Counter()
    for rel, sz, _ in files:
        dir1 = rel.split('/', 1)[0] if '/' in rel else ''
        dir1_bytes[dir1] += sz
        if sz > 0:
            size_counts[sz] += 1
        base = rel.rsplit('/', 1)[-1]
        ext = ('.' + base.rsplit('.', 1)[1].lower()) if '.' in base else ''
        if ext in EXT_TEXT_SRC:
            ext_bytes['text_src'] += sz
        elif ext in EXT_BIN_EXEC:
            ext_bytes['bin_exec'] += sz
        elif ext in EXT_COMPRESSED_MEDIA:
            ext_bytes['compressed_media'] += sz
        elif ext in EXT_OFFICE_ZIP:
            ext_bytes['office_zip'] += sz
        else:
            ext_bytes['other'] += sz

    dup_upper_bytes = sum(sz * (cnt - 1) for sz, cnt in size_counts.items() if cnt > 1)
    tier0_s = round(time.monotonic() - t0, 5)

    out = {
        'tree': root.name,
        'tier_requested': tier,
        'tier0': {
            'file_count': file_count,
            'empty_file_count': empty_file_count,
            'empty_dir_count': empty_dir_count,
            'total_bytes': total_bytes,
            'max_file_bytes': sizes_sorted[-1] if sizes_sorted else 0,
            'median_file_bytes': quantile_sorted(sizes_sorted, 0.50),
            'p90_file_bytes': quantile_sorted(sizes_sorted, 0.90),
            'share_gt_16mib': round(gt16 / denom, 6),
            'share_gt_32mib': round(gt32 / denom, 6),
            'share_gt_64mib': round(gt64 / denom, 6),
            'mean_path_depth': round(sum(depths) / file_count, 4) if file_count else 0.0,
            'max_path_depth': max(depths) if depths else 0,
            'dir1_count': len(dir1_bytes),
            'dir1_top1_share': round((dir1_bytes.most_common(1)[0][1] / denom), 6) if dir1_bytes else 0.0,
            'dup_size_upper_bytes': dup_upper_bytes,
            'dup_size_upper_ratio': round(dup_upper_bytes / denom, 6),
            'ext_text_src_ratio': round(ext_bytes['text_src'] / denom, 6),
            'ext_bin_exec_ratio': round(ext_bytes['bin_exec'] / denom, 6),
            'ext_compressed_media_ratio': round(ext_bytes['compressed_media'] / denom, 6),
            'ext_office_zip_ratio': round(ext_bytes['office_zip'] / denom, 6),
            'ext_other_ratio': round(ext_bytes['other'] / denom, 6),
            'wall_s': tier0_s,
        },
    }

    # --- Tier 1a: exact whole-file dedup (reads only same-size non-empty candidates) ---
    if tier in ('1a', '1b'):
        t1a = time.monotonic()
        by_size = defaultdict(list)
        for rel, sz, fp in files:
            if sz > 0 and size_counts[sz] > 1:
                by_size[sz].append((rel, fp))
        dedup_saved = 0
        cand_files_read = 0
        cand_bytes_read = 0
        for sz, group in sorted(by_size.items()):
            seen_hashes = set()
            for _, fp in group:
                h = hashlib.sha256()
                with open_path(fp).open('rb') as f:
                    for blk in iter(lambda: f.read(MiB), b''):
                        h.update(blk)
                cand_files_read += 1
                cand_bytes_read += sz
                d = h.digest()
                if d in seen_hashes:
                    dedup_saved += sz
                else:
                    seen_hashes.add(d)
        tier1a_s = round(time.monotonic() - t1a, 5)
        out['tier1a'] = {
            'dedup_saved_bytes': dedup_saved,
            'dedup_ratio': round(dedup_saved / denom, 6),
            'unique_bytes': total_bytes - dedup_saved,
            'candidate_files_read': cand_files_read,
            'candidate_bytes_read': cand_bytes_read,
            'wall_s': tier1a_s,
        }

    # --- Tier 1b: bounded deterministic head probe (top-K largest >= 4 KiB, first 4 KiB each) ---
    if tier == '1b':
        t1b = time.monotonic()
        eligible = [(rel, sz, fp) for rel, sz, fp in files if sz >= HEAD_BYTES]
        eligible.sort(key=lambda x: (-x[1], x[0]))
        picked = eligible[:max_probe_files]

        covered_bytes = 0
        bytes_read = 0
        x86_b = 0
        comp_magic_b = 0
        text_b = 0
        cjk_weighted = 0.0
        ent_weighted = 0.0
        high_ent_75_b = 0
        high_ent_70_b = 0

        for _, sz, fp in picked:
            with open_path(fp).open('rb') as f:
                head = f.read(HEAD_BYTES)
            bytes_read += len(head)
            covered_bytes += sz
            if is_x86_image(head, sz):
                x86_b += sz
            if is_compressed_magic(head):
                comp_magic_b += sz
            is_txt, cjk_r = classify_text_and_cjk(head)
            if is_txt:
                text_b += sz
            cjk_weighted += sz * cjk_r
            ent = byte_entropy_bits(head)
            ent_weighted += sz * ent
            if ent >= 7.5:
                high_ent_75_b += sz
            if ent >= 7.0:
                high_ent_70_b += sz

        cov_denom = covered_bytes if covered_bytes > 0 else 1
        tier1b_s = round(time.monotonic() - t1b, 5)
        out['tier1b'] = {
            'max_probe_files': max_probe_files,
            'files_probed': len(picked),
            'bytes_read': bytes_read,
            'covered_bytes': covered_bytes,
            'coverage_ratio': round(covered_bytes / denom, 6),
            'probe_x86_ratio': round(x86_b / cov_denom, 6),
            'probe_magic_compressed_ratio': round(comp_magic_b / cov_denom, 6),
            'probe_text_ratio': round(text_b / cov_denom, 6),
            'probe_utf8_cjk_ratio': round(cjk_weighted / cov_denom, 6),
            'probe_weighted_entropy': round(ent_weighted / cov_denom, 4) if covered_bytes else 0.0,
            'probe_high_entropy_75_ratio': round(high_ent_75_b / cov_denom, 6),
            'probe_high_entropy_70_ratio': round(high_ent_70_b / cov_denom, 6),
            'wall_s': tier1b_s,
        }

    return out


def main(argv=None):
    p = argparse.ArgumentParser(description='Extract cheap deterministic tree features (Tier 0 / 1a / 1b).')
    p.add_argument('tree_dir', type=Path)
    p.add_argument('--tier', choices=('0', '1a', '1b'), default='1b')
    p.add_argument('--max-probe-files', type=int, default=512)
    p.add_argument('--json-out', type=Path)
    args = p.parse_args(argv)

    rep = extract_features(args.tree_dir, tier=args.tier, max_probe_files=args.max_probe_files)
    text = json.dumps(rep, indent=2, sort_keys=True, ensure_ascii=False) + '\n'
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(text, encoding='utf-8')
    else:
        sys.stdout.write(text)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
