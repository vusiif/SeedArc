# 20261213-adr0019-gate-main-001: ADR-0019 pre-adoption measurement

- **Purpose:** the "measurement before adoption" of [ADR-0019](../../../docs/decisions/0019-mapping-revision-5-x86-bcj.md). The user accepted decisions 1–6 as recommended on 2026-12-13 ("Accept all six"). Before any product code, the accepted rule is measured on each tier's own frame layout, and the five tiers are measured for the tier decision (decision 5).
- **Decision rules (written in ADR-0019 before this run):**
  - bin-all at least 1.0% smaller and dev-all not more than 0.1% larger (smallest tier);
  - the accepted rule within 0.1% of the first study's whole-file filtering ([smallest-order-filter](../20261213-smallest-order-filter-main-001/record.md)).

  The other tiers are information for the user's per-tier decision.
- **Agent:** main agent / Claude.

## Setup

- **Code:** base `e5d5f43`, with the uncommitted changes of the first study, plus:
  - `research/tools/filter_probe.cpp` (`seedarc_filter_probe`);
  - in-place wrappers over liblzma 5.8.4's `lzma_bcj_x86_encode` / `lzma_bcj_x86_decode`, in `core/codec/filter_probe.*` (research codec library only);
  - the CMake entry for the tool;
  - the driver [run.py](run.py).

  The product library is unchanged.
- **Environment:** as in the first study: Windows 10, Ryzen 7 7840H, MSVC Release `build/msvc-sdk`, liblzma 5.8.4, LZMA SDK 26.06.
- **Data:** bin-all ([bin-local-dev-r1](../../datasets/bin-local-dev-r1.md), 451.1 MB) and dev-all (all of [dup-local-dev-r1](../../datasets/dup-local-dev-r1.md), 544.7 MB). Local copies.
- **What the tool does:**
  1. **Layout.** It lays out each tier's recipe exactly as `core/solid/layout.cpp` does for one group: path order; dedup aliases count toward the frame budget; split files; one zero byte for an all-empty frame.
  2. **Encoding.** It encodes every frame with the product's frame encoders (`compress_lzma2_sdk` / `compress_solid_codec` with the recipe's fields).
  3. **The rule.** It applies the accepted rule:
     - files larger than 4 096 B and not split, whose first 4 096 B classify as x86 PE / ELF executable or shared object / Mach-O x86-64;
     - the first 4 096 B are kept unchanged, and [4096, size) is filtered with start offset 4096.
  4. **Checks.** Every frame is decoded with the product decoder and compared; every filtered file is inverted with `lzma_bcj_x86_decode` and compared with the original.
- **Product cross-check:** `seedarc compress --tier T` and `describe` on every tree and tier, archives deleted after `describe`.
- **Command:** `python -I -B run.py <seedarc_filter_probe> <seedarc> <bin-all> <dev-all>`. Three jobs at a time; the probe used 1 / 2 / 4 / 4 / 4 encoder threads for the five tiers, which does not change bytes. Raw results: [raw.jsonl](raw.jsonl).

## Checks

- All 30 jobs exited 0; all 20 probe runs passed the frame and per-file checks.
- **Unfiltered frame bytes equal the product's, on all 10 (tree, tier) pairs.** The product's archive bytes minus its trailer minus the probe's frame bytes is 120 B every time, which is the header and generation record. The frame counts match as well (1 / 2 / 15 / 15 / 15 on bin-all, 1 / 3 / 18 / 18 / 18 on dev-all).
- The smallest tier's unfiltered frame bytes equal the first study's stream bytes exactly (80 431 795 and 63 826 141).

## Results

"Filtered archive" is the product's archive bytes minus the unfiltered frame bytes plus the filtered frame bytes. The index is the same except the frame table's offsets and stored sizes, so the compressed trailer can differ by a few bytes; that was not measured.

| Tree | Tier | Archive (product) | Filtered archive | rel |
| --- | --- | ---: | ---: | ---: |
| bin-all | smallest | 80 452 384 | 76 776 403 | **0.9543** |
| bin-all | smaller | 80 847 200 | 77 118 194 | 0.9539 |
| bin-all | medium | 87 857 698 | 83 604 104 | 0.9516 |
| bin-all | faster | 106 496 488 | 101 942 558 | 0.9572 |
| bin-all | fastest | 135 117 478 | 128 618 185 | 0.9519 |
| dev-all | smallest | 64 118 521 | 63 715 569 | **0.9937** |
| dev-all | smaller | 65 269 639 | 64 849 856 | 0.9936 |
| dev-all | medium | 73 607 836 | 73 129 116 | 0.9935 |
| dev-all | faster | 89 497 667 | 88 943 157 | 0.9938 |
| dev-all | fastest | 106 569 950 | 105 957 706 | 0.9943 |

- Files filtered: bin-all 193 files (265.9 MB after the 4 KiB heads); dev-all 11 files (34.6 MB). No file was split on these trees, because the largest file is below every frame limit; decision 2 was not exercised.
- **Time of the filter itself** (forward, one thread, in the probe): 0.22–0.37 s on bin-all and 0.03–0.05 s on dev-all, about 1 GB/s or more.

  Product pack times in the same batch (three jobs in parallel, local, not formal):

  | Tree | smallest | smaller | medium | faster | fastest |
  | --- | ---: | ---: | ---: | ---: | ---: |
  | bin-all | 190 s | 128 s | 30 s | 11.3 s | 0.9 s |
  | dev-all | 168 s | 112 s | 30 s | 15.8 s | 3.3 s |

  So the filter is under 0.3% of the time for smallest to medium. On fastest it is noticeable: 0.23 s against 0.9 s on bin-all, if done on one thread; the product would filter per frame on its worker threads.

## Verdict (pre-registered)

| Condition | Result | |
| --- | --- | --- |
| smallest, bin-all ≥ 1.0% smaller | −4.57% (frame bytes; −4.57% archive) | pass |
| smallest, dev-all not > +0.1% | −0.63% | pass |
| rule within 0.1% of whole-file filtering | bin-all +0.041%, dev-all +0.017% (76 755 814 against 76 724 633; 63 423 189 against 63 412 563) | pass |

**The gate passes.** Under ADR-0019 decision 5, smallest adopts the filter. The other four tiers get the same relative gain (bin-all −4.3% to −4.8%, dev-all −0.57% to −0.65%); whether they adopt it is the user's decision.

## Limits

- Dev data that has now been used twice. The independent evaluation is the fresh holdout after the tiers are final.
- No split file was exercised. Decision 2 (split files are not filtered) still has to be covered by tests in the implementation.
- The trailer of a filtered archive was not measured; the difference is a few bytes at most.
- Times are local, three jobs in parallel; not a formal timing (formal timing belongs on India).
