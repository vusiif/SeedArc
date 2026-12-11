# 20261211-parallel-extract-main-001 — DES-003 P2: writing files in parallel

- **Question**: with extraction writing files on several threads (DES-003 §9.2 P2, on top of the
  P1 parallel decoding), how much faster is a full extract on Windows and on Linux?
- **Code**: main at `676d469` (P1) plus the uncommitted P2 change: `core/solid/extract.cpp`
  (`Lane`, `ParallelWrite`, directories' creating handles released after `make_directories`),
  `core/solid/decode.{hpp,cpp}` (`Piece::frame`: shared ownership of the decoded frame),
  `ExtractOptions::{decode_jobs, write_jobs, memory_budget}`; tests in
  `tests/solid_format_tests.cpp`; `research/tools/decode_bench.cpp` gained an `extract` mode.
  Defaults stay 1 and 1; the CLI does not pass threads yet (P4).
- **Data**: dev040 `dev-trees.tar.zst`, cargo pool (about 30 k files) and rustup pool, as in
  `20261211-verify-tiers-main-001` and `20261211-windows-flush-main-001`.
- **Machine**: the Windows laptop (Ryzen 7 7840H, 8 cores / 16 threads, NVMe; Kaspersky and
  Defender real-time scanning on, as in the flush study). Windows: MSVC Release `build/msvc-sdk`;
  Linux: WSL2 ext4, GCC Release `build/rel`.
- **Method**: each tree is packed per tier with the CLI, then
  `seedarc_decode_bench extract ARCHIVE OUT DECODE WRITE 1` into a fresh directory, 3 rounds,
  combinations interleaved. Windows: `win_time.py` (cargo only); Linux: `wsl_time.sh`. Raw lines:
  `results/p2-win.jsonl` (36), `results/p2-wsl.jsonl` (60). The time covers the whole
  extract_archive: plan, directories, decode, write, the pre-publication check, publication
  (Linux: one syncfs, plan A).

## Results (median of 3, seconds)

Windows, cargo:

| Decode × write | fastest | medium |
| --- | ---: | ---: |
| 1 × 1 (before) | 20.44 | 18.67 |
| 1 × 4 | 8.17 | 7.89 |
| 1 × 8 | 7.58 | 6.39 |
| 4 × 8 | 7.24 | 6.39 |
| 8 × 8 | 7.21 | 6.54 |
| 8 × 16 | 6.77 | 6.03 |

Linux (WSL):

| Tree, tier | 1 × 1 | 4 × 1 | 1 × 4 | 4 × 4 | 8 × 8 |
| --- | ---: | ---: | ---: | ---: | ---: |
| cargo fastest | 2.85 | 2.69 | 2.11 | 2.11 | 2.05 |
| cargo medium | 3.19 | 2.63 | 2.53 | 2.10 | 1.95 |
| rustup fastest | 1.04 | 0.70 | 0.70 | 0.50 | 0.49 |
| rustup medium | 2.35 | 1.02 | 2.02 | 0.89 | 0.68 |

## Reading

- Windows: writing on several threads cuts the cargo extract about threefold (20.4 → 6.8–7.6 s).
  For comparison, 7-Zip extracted the same tree in 10.8 s in `20261211-windows-flush-main-001`
  (a different run, same machine).
- Linux also gains, unlike the Python model of the flush study, where more threads were slower
  once plan A removed the per-file fsync. The real program also reads back and hashes every file
  at commit, and that CPU work now runs in parallel. Decoding threads matter most for rustup
  medium (large LZMA2 frames), writing threads for many small files.
- What is left on Windows is largely the single-threaded check before publication (every file
  reopened and read again); P3 makes that parallel.

## Bug found while measuring

The first Windows run failed with 1 × 4: `relative create/open: Windows error 32` (sharing
violation). `make_directories` kept the last directory chain open by its creating handles, which
have DELETE access; directories are opened without FILE_SHARE_DELETE, so another lane could not
open them. The tests had missed it because their tree was flat. Fix: release the chain after
`make_directories`; the test tree now has nested directories, and with the fix taken out again
the test fails as expected (checked on MSVC).

## Checks run

- WSL: GCC Release 0 warnings, CTest 46/46; ASan `solid.*` 2/2; Clang TSan `solid.archive` 1/1, 0
  reports (parallel extraction with 1–64 writing threads, write / commit / read-back faults,
  damage, cancellation, a tiny memory budget).
- MSVC: Release 0 warnings, CTest 45/45; ASan Debug `solid.archive` 1/1.
- CLion diagnostics: not run (the IDE was not connected this session).

## Limits

- One machine, 3 rounds; warm caches; antivirus active on Windows, so per-file costs include its
  scanning. Defaults are not chosen here (P5).
