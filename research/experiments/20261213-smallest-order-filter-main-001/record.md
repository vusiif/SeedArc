# 20261213-smallest-order-filter-main-001: per-file x86 BCJ and file order for the smallest tier

- **Plan and decision rules:** [smallest-order-filter-r0](../../ideas/smallest-order-filter-r0.md), written before any measurement.
- **User request (2026-12-13):** "过滤器和排序进帧才是值得测试的", then "先补二进制数据集", then "Start measuring".
- **Agent:** main agent / Claude.

## Setup

- **Code:** base `e5d5f43`, with uncommitted changes:
  - the research tool `research/tools/order_probe.cpp` (`seedarc_order_probe`);
  - the BCJ adapter `core/codec/filter_probe.{hpp,cpp}`, built only into the research codec library `seedarc_codec_dictionary`, not into libseedarc;
  - the two CMake entries for them;
  - the driver [run.py](run.py).
- **Environment:** Windows 10 Pro for Workstations 19045, AMD Ryzen 7 7840H (16 threads), 31.3 GiB of RAM. MSVC Release, generator Visual Studio 18 2026, build `build/msvc-sdk`. liblzma 5.8.4 (vcpkg), LZMA SDK 26.06 (third_party). The full Release build gives 0 warnings.
- **Data:**
  - **bin-all** = [bin-local-dev-r1](../../datasets/bin-local-dev-r1.md), image and object pools together: 752 files, 451.1 MB; 645 distinct contents, 440.6 MB after dedup.
  - **dev-all** = the all tree of [dup-local-dev-r1](../../datasets/dup-local-dev-r1.md): 16 258 files, 544.7 MB; 13 040 distinct contents, 491.4 MB after dedup.

  Both are local copies with their real modification times. Times do not enter the stream bytes.
- **Encoder:** every run is one stream through `compress_lzma2_sdk(9, extreme, 256 MiB)`, the smallest tier's frame encoder. Every run decodes with the product decoder and compares byte for byte, and inverts every filtered file and compares it with the original. All 10 valid runs passed.
- **Command:** `python -I -B run.py <seedarc_order_probe> <seedarc> <bin-all> <dev-all> [bin-all]`. Three runs at a time; stderr went to the ignored `research/local/<run-id>/`. Raw results: [raw.jsonl](raw.jsonl).

## Deviation: the first bin-all attempt

All five bin-all runs of the first pass exited 1 within 0.3 s with "cannot read". One file in the image pool has a path longer than 260 characters, and `std::ifstream` cannot open it without the long-path prefix. The product can (its cross-check run on the same tree succeeded).

