# KindProbe `seedarc` Provenance and Licensing (`PROVENANCE.md`)

This document records the licensing, dependency posture, rule/signature provenance, third-party attributions, and test-vector sample provenance policy for the `seedarc` branch deliverables (`seedarc/rules.json`, `seedarc/CHECKS.md`, `seedarc/PAYLOAD.md`, and `seedarc/vectors.jsonl`).

---

## 1. Project License

- **KindProbe License:** `GPL-3.0-or-later` (see `Cargo.toml` and `LICENSE` — GNU General Public License, Version 3, 29 June 2007, or any later version).
- **Derivative Export Artifacts (`seedarc/rules.json`, `seedarc/CHECKS.md`, `seedarc/PAYLOAD.md`, `seedarc/vectors.jsonl`):** Generated from and distributed as part of KindProbe under `GPL-3.0-or-later`, subject to the third-party attribution notices preserved in §4 below.

---

## 2. Crate Dependencies (`Cargo.toml` / `Cargo.lock`)

Following `seedarc/BRIEF.md` §2.4 and §3.2, non-essential runtime dependencies (`zip`, `quick-xml`, `cfb`, `flate2`) were removed. At commit `a11af89`, `KindProbe` has **zero** external signature-crate dependencies and only **two** direct Rust crate dependencies:

| Crate | Version | License | Purpose |
|---|---|---|---|
| `serde` | `1.0.229` | `MIT OR Apache-2.0` | Data model serialization/deserialization |
| `serde_json` | `1.0.154` | `MIT OR Apache-2.0` | CLI JSON / JSONL report output |

Transitive crates in `Cargo.lock`: `itoa` (`1.0.18`), `memchr` (`2.8.3`), `proc-macro2` (`1.0.107`), `quote` (`1.0.47`), `serde_core` (`1.0.229`), `serde_derive` (`1.0.229`), `syn` (`3.0.9`), `unicode-ident` (`1.0.27`), `zmij` (`1.0.23`) — all permissive (`MIT` / `Apache-2.0` / `Unicode-3.0`), compatible with `GPL-3.0-or-later`.  
Canonicalization (`RFC 8785` JCS in `src/export/jcs.rs`) and `ruleset_id` hashing (`SHA-256` in `src/export/sha256.rs`) are implemented in pure safe Rust with zero additional crate dependencies.

---

## 3. Provenance of Retained Rules and Data for `seedarc/rules.json`

All format identification rules retained on the `seedarc` branch total **563 unique `format_id`s** (`624` exported rules) across three non-overlapping layers (see `research/signature_sources.md` for the full source matrix):

1. **Hand-Written Structural & Signature Detectors (`src/detectors/`, `71` unique `format_id`s):**
   - Authored in safe Rust directly from public open standards and vendor format specifications (ISO/IEC 15948 PNG, ISO/IEC 10918-1 JPEG, GIF87a/89a, ISO 32000-1 PDF, PKWARE `APPNOTE.TXT` ZIP/ZIP64, Microsoft `[MS-CFB]`, Microsoft PE/COFF, TIS ELF, Apple Mach-O, WebAssembly Core, JVM Class, ISO/IEC 14496-12 ISO-BMFF, RIFF/WAVE/WebP/AVI, EBML/Matroska/WebM, ISO/IEC 11172-3 MP3/ID3v2, POSIX `ustar` tar, RFC 1952 gzip, bzip2/xz/zstd/7z/RAR, OpenType/TrueType/WOFF/WOFF2, SQLite3/GeoPackage/Parquet/Avro/PCAP/PCAPNG, ISO 9660/QCOW2/VHD/VHDX/VMDK/DMG, Mobipocket/PalmDOC, RFC 3629 UTF-8/UTF-16 `text`, and 19 specialized binary formats in `modern_binary.rs`).
   - In `seedarc` S1 (`50a0bcb`, `e03d94e`) and `seedarc-r2`, format-specific container/text subtypes (including text `# Disk DescriptorFile` VMDK descriptors) were collapsed into canonical targets (`zip`, `cfb`, `gzip`, `text`) per `seedarc/BRIEF.md` §3.2.

