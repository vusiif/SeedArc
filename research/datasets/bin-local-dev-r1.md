# bin-local-dev-r1

2026-12-13. **A local dev set of x86 machine code. It may be used for tuning and is not a holdout.** Built and checked by [bin_local_dev_r1.py](../scripts/bin_local_dev_r1.py); machine-readable information is in [metadata.json](bin-local-dev-r1/metadata.json), and the two manifests are [image.tsv](bin-local-dev-r1/image.tsv) and [object.tsv](bin-local-dev-r1/object.tsv).

**Why it was built.** The smallest tier is to be studied with executable filters (BCJ) and frame ordering ([STATUS](../../STATUS.md), 2026-12-13). [dup-local-dev-r1](dup-local-dev-r1.md) has only about 35 MB of x86-64 PE files (in rustup), too little to judge a filter. The user said: "先补二进制数据集".

## Sources

Music, Desktop and Downloads on this PC, which the user allowed as local test data (2026-12-04). The E: drive is not used. The exact locations and excluded folders are in the git-ignored `research/local/bin-local-dev-r1/sources.json`; the repository records only its SHA256. The excludes are holdout-r2's (without its E: entries and without one folder that no longer exists) plus the SeedArc GUI checkout. Company data (`Desktop/tt`, anything with NearLink in its path) and SeedArc's own checkout are among them.

## Rules (fixed before any compression measurement)

The full text is the script's docstring, also copied into metadata.json. In short:

- Regular files only, 4 KiB – 64 MiB. The class is decided from the first 64 KiB, and only for files whose suffix can hold code (or that have no suffix):
  - **image**: PE for x86-64 / i386, ELF executables and shared objects for x86-64 / i386, thin Mach-O for x86-64;
  - **object**: COFF `.obj` (also bigobj), ELF relocatable objects, ar archives named `.lib` / `.a` / `.rlib`;
  - other architectures are only counted.
- **Packed files are excluded.** A file whose zlib level-1 output is more than 0.90 of its size is not taken (installers, self-extracting archives, UPX).
- **Group-level separation from the holdouts.** Groups are `<label>/<root>/<child>`, as in holdout-r2. Every group that gave any file to holdout-r1 or holdout-r2 is skipped whole (413 of 2 195 groups). Content whose SHA256 appears in any manifest under `research/datasets` is also dropped (this time: 0 files).
- **Order.** Groups are taken in `sha256("bin-local-dev-r1:<pool>:<group>")` order. A group gives at most 32 MiB to a pool, its files in `sha256("bin-local-dev-r1:file:<path>")` order. Each pool is capped at 256 MiB.
- **Paths.** Every path passes `seedarc_path_check` and a casefold collision filter (0 dropped), and the whole set passes the production manifest check.

## Composition

| Pool | Files | Bytes | Groups | Distinct contents | Duplicate bytes | By class |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| image | 202 | 268 430 953 | 29 | 193 | 1 782 784 | pe-x64 177.2 MB, pe-x86 71.4 MB, elf-x64 17.5 MB, elf-x86 2.3 MB |
| object | 550 | 182 681 007 | 12 | 452 | 8 687 471 | ar 103.8 MB, coff-x64 57.0 MB, elfrel-x64 21.9 MB |
| total | 752 | 451 111 960 | | | | |

- The image pool comes mainly from the Android SDK's Windows tools, a portable image editor, installed programs and small online installers, extracted tools, and EDA course tools.
- The object pool comes mainly from other projects' build output (C++ and Rust), the Android SDK, and EDA and course projects. Not enough groups qualified to fill 256 MiB.
- The image pool's zlib-1 ratios all fall between 0.1 and 0.72: nothing borderline-packed got in. Small online installers (zlib-1 about 0.5–0.6) are ordinary code.
- **Other architectures seen but not taken:** AArch64 ELF 64.0 MB, RISC-V ELF 67.2 MB, 32-bit ARM ELF 50.0 MB, ARM64 PE 0.76 MB. If an ARM64 filter (liblzma has one) is to be measured later, these are enough for a separate set.

## Limits

- **Local evaluation only.** Contents are not uploaded or redistributed; the repository holds only ids, sizes, SHA256, group aliases and class details. Third-party program files are not ours to publish.
- **Few groups:** 29 in image and 12 in object, so a single program has a large effect on the results. The largest group gives 32 MiB.
- It shares its source folders with holdout-r1 and holdout-r2. Groups are disjoint, but the holdouts' binary pools draw on the same PC (the same software vendors, the same kinds of installers). The project plans to build a fresh holdout once the tiers are final, so this does not touch an evaluation that is still pending.
- 32-bit and 64-bit x86 are mixed (pe-x86 is 27% of image). x86 BCJ handles both.
