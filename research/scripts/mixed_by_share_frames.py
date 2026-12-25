# SPDX-License-Identifier: GPL-3.0-or-later
"""Read per-frame raw/stored sizes from SeedArc format version 2 (.sarc) archives and simulate
share-based mixing of two recipes (research/ideas/mixed-by-share-r0.md).

Pure Python standard library (uses Python 3.14+ `compression.zstd` when available, falling back
to `zstd -dc` CLI on Python 3.12). Reads only the header, footer, SARCAUX2, and SARCIDX2 records
without loading frame payloads into memory.
"""
from __future__ import annotations

import argparse
import json
import struct
import subprocess
from fractions import Fraction
from pathlib import Path
from typing import Any, Dict, List, Sequence, Tuple

HEADER_MAGIC = b"SEEDARC1"
FOOTER_MAGIC = b"SARCEND2"
IDX_TAG = b"SARCIDX2"
AUX_TAG = b"SARCAUX2"
HEADER_BYTES = 32
FOOTER_BYTES = 44
RECORD_HEAD = 24
RECORD_OVERHEAD = 28

_CRC32C_TABLE: List[int] = []
for _v in range(256):
    _c = _v
    for _ in range(8):
        _c = (_c >> 1) ^ (0x82F63B78 if (_c & 1) else 0)
    _CRC32C_TABLE.append(_c)


def crc32c(data: bytes) -> int:
    c = 0xFFFFFFFF
    table = _CRC32C_TABLE
    for b in data:
        c = table[(c ^ b) & 0xFF] ^ (c >> 8)
    return c ^ 0xFFFFFFFF


def decompress_zstd(blob: bytes) -> bytes:
    try:
        from compression import zstd  # type: ignore[import-not-found]

        return zstd.decompress(blob)
    except ImportError:
        proc = subprocess.run(["zstd", "-dc"], input=blob, capture_output=True, check=True)
        return proc.stdout


def _read_at(f, offset: int, size: int) -> bytes:
    f.seek(offset)
    buf = f.read(size)
    if len(buf) != size:
        raise ValueError(f"short read at offset {offset} (wanted {size}, got {len(buf)})")
    return buf


def _open_record(f, expected_tag: bytes, offset: int, expected_size: int | None = None) -> Tuple[bytes, int]:
    head = _read_at(f, offset, RECORD_HEAD)
    tag = head[:8]
    if tag != expected_tag:
        raise ValueError(f"expected record tag {expected_tag!r} at {offset}, got {tag!r}")
    own_off, raw_len, stored_len = struct.unpack_from("<QII", head, 8)
    if own_off != offset or raw_len == 0:
        raise ValueError(f"invalid record header at {offset}")
    total_size = RECORD_OVERHEAD + stored_len
    if expected_size is not None and total_size != expected_size:
        raise ValueError(f"record size mismatch at {offset}: {total_size} vs {expected_size}")
    body = _read_at(f, offset, total_size)
    stored_crc = struct.unpack_from("<I", body, total_size - 4)[0]
    if crc32c(body[:-4]) != stored_crc:
        raise ValueError(f"CRC32C mismatch on {expected_tag!r} record at {offset}")
    raw = decompress_zstd(body[RECORD_HEAD : total_size - 4])
    if len(raw) != raw_len:
        raise ValueError(f"decompressed length mismatch: {len(raw)} vs {raw_len}")
    return raw, total_size


def _skip_paths(buf: bytes, pos: int, count: int) -> int:
    if count == 0:
        return pos
    # shared u16[count], rest u16[count], then sum(rest) bytes
    need = count * 4
    if pos + need > len(buf):
        raise ValueError("truncated path lengths in SARCIDX2")
    rest_lens = struct.unpack_from(f"<{count}H", buf, pos + count * 2)
    pos += need + sum(rest_lens)
    if pos > len(buf):
        raise ValueError("truncated path bytes in SARCIDX2")
    return pos


