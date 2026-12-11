# 20261211-parallel-check-main-001 — DES-003 P3: the check before publication in parallel

- **Question**: with the check before publication (every staged file reopened and re-read) spread
  over the writing threads, and the duplicate check removed, how fast is a full extract now?
- **Code**: main at `1c0d0c3` (P2) plus the uncommitted P3 change in `core/solid/extract.cpp`:
  - `Staging::check(jobs)`: directories first, on the calling thread in pre-order; then the files on
    `jobs` threads (runs of 64 consecutive files in pre-order, one lane each). The error kept is the
    earliest directory's, else the earliest file's.
  - Extraction checked the staged tree twice: once at the end of `stage()` and again in `publish()`.
    Only the check in `publish()`, right before the rename, remains; consolidate calls `check()`
    itself after `stage()`.
  - `publish` uses `ExtractOptions::write_jobs` threads.
  - New test fault `WriteFaults::corrupt_verify` (both platforms): `verify_owned_file` reports every
    file as changed. The test extracts with 1 × 1 and 4 × 8 threads and expects the same error.
- **Data, machine, method**: as in `20261211-parallel-extract-main-001`, with the same scripts
  (`win_time.py`, `wsl_time.sh` there) writing `results/p3-win.jsonl` (36 lines) and
  `results/p3-wsl.jsonl` (60 lines).

## Results (median of 3, seconds; P2 values from the previous run in brackets)

Windows, cargo:

| Decode × write | fastest | medium |
| --- | ---: | ---: |
| 1 × 1 | 22.38 (20.44) | 22.80 (18.67) |
| 1 × 4 | 6.94 (8.17) | 7.06 (7.89) |
| 1 × 8 | 5.10 (7.58) | 5.08 (6.39) |
| 4 × 8 | 4.85 (7.24) | 5.09 (6.39) |
| 8 × 8 | 4.72 (7.21) | 5.06 (6.54) |
| 8 × 16 | 4.33 (6.77) | 5.00 (6.03) |

Linux (WSL):

| Tree, tier | 1 × 1 | 1 × 4 | 4 × 4 | 8 × 8 |
| --- | ---: | ---: | ---: | ---: |
| cargo fastest | 2.92 (2.85) | 1.73 (2.11) | 1.77 (2.11) | 1.62 (2.05) |
| cargo medium | 3.10 (3.19) | 2.20 (2.53) | 1.76 (2.10) | 1.64 (1.95) |
| rustup fastest | 0.95 (1.04) | 0.63 (0.70) | 0.39 (0.50) | 0.38 (0.49) |
| rustup medium | 2.50 (2.35) | 2.03 (2.02) | 0.78 (0.89) | 0.59 (0.68) |

## Reading

- With threads, Windows cargo extraction drops from 6.8–7.6 s (P2) to 4.3–5.1 s. Against the
  original 20.4 s, that is about 4×. For comparison, 7-Zip took 10.8 s on this machine in
  `20261211-windows-flush-main-001` (a different run).
- WSL gains a further 15–25 %.
- Single-threaded (1 × 1) times did not measurably change, although one full check is gone. The
  Windows rounds spread from 19.3 to 24.8 s (antivirus scanning, both runs), and the ranges of P2
  and P3 overlap. On WSL the difference is within ±7 %. The removed check was apparently cheap
  next to writing: the files were still cached, and on Windows the scanner had probably already
  seen them. This is a guess, not measured.

## End to end through the CLI (P4, 2026-12-12)

- `seedarc extract` on the cargo fastest archive, timed from Python (`subprocess.run`), as the
  7-Zip numbers of the flush study were: `--jobs 8` 5.09 s and 5.28 s, default (1 thread)
  22.86 s. These agree with the bench tool's own times above.
- Timed from Git Bash (`date` around the command), the same runs took 8.6–9.9 s with threads, but
  only about 0.7 s more than the bench with one thread. From Python the process exits as soon as
  it prints its line (4.98 s). The extra time is in how Git Bash runs and waits for Windows
  programs, not in SeedArc. Windows timings should be taken from Python or from inside the
  program, not with Git Bash `date`.
- `seedarc verify`: 0.45 s default, 0.22 s with `--jobs auto` (one run each, Git Bash timing).

## Checks run

- WSL: GCC Release 0 warnings, CTest 46/46; ASan `solid.*` 2/2; Clang TSan `solid.archive` 1/1, 0
  reports.
- MSVC: Release 0 warnings (changed files recompiled), CTest 45/45; ASan Debug `solid.archive` 1/1.
- CLion diagnostics: not run (the IDE was not connected this session).

## Limits

- One machine, 3 rounds, warm caches, antivirus on Windows. Defaults are not chosen here (P5).
