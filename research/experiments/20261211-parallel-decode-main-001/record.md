# 20261211-parallel-decode-main-001 — DES-003 P1: decoding frames in parallel

- **Question**: with `visit_files` decoding several frames at once (DES-003 §9.2, P1), how much
  faster is decode-only work (verify, the decode part of extract) on the dev trees, per tier?
- **Code**: main at `e1e42d1` plus the uncommitted P1 change (`core/solid/decode.{hpp,cpp}`:
  `DecodeOptions`, `visit_parallel`; tests in `tests/solid_format_tests.cpp`
  `parallel_decode_tests`; tool `research/tools/decode_bench.cpp`). Default stays 1 thread; no
  caller passes more yet (P2 adds `--jobs`).
- **Data**: dev040 `dev-trees.tar.zst` (cargo and rustup pools of `dup-local-dev-r1`), the same as
  `20261211-verify-tiers-main-001`.
- **Environment**: WSL2 Ubuntu on the Windows laptop (Ryzen 7 7840H, 8 cores / 16 threads), GCC
  Release build `build/rel`, archives on the WSL ext4 disk, page cache warm (one untimed decode
  before the timed rounds).
- **Method**: `run.sh`. Each tree is packed with the CLI per tier (fastest, medium, smallest); then
  3 rounds of `seedarc_decode_bench ARCHIVE J 1` for J = 1, 2, 4, 8, interleaved. The tool opens the
  archive and runs `visit_files` over every frame (decode + CRC32C of every file, nothing written).
  Raw lines: `results/p1-decode.jsonl` (72 lines).

## Results (median of 3, seconds; speed-up over 1 thread)

| Tree | Tier | Frames | 1 | 2 | 4 | 8 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| rustup | fastest | 9 | 0.340 | 0.195 (1.75×) | 0.126 (2.71×) | 0.090 (3.80×) |
| rustup | medium | 9 | 1.771 | 0.937 (1.89×) | 0.516 (3.43×) | 0.306 (5.79×) |
| rustup | smallest | 1 | 1.551 | 1.560 | 1.570 | 1.563 |
| cargo | fastest | 9 | 0.253 | 0.169 (1.50×) | 0.118 (2.14×) | 0.093 (2.73×) |
| cargo | medium | 9 | 0.751 | 0.478 (1.57×) | 0.295 (2.55×) | 0.192 (3.90×) |
| cargo | smallest | 1 | 0.832 | 0.854 | 0.840 | 0.865 |

## Reading

- Multi-frame tiers scale well; LZMA2 (medium) gains most because decoding dominates. rustup
  medium falls from 1.77 s to 0.31 s with 8 threads.
- The single-frame tiers (smaller, smallest on these trees) cannot gain from frame parallelism,
  as DES-003 predicted; the extra threads cost nothing measurable (within ±4 %).
- With 9 frames, 8 threads leave the last frame alone, so the curve flattens past ~9 threads; more
  frames (bigger trees) would scale further.
- This is decode only. Full extract also writes files (2.2–3.3 s here after plan A), so its total
  gain is smaller; P2/P3 measure that.

## Checks run with this change

- WSL GCC Release: 0 warnings, CTest 46/46; ASan (`solid.*`) 2/2; Clang TSan `solid.archive` 1/1
  with 0 reports (includes `parallel_decode_tests`: 2, 4, 16, 64 threads, memory budgets, a caller
  error, cancellation, two damaged frames).
- MSVC (run after the timing, to keep the CPU free): Release build 0 warnings, CTest 45/45; ASan
  Debug `solid.archive` 1/1 (only the usual LNK4300 /INCREMENTAL note of ASan links).

## Limits

- One machine, one round of 3; no Windows-native timing yet (WSL only).
- Page cache warm; a cold-cache run would add disk read time to the single reader thread.