def read_sarc2_frames(archive_path: Path) -> Dict[str, Any]:
    """Parse a format version 2 unencrypted single-generation archive and return per-frame sizes."""
    archive_size = archive_path.stat().st_size
    if archive_size < HEADER_BYTES + FOOTER_BYTES:
        raise ValueError("file too small to be a format version 2 archive")

    with archive_path.open("rb") as f:
        hdr = _read_at(f, 0, HEADER_BYTES)
        if hdr[:8] != HEADER_MAGIC:
            raise ValueError("not a SeedArc archive")
        version, flags = struct.unpack_from("<II", hdr, 8)
        if version != 2:
            raise ValueError(f"expected format version 2, got {version}")
        if (flags & 4) != 0:
            raise ValueError("encrypted format version 2 archives are not supported by this reader")
        if crc32c(hdr[:28]) != struct.unpack_from("<I", hdr, 28)[0]:
            raise ValueError("header CRC32C mismatch")

        foot_off = archive_size - FOOTER_BYTES
        foot = _read_at(f, foot_off, FOOTER_BYTES)
        if foot[-8:] != FOOTER_MAGIC:
            raise ValueError("bad format version 2 footer magic")
        own_foot, aux_off, aux_bytes, _fflags, _features, foot_crc = struct.unpack_from(
            "<QQIIQI", foot, 0
        )
        if own_foot != foot_off or crc32c(foot[:32]) != foot_crc:
            raise ValueError("footer offset or CRC32C mismatch")

        aux_raw, aux_total = _open_record(f, AUX_TAG, aux_off, aux_bytes)
        gen_num, aux_flags, gen_start, idx_bytes = struct.unpack_from("<IIQI", aux_raw, 0)
        if gen_num != 0:
            raise ValueError(f"expected single-generation archive, found generation {gen_num}")
        if aux_flags != 0:
            raise ValueError("expected --front-tables off (aux_flags == 0)")

        idx_off = aux_off - idx_bytes
        idx_raw, idx_total = _open_record(f, IDX_TAG, idx_off, idx_bytes)

    pos = 0
    mapping_rev, _res, seed = struct.unpack_from("<HHI", idx_raw, pos)
    pos += 8

    # Grouping: nkeys u32, nkeys * (u16 len + bytes + u8 id), ngroups u32
    (nkeys,) = struct.unpack_from("<I", idx_raw, pos)
    pos += 4
    for _ in range(nkeys):
        (klen,) = struct.unpack_from("<H", idx_raw, pos)
        pos += 2 + klen + 1
    (ngroups,) = struct.unpack_from("<I", idx_raw, pos)
    pos += 4

    nfiles, nframes, ndirs = struct.unpack_from("<III", idx_raw, pos)
    pos += 12
    pos = _skip_paths(idx_raw, pos, nfiles)
    # 6 file numeric columns: u64 size, i64 modified, u32 frame, u64 frame_offset, u32 frames, u32 crc = 36 B/file
    pos += nfiles * 36

    if pos + nframes * 55 > len(idx_raw):
        raise ValueError("truncated frame table in SARCIDX2")
    raws = struct.unpack_from(f"<{nframes}Q", idx_raw, pos)
    pos += nframes * 8
    storeds = struct.unpack_from(f"<{nframes}Q", idx_raw, pos)
    pos += nframes * 8
    groups = struct.unpack_from(f"<{nframes}B", idx_raw, pos)
    pos += nframes
    codecs = struct.unpack_from(f"<{nframes}B", idx_raw, pos)
    pos += nframes
    filters = struct.unpack_from(f"<{nframes}B", idx_raw, pos)
    pos += nframes
    dicts = struct.unpack_from(f"<{nframes}I", idx_raw, pos)
    pos += nframes * 4
    # Skip 32-byte SHA-256 per frame + directory paths
    pos += nframes * 32
    pos = _skip_paths(idx_raw, pos, ndirs)
    if pos != len(idx_raw):
        raise ValueError(f"trailing bytes in SARCIDX2: parsed {pos} of {len(idx_raw)}")

    frames = [
        {
            "index": i,
            "raw": int(raws[i]),
            "stored": int(storeds[i]),
            "group": int(groups[i]),
            "codec": int(codecs[i]),
            "filter": int(filters[i]),
            "dictionary": int(dicts[i]),
        }
        for i in range(nframes)
    ]
    index_bytes = HEADER_BYTES + idx_total + aux_total + FOOTER_BYTES
    stored_sum = sum(fr["stored"] for fr in frames)
    if gen_start == HEADER_BYTES and stored_sum + index_bytes != archive_size:
        raise ValueError(
            f"byte accounting mismatch: stored({stored_sum}) + index({index_bytes}) != archive({archive_size})"
        )
    return {
        "archive_bytes": archive_size,
        "index_bytes": index_bytes,
        "payload_bytes": stored_sum,
        "mapping_revision": mapping_rev,
        "seed": seed,
        "groups": ngroups,
        "files": nfiles,
        "frame_count": nframes,
        "frames": frames,
    }


