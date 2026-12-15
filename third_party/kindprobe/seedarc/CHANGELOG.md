# Changelog (`seedarc`)

All notable changes to the `seedarc` branch deliverables (`seedarc/rules.json`, `seedarc/CHECKS.md`, `seedarc/PAYLOAD.md`, `seedarc/PROVENANCE.md`, and `seedarc/vectors.jsonl`) are documented in this file.

---

## `seedarc-r2`

- **Tag:** `seedarc-r2` (annotated tag on `seedarc` branch)
- **Source Commit (`rules.json`):** `e7ed28b`
- **Previous Tag:** `seedarc-r1` (`e731f15`)
- **`schema`:** `"kindprobe-seedarc-rules/1"` (unchanged; §5 JSON structure and evaluation semantics unchanged)
- **`ruleset_id`:** `sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c`
- **Export Totals:** `563` formats (`128` `compressed`, `269` `none`, `3` `mixed`, `163` `unknown` including dynamic fallbacks), `624` rules, `20` closed checks (`binary_not_ascii` `version: 2`, `text_utf8` `version: 2`, remaining `18` checks `version: 1`), `1386` test vectors

### Summary of Changes vs. `seedarc-r1` (`e731f15`)

1. **Exact Reference / `rules.json` Evaluation Parity:**
   - Fixed `[0, 0, 0]` 4–7B inputs (`dar`, `h264`, `h265`) previously masked by `Mp4MatchCore::Truncated("mp4")`, non-zero-offset 1-byte `RuleMatchCore::Truncated` false positives (`engine.rs`), generic `RIFF` `ContainerOnly` leakage in `detect_seedarc_window_base` / `probe_overlay_format`, `Truncated` early returns blocking `text_utf8` fallback (e.g. 3-byte `"%PD"`, `"PK"`, `"GIF8"`), Phase 1 vs. Phase 2 ordering leaks (`'G'`, `'!'`, `tar` @ 257 before `ova`, `iso` @ 32768, unprefixed `moov`/`wide`/`free`), and dead `"true"` SFNT branch.
   - Restored `fixtures/truncated_pdf.pdf` and `fixtures/verifier/adv_truncated_pdf_3bytes.pdf` into `seedarc/vectors.jsonl` (zero skipped fixtures besides `verifier_manifest.json`).
   - Removed baked `env!("CARGO_MANIFEST_DIR")` host paths from `resolve_git_commit()` and `vectors.rs`.
2. **Check Algorithm Updates (`version: 1 -> 2`):**
   - `binary_not_ascii` (`version: 2`): replaced the hardcoded 9-format `(min_len, start)` lookup table with a single rule-driven formula (`scan_end = min(head.len(), max(16, match_end))`, requiring `>= 1` non-ASCII-text byte in `head[0 .. scan_end]`), and attached it to `25` additional short/offset ASCII binary rules (`abf`, `ape`, `blf`, `cram`, `dds`, `dicom`, `duckdb`, `gen`, `ips`, `kbx`, `lha`, `m2ts`, `mod`, `mrc`, `mwp`, `pak`, `pf` `SCCA`, `pkm`, `rfl`, `s3m`, `spd`, `tflite`, `ts`, `ubnt`, `yac`; `34` formats total). Also guarded `pe-mz` with `(head[3] & 0xFE) == 0x00` (MS-DOS `e_cblp < 512`) so plain ASCII `"MZ..."` text falls through to `text`.
   - `text_utf8` (`version: 2`): Path B (UTF-16 BOM) now trims a trailing incomplete high surrogate (`0xD800..=0xDBFF`) split at the 4,098-byte scan boundary (`even_len >= 4`) instead of rejecting valid UTF-16 text containing astral characters across byte `4098`.
3. **Unshadowed & Deduplicated Rules (`0` shadowed rules across all `624` rules):**
   - Raised `priority` to `55` (`> 50`) on `itb` (ahead of `dtb`) and `openvms_crash_dump` (ahead of `ubnt`).
   - Removed **3 exact duplicate format IDs**: `msx_rom_cas` (duplicate of `cas`), `qnx_ifs` (duplicate of `qnxifs`), `unreal_uasset` (duplicate of `uasset`).
