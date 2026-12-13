# smallest-order-filter-r0: executable filter and file order for the smallest tier

2026-12-13. Status: **measured** (the decision rules below were written before any measurement). [Record](../experiments/20261213-smallest-order-filter-main-001/record.md):
- per-file BCJ on executables (image) is "worth a proposal" (bin-all −4.61%, dev-all −0.65%);
- BCJ on object files and both orders are "no".

Adoption is C level and waits for the user.

## Background

- The smallest tier is judged on archive bytes alone; time does not matter, and memory only has to fit the machine (user, 2026-12-13). The user ruled out studying bigger dictionaries ("we know it gives smaller archives") and chose two directions: executable filters and ordering files into frames.
- Earlier evidence on the dev data was negative:
  - whole-frame BCJ was +4.3% (DEV-033): it rewrote duplicate copies differently at different positions;
  - 7-Zip's BCJ2 on rustup was +4.7% (DEV-042);
  - 7-Zip's `-mqs` sort was −0.2% on rustup and +1.1% on cargo;
  - 7-Zip 26.06 with filters off was 1.8–4.6% smaller on all / rustup.

  7-Zip puts executables in a block of their own. This study tests what was not tried: a filter applied **per file, with the files kept in the one solid stream**.
- Data: [bin-local-dev-r1](../datasets/bin-local-dev-r1.md) (x86 code, built for this study) and the all tree of [dup-local-dev-r1](../datasets/dup-local-dev-r1.md) (545 MB, mixed source and toolchains).

## Questions

1. **Per-file x86 BCJ.** Each code file's bytes are run through liblzma's x86 BCJ filter, with positions counted from the start of that file, and the result stays in the same LZMA2 stream as everything else. Does the stream get smaller? Two scopes:
   - `image`: PE / ELF / Mach-O executables and shared libraries for x86-64 / i386;
   - `code`: image plus object files (COFF `.obj`, ELF relocatable, ar archives).
2. **Order.** Instead of the product's order (UTF-8 byte order of the archive path), files go into the stream by
   - `ext`: lower-case extension, then lower-case file name, then path, as 7-Zip's sort by type does;
   - `name`: lower-case file name, then path, which puts files of the same name from different versions next to each other.

## Method

- Research tool `seedarc_order_probe` (research/tools/order_probe.cpp), with the BCJ adapter in the research codec library (`core/codec/filter_probe.*`, behind the codec boundary of ADR-0003).
- It reads a tree, puts the files in the chosen order, and removes exact duplicate contents: the first in that order stays, as the product's dedup does with one group.
- It then applies BCJ to the files of the chosen scope and encodes **one stream with the smallest tier's encoder settings**: LZMA SDK 26.06, preset 9e, dictionary 256 MiB, as `compress_lzma2_sdk` does for that tier.
- The BCJ transform uses liblzma's own x86 filter: encode with [x86, LZMA2 preset 0], then decode with [LZMA2] alone. The inverse runs the other way. No new third-party code is added.
- **Every run is checked.** The stream is decoded with the product decoder and compared byte for byte, and every transformed file is inverted and compared with the original.
- **Metric:** encoded stream bytes, relative to `path` / `none` on the same tree. The trailer (index) is not included. A per-file BCJ flag or an extension rule adds at most a few bytes per file; an order changes only the offsets in the index. A product-path cross-check: `seedarc compress --tier smallest` on each tree, archive bytes against the stream bytes of `path` / `none`.
- Time and peak memory are recorded for information only (the smallest tier does not trade bytes for time).

## Decision rules (fixed before measuring)

For each candidate (BCJ image, BCJ code, order ext, order name), measured on bin-all (image + object pools, 451 MB) and dev-all (545 MB):

| Result on bin-all | Condition on dev-all | Verdict |
| --- | --- | --- |
| at least 1.0% smaller | not more than 0.1% larger | **worth a proposal** (adopting it is C level: a new mapping revision, and for order also a change to the frame-order rule of format v1) |
| 0.3–1.0% smaller | not more than 0.1% larger | **marginal**: reported, the user decides |
| less than 0.3% smaller, or dev-all more than 0.1% larger | | **no** |

- BCJ code is judged against BCJ image (whether objects add anything), and against none.
- An order is judged with BCJ none. If an order and a BCJ scope both pass, one combined run is added (exploratory, not part of the verdict).
- Any round-trip failure stops the study until it is fixed.

## Runs

| Tree | Order | BCJ |
| --- | --- | --- |
| bin-all | path | none, image, code |
| bin-all | ext, name | none |
| dev-all | path | none, image, code |
| dev-all | ext, name | none |

10 encodes in all, each a few minutes on this PC. Bytes do not depend on the machine (Windows MSVC and Linux GCC give identical bytes, HANDOFF §8), so the local runs are final for bytes.

## Limits known in advance

- bin-local-dev-r1 has few groups (29 image, 12 object).
- Only x86 is covered. AArch64 / RISC-V / ARM code was seen in the source folders but is not in the set.
- One stream with no frame limit. The smallest tier's frame-whole is the same up to 1 GiB, and both trees are below that.