def frame_uses_b(frame_index: int, share: Fraction) -> bool:
    """Exact integer arithmetic for mixed-by-share-r0 rule:
    frame i (0-based) uses recipe B iff floor((i + 1) * p) > floor(i * p).
    """
    num, den = share.numerator, share.denominator
    return ((frame_index + 1) * num) // den > (frame_index * num) // den


def assert_same_framing(info_a: Dict[str, Any], info_b: Dict[str, Any]) -> None:
    """Stop immediately if two archives do not have identical frame count and per-frame (raw, group)."""
    fa, fb = info_a["frames"], info_b["frames"]
    if len(fa) != len(fb):
        raise ValueError(f"frame count differs: {len(fa)} vs {len(fb)}")
    for i, (a, b) in enumerate(zip(fa, fb)):
        if a["raw"] != b["raw"] or a["group"] != b["group"]:
            raise ValueError(
                f"frame {i} framing differs: A=(raw={a['raw']}, group={a['group']}) "
                f"vs B=(raw={b['raw']}, group={b['group']})"
            )


def simulate_share_mix(
    info_a: Dict[str, Any],
    info_b: Dict[str, Any],
    *,
    cpu_time_a: float,
    cpu_time_b: float,
    shares: Sequence[Fraction] = (Fraction(1, 4), Fraction(1, 2), Fraction(3, 4)),
) -> List[Dict[str, Any]]:
    """Simulate mixing recipe A and recipe B at each share p."""
    assert_same_framing(info_a, info_b)
    fa, fb = info_a["frames"], info_b["frames"]
    total_raw = sum(f["raw"] for f in fa)
    # Use the larger index_bytes of the two endpoints as conservative single-archive container overhead.
    idx_bytes = max(int(info_a["index_bytes"]), int(info_b["index_bytes"]))

    out: List[Dict[str, Any]] = []
    for p in shares:
        raw_a = 0
        raw_b = 0
        stored_sum = 0
        frames_b = 0
        for i, (a, b) in enumerate(zip(fa, fb)):
            if frame_uses_b(i, p):
                stored_sum += int(b["stored"])
                raw_b += int(b["raw"])
                frames_b += 1
            else:
                stored_sum += int(a["stored"])
                raw_a += int(a["raw"])
        frac_b = (raw_b / total_raw) if total_raw > 0 else float(p)
        frac_a = 1.0 - frac_b
        est_cpu = frac_a * cpu_time_a + frac_b * cpu_time_b
        lin_bytes = (1.0 - float(p)) * info_a["archive_bytes"] + float(p) * info_b["archive_bytes"]
        mix_bytes = stored_sum + idx_bytes
        out.append({
            "share": f"{p.numerator}/{p.denominator}",
            "share_float": float(p),
            "frame_count": len(fa),
            "frames_a": len(fa) - frames_b,
            "frames_b": frames_b,
            "raw_share_b": round(frac_b, 6),
            "archive_bytes": mix_bytes,
            "linear_interp_bytes": round(lin_bytes, 1),
            "vs_linear_pct": round((mix_bytes - lin_bytes) / max(lin_bytes, 1.0) * 100.0, 4),
            "est_cpu_s": round(est_cpu, 4),
        })
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect sarc2 per-frame sizes and simulate share mixing")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ins = sub.add_parser("inspect", help="Print JSON frame table of a format v2 archive")
    p_ins.add_argument("archive", type=Path)

    p_sim = sub.add_parser("simulate", help="Simulate mixing two identically-framed sarc2 archives")
    p_sim.add_argument("archive_a", type=Path)
    p_sim.add_argument("archive_b", type=Path)
    p_sim.add_argument("--cpu-a", type=float, required=True)
    p_sim.add_argument("--cpu-b", type=float, required=True)
    p_sim.add_argument("--shares", default="1/4,1/2,3/4")

    args = ap.parse_args()
    if args.cmd == "inspect":
        info = read_sarc2_frames(args.archive)
        print(json.dumps(info, indent=2))
        return 0

    info_a = read_sarc2_frames(args.archive_a)
    info_b = read_sarc2_frames(args.archive_b)
    shares = [Fraction(s.strip()) for s in args.shares.split(",") if s.strip()]
    res = simulate_share_mix(info_a, info_b, cpu_time_a=args.cpu_a, cpu_time_b=args.cpu_b, shares=shares)
    print(json.dumps(res, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