4. **Text-Like Formats Merged into `text` (`payload = "none"`):**
   - Removed text sub-rules `vmdk-descriptor` (`# Disk DescriptorFile`) and `rule-stl-magic-2` (ASCII CAD `"solid "`; binary EBU Tech 3264 `stl` `"850"` is retained).
   - Merged **240 plain-text / XML / JSON / YAML / INI / PEM / playlist / subtitle / compiler-IR / ASCII-exchange format IDs** into `text`:
     - **XML (`53`):** `adobe_framemaker_fm`, `asx`, `audacity_aup_classic`, `autosar_arxml`, `b4s`, `cdl`, `citygml`, `ebics_request`, `facturx_invoice`, `fb2`, `fcpxml`, `fibex_xml`, `finvoice_xml`, `fpml_financial`, `gdal_vrt_xml`, `genbank_xml`, `geogebra_ggb_xml`, `gml`, `gnucash_xml`, `gpx_trk`, `ipc2581`, `iso20022_camt053`, `iso20022_pain001`, `keepassx_xml`, `landxml`, `loc`, `look`, `maple_worksheet_mw`, `mathcad_xmcd`, `mzml`, `mzxml`, `nexus`, `osm`, `ovf_envelope`, `parallels_pvs_config`, `qgs`, `reuters_data`, `scribus_document`, `sdf`, `smi`, `smil`, `tcx`, `ttml`, `ttx`, `ufo`, `urdf`, `usf`, `virtualbox_vbox_config`, `votable`, `wpl`, `xcos`, `xspf`, `zpl`.
     - **JSON / YAML / INI / Config / Manifest (`31`):** `adobe_xd_manifest`, `bitwarden_export`, `can_open_dcf`, `can_open_eds`, `cassandra_sstable_toc`, `cisco_running_config`, `clonecd_ccd`, `cloud_init_userdata`, `docker_image_manifest_v2`, `eds`, `electrum_wallet_v1`, `ethereum_keystore_v3`, `gnuradio_grc`, `godot_resource`, `godot_scene`, `jspf`, `juniper_set_config`, `llvm_mir_yaml`, `macos_panic_report`, `manifest`, `oci_image_manifest`, `openvpn_conf`, `otio`, `pizzly_fusion_json`, `radius_dictionary`, `source_vmt`, `systemd_nspawn_config`, `topojson`, `unity_scene`, `vagrant_box_json`, `wireguard_conf`.
     - **PEM / Armored / Text Security (`14`):** `age_identity`, `bip39_seed_backup`, `crl`, `csr`, `minisig`, `pem`, `pgp`, `pkcs15_profile`, `pkcs7_pem`, `ppk`, `spkac`, `sshkey`, `sshpub`, `tss2_key`.
     - **Playlists / Subtitles / Lyrics / CUE-TOC-GDI (`16`):** `aimppl`, `ass`, `cdrdao_toc`, `cdrwin_cue`, `cue`, `dreamcast_gdi`, `idx`, `lrc`, `m3u`, `pls`, `ram`, `sbv`, `sega_saturn_cue`, `srt`, `sub`, `vtt`.
     - **Compiler IR / Scripts / Markup / Text Fonts / Crash Text (`27`):** `afm`, `android_tombstone`, `apple_spin_dump`, `bdf`, `coq_proof_v`, `cranelift_clif`, `dotnet_cil_text`, `gap_groups_script`, `gimple_dump`, `jlink_hex`, `korg_ksc_script`, `linux_vmcore_elf_note`, `mathematica_notebook`, `mir_rust_dump`, `nvidia_ptx`, `pari_gp_script`, `pfa`, `postscript`, `rtf`, `sfd`, `soundfont_sfz`, `spirv_assembly`, `systemd_coredump`, `ti_txt`, `vpl`, `wat`, `xpm`.
     - **Plain-ASCII Domain Exchange (`99`):** `a2l`, `aem`, `afni_head`, `ale`, `antex`, `apr`, `aprs_packet`, `bloomberg_data`, `brainvision_vhdr`, `brainvision_vmrk`, `bsdl`, `bvh`, `cals`, `can_candbc_v2`, `candump_log`, `canmatrix_sym`, `cif`, `clk`, `clustal_alignment`, `cpg`, `cube`, `cwls_las`, `dbc`, `def_layout`, `e00`, `e00_cov`, `edif`, `edifact`, `edl`, `eeglab_set`, `embl_flat_file`, `envi`, `esri_ascii_grid`, `excellon_drl`, `fig`, `fints_message`, `fix_protocol`, `gamess`, `gaussian`, `gedcom`, `gerber_x2`, `gff3_annotation`, `gsd`, `gtf2_annotation`, `ics`, `idrisi_raster_doc`, `iges`, `jcamp`, `kismet_log`, `ldf`, `ldif`, `lef`, `liberty_timing`, `lin_protocol_cfg`, `mca`, `mgf`, `mhtml`, `mif`, `mol2`, `mt940_statement`, `newick_tree_file`, `nexus_phylogenetic`, `nmredata`, `odb_step`, `oem`, `off`, `ofx`, `orca`, `pdb`, `pcu`, `peak_can_trc`, `prj`, `qif`, `qso`, `rinex_nav`, `rinex_obs`, `sdp`, `shelx`, `sinex`, `snmp_mib_definition`, `spef`, `step`, `stockholm_alignment`, `surfer_grid_ascii`, `svf`, `swift_mt_msg`, `tab`, `tle`, `vcd`, `vcd_waveform`, `vcf`, `vcf_variant_text`, `vector_asc_log`, `visual_networks_traffic`, `vpj`, `vrml`, `wgl`, `wireshark_k12_text`, `wor`.