2. **Hand-Authored Declarative Rules (`src/detectors/rules/registry.rs`, `18` rules / `13` unique `format_id`s):**
   - Covers `deb`, `rpm`, `crx`, `flac`, `ogg`, `psd`, `tiff`, `ico`, `cur`, `aac`, `aiff`, `mid`, `chm`.
   - Authored from public format specifications (Debian `deb(5)`, RPM, CRX2/3, Xiph FLAC/Ogg, Adobe PSD/TIFF 6.0, Windows ICO/CUR, MPEG-2/4 ADTS, IFF/AIFF, SMF MIDI, Microsoft ITSF CHM), with maskable validators converted to declarative `MagicPattern::with_mask` (`crx`, `flac`, `ogg`) and integer structural validators retained (`tiff`, `ico`, `cur`). Seven rules (`deb`, `crx`, `flac`, `ogg`, `tiff` x2, `ico`) also match magic patterns present in Apache Tika's `tika-mimetypes.xml` (see §4).

3. **Modular Declarative Rule Tables (`src/detectors/rules/generated/*.rs`, `496` rules / `479` unique `format_id`s across `57` modules):**
   - Indexed with `registry.rs` in `src/detectors/rules/static_index.rs` (`514` rules / `492` unique `format_id`s).
   - **Bootstrapped / Tika-derived subset:** Initial declarative rule partitions (`media.rs`, `images.rs`, `documents.rs`, `archives.rs`) were bootstrapped in `867f8de` via `tools/codegen.py` from `tools/data/tika-mimetypes.xml` (`Apache-2.0`), then curated in `codegen.py`'s `SELECTED_FORMATS` (`41` retained formats with matching `<mime-type>` + `<magic>` definitions in `tika-mimetypes.xml` after text-format consolidation). Across all `57` `generated/*.rs` modules, **64 unique `format_id`s** share magic byte sequences or container prefixes with `tools/data/tika-mimetypes.xml`.
   - **Directly-authored vertical-domain modules:** Additional binary domain modules (`00c7283`..`d48e749`) were authored directly in Rust from public format specifications and open community documentation.
   - **S1 & `seedarc-r2` pruning:** Pure-text, XML, JSON, YAML, INI, PEM, playlist, subtitle, compiler-IR, and ASCII exchange rules (`15` formats in `3b15c86` plus `240` formats and ASCII CAD `stl` `"solid "` in `seedarc-r2`) were collapsed into `text`, and exact duplicate/shadowed rules (`canon_cr3`, `geopackage`, `mobipocket`, `pcapng`, `pkf`, `sigmf` in `3b15c86`; `msx_rom_cas`, `qnx_ifs`, `unreal_uasset` in `seedarc-r2`) were removed.

4. **Non-Imported External Databases:**
   - **PRONOM (`V125`, `container-signature-20260119.xml`, `OGL-v2.0`):** `reference_only` during P0-R baseline verification; no PRONOM XML tables are embedded in KindProbe or `seedarc/rules.json`.
   - **freedesktop `shared-mime-info` (`2.4`, `GPL-2.0-or-later`):** Not imported (`0` rules).
   - **`file`/`libmagic` (`BSD-2-Clause`), `Siegfried` (`Apache-2.0`), `infer` (`MIT`), `file-format` (`MIT OR Apache-2.0`):** Benchmark comparison baselines only; no rules or code copied.

---

## 4. Attribution for Apache-2.0 Tika-Derived Signatures

`seedarc/rules.json` includes magic-byte signatures originally bootstrapped from or matching **Apache Tika** (`tools/data/tika-mimetypes.xml`, SHA-256 `d2db9e72c5a8f57358e37c560b7a16d1cc6940bc1377cf4712e86dc099630204`), which is licensed under the **Apache License, Version 2.0** (compatible with `GPL-3.0-or-later`).

### Preserved Upstream Notice (`tools/data/tika-mimetypes.xml`, lines 2–22)

```text
Licensed to the Apache Software Foundation (ASF) under one or more
contributor license agreements.  See the NOTICE file distributed with
this work for additional information regarding copyright ownership.
The ASF licenses this file to You under the Apache License, Version 2.0
(the "License"); you may not use this file except in compliance with
the License.  You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.

Upstream description:
"The mime type data within this file is based on information from various
sources like Apache Nutch, Apache HTTP Server, the file(1) command, etc."
```