The tool now opens files through `\\?\` plus the absolute path on Windows. After that it read the whole subtree, and the check passed. The five bin-all runs were then repeated (`run.py ... bin-all`).

The failed lines stay in raw.jsonl. The dev-all runs of the first pass stand: the change touches only how files are opened, and every dev-all file was read.

## Product cross-check

`seedarc compress --tier smallest` on bin-all gave 80 452 384 B. That is the tool's path / none stream (80 431 795 B) plus the trailer (20 469 B) plus 120 B of header and generation record, exactly. The product's raw bytes (440 641 705) equal the tool's stream bytes. npm was checked the same way during the smoke test (1 632 819 + 21 166 + 120 = 1 654 105).

So the tool's stream bytes are the archive's frame bytes, and the archive differs only by the trailer.

## Results

Stream bytes; "rel" is relative to path / none on the same tree.

| Tree | Order | BCJ | Filtered files / bytes | Stream bytes | rel |
| --- | --- | --- | ---: | ---: | ---: |
| bin-all | path | none | 0 | 80 431 795 | 1 |
| bin-all | path | **image** | 193 / 266.6 MB | **76 724 633** | **0.9539** |
| bin-all | path | code | 645 / 440.6 MB | 77 777 134 | 0.9670 |
| bin-all | ext | none | 0 | 81 193 139 | 1.0095 |
| bin-all | name | none | 0 | 80 801 345 | 1.0046 |
| dev-all | path | none | 0 | 63 826 141 | 1 |
| dev-all | path | **image** | 11 / 34.6 MB | **63 412 563** | **0.9935** |
| dev-all | path | code | 109 / 140.5 MB | 63 644 325 | 0.9972 |
| dev-all | ext | none | 0 | 64 017 823 | 1.0030 |
| dev-all | name | none | 0 | 64 629 556 | 1.0126 |

Encoding took 165–191 s per run, three runs in parallel. The times are for information only.

## Verdicts (by the pre-registered rules)

| Candidate | bin-all | dev-all | Verdict |
| --- | --- | --- | --- |
| BCJ image | −4.61% | −0.65% | **worth a proposal** |
| BCJ code | −3.30% (and +1.37% against image) | −0.28% (and +0.37% against image) | **no**: filtering object files undoes part of the gain; image alone is better on both trees |
| order ext | +0.95% | +0.30% | **no** |
| order name | +0.46% | +1.26% | **no** |

No order passed, so the combined run (order plus BCJ) was not made.

## 7-Zip for scale (exploratory, outside the rules)

On bin-all, 7za 26.03 x64 (`a -t7z -mx9`, run in the tree):

| Configuration | Archive bytes | Against SeedArc smallest (80 452 384) |
| --- | ---: | ---: |
| 7-Zip, default filters (BCJ2 on executables, LZMA2:28 = 256 MiB) | 75 823 885 | 0.9425 |
| 7-Zip, `-mf=off` | 81 154 572 | 1.0087 |
| SeedArc smallest + per-file BCJ image (stream + current trailer, estimate) | about 76 745 000 | 0.9539 |

- On this x86 data 7-Zip's filters help a lot (−6.6%). On the old dev data they hurt (DEV-042, the India 7-Zip round), because there the executables were a small share and 7-Zip moves them into a block of their own.
- Without filters, SeedArc smallest is already 0.9% smaller than 7-Zip. Per-file BCJ closes most of the filter gap; about 1.2% to 7-Zip with BCJ2 remains. BCJ2 splits call and jump targets into separate streams, and is stronger than plain x86 BCJ.
- 7-Zip's timing is from a single local run and is not comparable.

## Conclusions and limits

- **Per-file x86 BCJ on executables and shared libraries, with the files kept in the one solid stream, shrinks the smallest tier clearly on binary-heavy data (−4.6%), and slightly on the mixed dev tree (−0.65%).**
  - The earlier negative results (DEV-033 +4.3%, 7-Zip BCJ2 on rustup) came from filtering the whole frame or from moving executables into their own block. Neither happens here.
  - This is our own measurement on dev data that has been seen during this study. A holdout evaluation has not been made.
- **Filtering object files (COFF / ELF relocatable / ar) does not pay.** Their call targets are mostly unresolved relocations, and the filter only disturbs them.
- **Reordering does not pay on either tree.** The product's path order keeps related files (same package, same version) together, and that helps LZMA more than grouping by type or name.
- **Adoption is C level and not done.** It would need a new seed mapping revision (ADR-0017: filters are new mapping revisions in format v1), with:
  - a decoder that inverts the filter per file;
  - a deterministic rule for which files are filtered. The decoder cannot see content before decoding, so the rule must come from the index: by name or extension, or a per-file flag. Those differ in index bytes and in coverage (an extension rule misses suffix-less ELF files).
  - the frame-limit case, where a filtered file is split over frames.

  Design and decision are the user's.
- **Limits:**
  - few groups in bin-local-dev-r1 (29 image, 12 object);
  - x86 only; the BCJ is liblzma's (not a vendored filter);
  - the trailer of a filtered archive was not measured; a flag or rule adds a few bytes at most;
  - only the smallest tier's encoder was tested, not the other tiers;
  - BCJ2-style stream splitting was not tried.