### Test Vector Expectation Changes vs. `seedarc-r1`

- **Removed vectors (`486`):** `fmt-<id>-pos` and `fmt-<id>-neg` for each of the `243` merged/deleted format IDs listed above.
- **Added vectors (`17`):** `chk-binary-not-ascii-{ape,blf,lha,pe-mz,pf-scca,rfl,ts-dna,ubnt}-text-counter`, `chk-text-utf8-utf16le-surrogate-split-4098`, `fixture-truncated_pdf-pdf`, `fixture-verifier-adv_truncated_pdf_3bytes-pdf`, `order-000000-dar-4b`, `order-000000-h264-5b`, `order-itb-before-dtb`, `order-offset128-1byte-d-remains-text`, `order-openvms-before-ubnt`, `order-riff-unknown-subtype-text`.
- **Changed `expect` on retained vectors (`4` out of `1369` common vectors; remaining `1365` identical bit-for-bit):**
  1. `fixture-real-sample-ps`: `{"format": "postscript", "payload": "none"}` -> `{"format": "text", "payload": "none"}` (`postscript` merged into `text`).
  2. `fixture-real-sample-rtf`: `{"format": "rtf", "payload": "none"}` -> `{"format": "text", "payload": "none"}` (`rtf` merged into `text`).
  3. `fmt-itb-pos`: `{"format": "dtb", "payload": "none"}` -> `{"format": "itb", "payload": "unknown"}` (`itb` priority raised above `dtb`).
  4. `fmt-openvms_crash_dump-pos`: `{"format": "ubnt", "payload": "unknown"}` -> `{"format": "openvms_crash_dump", "payload": "none"}` (`openvms_crash_dump` priority raised above `ubnt`).

---

## `seedarc-r1`

- **Tag:** `seedarc-r1` (`e731f15`)
- **Base Commit:** `b625883` (prior to `seedarc/CHANGELOG.md` and release-report commits)
- **Baseline:** `v0.2.1` (`9c2d858`)
- **`schema`:** `"kindprobe-seedarc-rules/1"`
- **`ruleset_id`:** `sha256:2616c7fb4a200d1faf1db1fc2da3576c38e0a7771a879ca88e37198901bfa65a`
- **Export Totals:** `806` formats (`128` `compressed`, `508` `none`, `3` `mixed`, `167` `unknown` including dynamic fallbacks), `872` rules, `20` closed checks (`version: 1`), `1855` test vectors

### Summary of Changes vs. `v0.2.1`

#### S1: Trimming & Format Consolidations (`dd76efb`, `50a0bcb`, `e03d94e`, `3b15c86`)

- **Extension & fast-path removal (`dd76efb`):** Removed `src/extension/` (extension diagnosis, recommended extensions, extension mapping tables) and fast-path probing.
- **22 ZIP subtypes collapsed into `zip` (`50a0bcb`):**
  - OOXML (6): `docx`, `docm`, `xlsx`, `xlsm`, `pptx`, `pptm`
  - ODF & EPUB (5): `odt`, `ods`, `odp`, `odg`, `epub`
  - ZIP packages (11): `apk`, `aab`, `ipa`, `jar`, `kmz`, `npz`, `whl`, `vsix`, `nupkg`, `xpi`, `msix`