### Tika-Matched Formats in Retained Declarative Rules

- **From `tools/codegen.py` `SELECTED_FORMATS` with `<magic>` in `tika-mimetypes.xml` (`41` formats):**  
  `ac3`, `amr`, `arj`, `au`, `bpg`, `cab`, `caf`, `cpio`, `dicom`, `djvu`, `drc`, `dwf`, `dwg`, `exr`, `fits`, `flv`, `grib`, `hdf4`, `icns`, `jp2`, `lz`, `mat5`, `mdi`, `mng`, `mod`, `netcdf`, `nitf`, `pbm`, `pfb`, `pgm`, `ppm`, `shp`, `sid`, `sit`, `snappy`, `torrent`, `wri`, `xar`, `xcf`, `z`, `zoo`.
- **Additional exact magic-byte overlaps in `src/detectors/rules/generated/*.rs` (`23` formats outside the `41` above; `64` total union):**  
  - Format-specific magic matches (`17`): `ar`, `bplist`, `cbor`, `cdx`, `cgm`, `der`, `dpx`, `dvi`, `eac3`, `emf`, `eps_bin`, `internet_archive_arc`, `lotus_123_wk4`, `lz4`, `rm`, `swf`, `wpg`.
  - Prefix/container-only overlaps (`6`): `dls`, `gig`, `sf2`, `veg` (share generic `RIFF` container prefix), `fnt` (shares `\x00\x00` prefix), `it` (`audio/x-mod` grouping).
- **Exact magic-byte overlaps in `src/detectors/rules/registry.rs` (`6` formats):**  
  `crx`, `deb`, `flac`, `ico`, `ogg`, `tiff` (plus `aiff`, `chm`, `mid`, `psd`, `rpm` whose standard magic constants also appear in `tika-mimetypes.xml`).

Downstream consumers (including SeedArc) redistributing `seedarc/rules.json` must retain this Apache-2.0 attribution alongside KindProbe's `GPL-3.0-or-later` notice.

---

## 5. Sample Provenance Policy for `seedarc/vectors.jsonl`

Per `seedarc/BRIEF.md` §5.4, every sample in `seedarc/vectors.jsonl` MUST satisfy strict clean-room provenance:

1. **Allowed Sources Only:**
   - **Repository `fixtures/` (`100` files total at `a11af89`):**
     - `fixtures/` (`23` files): deterministically synthesized by `scripts/generate_fixtures.py` (minimal valid/truncated/adversarial PNG, PDF, ZIP, OOXML, CFB, DOC, and random bytes).
     - `fixtures/real/` (`37` files): `25` minimal format headers synthesized by `tools/generate_real_fixtures.py` (`9dce8c1`) plus `12` minimal synthetic headers (`14`–`860` bytes) added in `e96e2a2`.
     - `fixtures/codex_acceptance/` (`11` files), `fixtures/verifier/` (`26` files), `fixtures/verifier_round1/` (`3` files): minimal synthetic verification fixtures constructed in `0b55e49` for regression and adversarial boundary testing.
   - **Deterministic Synthetic Samples Generated by `seedarc-export`:**
     - Byte-level positive and near-miss negative vectors generated deterministically in code from `rules.json` patterns, masks, and `CHECKS.md` algorithms (including boundary sizes `0`, `1`, `3`, `H - 1`, `H`, `H + T`, `H + T + 1`, rule-`order` precedence ties, `binary_not_ascii` text vs. binary counterexamples, and synthetic ZIP/ZIP64, PE+overlay, and CFB/CAB probes).
2. **Prohibited Sources:**
   - Real user files, corpus downloads, or third-party copyrighted documents, media, fonts, or binaries MUST NOT be embedded (in full or in part) in `seedarc/vectors.jsonl` or `fixtures/`.
3. **Expectation Ground Truth:**
   - All `expect` objects in `seedarc/vectors.jsonl` are computed deterministically by the KindProbe Rust reference implementation and independently verified by the standalone `rules.json` + `CHECKS.md` evaluator test (§5.6).