- **3 CFB subtypes collapsed into `cfb` (`50a0bcb`):** `doc`, `xls`, `ppt`.
- **2 nested gzip subtypes collapsed into `gzip` (`50a0bcb`):** `tar.gz`, `svgz` (`src/detectors/archives/nested.rs` removed).
- **Text, source-code, UTF-16 BOM, and pure-text generated rules collapsed into `text` (`e03d94e`, `3b15c86`):**
  - Removed `src/detectors/text/` sub-detectors (`txt`, `json`, `xml`, `html`, `yaml`, `toml`, `csv`, `tsv`, `eml`, `source_code/*`, and UTF-16 BOM text subtypes), unifying into `text` (`payload = "none"`).
  - Pruned **15 unique pure-text generated format IDs** (`19` rules in `src/detectors/rules/generated/*.rs`, `3b15c86`) into `text`: `ableton_preset_adv`, `bib`, `gbr`, `har`, `ihex`, `kml`, `nmea`, `php`, `proto`, `renoise_song_xml`, `sigmf_meta`, `sp3`, `sql`, `srec`, `xbm`.
- **6 duplicate/shadowed generated rules deleted (`3b15c86`):** `canon_cr3`, `geopackage`, `mobipocket`, `pcapng`, `pkf`, `sigmf`.
- **Dependencies & CLI trimmed (`50a0bcb`, `e03d94e`):** Removed `zip`, `flate2`, `quick-xml`, and `cfb` crates (retaining only `serde` and `serde_json`); removed CLI i18n and human-readable text report output.

#### S2: Payload Classification & Container Facts (`d0b039a`, `b01a1c2`, `5a5ea2a`, `f270773`, `1067d68`)

- **Bounded input model & unified result (`d0b039a`):** Standardized on `head` (`H = 65536`), `tail` (`T = 65536`), `size`, and bounded extra reads; introduced `SeedArcResult` (`format`, `container`, `payload`, `limited`, `facts`).
- **Payload taxonomy (`f270773`, `seedarc/PAYLOAD.md`):** Assigned deterministic `payload` states (`compressed`, `none`, `mixed`, `unknown`) and rationales for all `806` retained formats.
- **Container fact & payload checks (`b01a1c2`, `5a5ea2a`, `1067d68`):**
  - `zip_central_directory`: parses EOCD / ZIP64 EOCD from `tail` or one dedicated `read_zip_directory` (capped at `1048576` bytes, `max_entries = 10000`); emits `entries`, `stored_entries`, `stored_bytes`, `compressed_entries`, `compressed_bytes`; determines ZIP `payload` strictly by byte totals (`unknown` when `limited`, `none` when `entries == 0` or `compressed_bytes == 0`, `compressed` when `stored_bytes == 0 && compressed_entries > 0`, otherwise `mixed`).
  - `pe_overlay`: computes `overlay_offset`, `overlay_size`, and `overlay_format` (via bounded `extra_read`); sets PE `payload` to `none` (`overlay_size == 0`), `mixed` (`overlay_size > 0`), or `unknown` (`limited`).
  - `cfb_cab_streams`: walks FAT/DIFAT and directory sectors strictly within `head` (512B/4096B sectors, `max_entries = 10000`) and probes up to 2 largest root-storage streams via `extra_read` for `MSCF`; emits `cab_streams`, `cab_bytes`, and `unprobed_candidates` (`cfb` `payload` remains `"unknown"`).

#### S3: Contract, Export & Refinements (`a11af89`, `548e58a`, `216999d`, `730455c`, `b625883`)

- **Canonical export & `ruleset_id` (`a11af89`, `b625883`):** Added `seedarc-export` with RFC 8785 JCS serialization and pure safe Rust SHA-256 `ruleset_id` computation.
- **Contract refinements (`seedarc/rules.json`):**
  - `schema`: `"kindprobe-seedarc-rules/1"`.
  - `budget.zip_directory_bytes`: `1048576` (dedicated ZIP central-directory read cap, separate from `extra_reads`).
  - `formats[].payload_from`: names the dynamic payload check (`"zip_central_directory"` for `zip`, `"pe_overlay"` for `pe`, `null` otherwise) while `formats[].payload` remains `"unknown"` as the static fallback when `limited == true` or the check is not executed.
- **Closed checks specification (`216999d`, `730455c`, `seedarc/CHECKS.md`):** Specified all `20` closed `version: 1` checks byte-for-byte (`17` recognition checks including `binary_not_ascii`, plus `3` container fact/payload checks).
- **Provenance & vectors (`548e58a`, `b625883`):** Documented `GPL-3.0-or-later` licensing, crate audit, Apache-2.0 Tika attribution, and clean-room sample provenance in `seedarc/PROVENANCE.md`; exported `1855` test vectors in `seedarc/vectors.jsonl` verified by standalone evaluator parity tests.

### Test Vector Expectation Changes

- `seedarc-r1` is the initial `seedarc` release; no prior `seedarc-r0` vectors exist, so there are no vector expectation changes from a previous `seedarc` release.
