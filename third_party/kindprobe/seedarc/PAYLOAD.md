# KindProbe `seedarc` Payload Compression-State Taxonomy (`PAYLOAD.md`)

This document specifies the deterministic `payload` compression state (`compressed`, `none`, `mixed`, `unknown`) and `payload_from` rule for every format ID retained on the `seedarc` branch (`seedarc/BRIEF.md` §§4.2, 4.6, 5.2).

## Summary

- **Total retained formats:** 563
- **`compressed`:** 128
- **`none`:** 269
- **`mixed`:** 3
- **`unknown` (including dynamic fallback):** 163 (`zip` via `zip_central_directory`, `pe` via `pe_overlay`, plus static `unknown` formats)

## Dynamic `payload_from` Rules

Formats with non-null `payload_from` use `unknown` as their static fallback (`default_payload`) when the named structural check is not executed or `limited == true`. When the check completes without limit, it determines `payload` deterministically as follows:

### `zip` (`payload_from = "zip_central_directory"`)

Evaluated strictly by byte totals (not entry counts) in this exact order:
1. `limited == true` -> `unknown`
2. `entries == 0` -> `none`
3. `stored_bytes == 0 && compressed_entries > 0` -> `compressed`
4. `compressed_bytes == 0` -> `none`
5. Otherwise -> `mixed`

### `pe` (`payload_from = "pe_overlay"`)

Evaluated from section-table bounds vs. total file size:
1. `limited == true` -> `unknown`
2. No overlay (`overlay_size == 0` / absent) -> `none`
3. Has overlay (`overlay_size > 0`) -> `mixed` (independent of `overlay_format`)

### `cfb` (`payload_from = null`, facts via `cfb_cab_streams`)

- `cfb` always reports `payload = "unknown"`. CAB stream facts (`cab_streams`, `cab_bytes`, `unprobed_candidates`) are reported via `cfb_cab_streams` so SeedArc can apply its own threshold policy.

### `iso` (`payload_from = null`) and `text` (`payload_from = null`)

- `iso` always reports `payload = "mixed"`.
- `text` always reports `payload = "none"` (all plain-text, XML, JSON, YAML, INI, PEM, playlist, subtitle, compiler-IR, and ASCII domain-exchange text formats collapse into `text`).

## Complete Format Payload Table (563 Retained Formats)

| `format_id` | `payload` | `payload_from` | Rationale |
| --- | --- | --- | --- |
| `3ds` | `none` | `null` | Uncompressed 3D chunked binary mesh format |
| `3g2` | `compressed` | `null` | 3GPP2 ISO-BMFF compressed mobile video/audio |
| `3gp` | `compressed` | `null` | 3GPP ISO-BMFF compressed mobile video/audio |
| `7z` | `compressed` | `null` | 7z archive using LZMA/LZMA2/BCJ2 entropy compression |
| `aac` | `compressed` | `null` | MPEG-2/4 ADTS AAC perceptual-coded audio stream |
| `ab1` | `none` | `null` | Applied Biosystems ABIF uncompressed Sanger chromatogram binary |
| `abf` | `none` | `null` | Uncompressed binary scientific vector, density map, or trace data |
| `ac3` | `compressed` | `null` | Dolby Digital AC-3 perceptual compressed audio |
| `ac4` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `accdb` | `none` | `null` | Microsoft Access ACE uncompressed page database |
| `ace` | `compressed` | `null` | Compressed archive or framing stream |
| `adf` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `adobe_indesign_idml_manifest` | `none` | `null` | Uncompressed legacy spreadsheet/word-processor binary or manifest |
| `aep` | `unknown` | `null` | Proprietary video/3D binary project; internal compression unknown |
| `afdesign` | `compressed` | `null` | Affinity Designer package using zlib/zstd-compressed delta streams |
| `aff` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `age` | `compressed` | `null` | age encrypted file containing ChaCha20-Poly1305 ciphertext near entropy limit |
| `aiff` | `none` | `null` | Apple/EA IFF-85 AIFF uncompressed PCM audio interchange file |
| `airodump_ivs` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `aix_core_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `alcohol_mds` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `allwinner_egon` | `none` | `null` | Uncompressed embedded bootloader or flash firmware image |
| `alz` | `compressed` | `null` | Compressed archive or framing stream |
| `amiga_hdf_hardfile` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `amr` | `compressed` | `null` | 3GPP Adaptive Multi-Rate compressed speech frames |
| `android_adb_backup` | `unknown` | `null` | ADB backup header followed by optionally zlib-compressed and optionally encrypted tar stream |
| `apa` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `ape` | `compressed` | `null` | Monkey's Audio lossless compressed audio |
| `appimage` | `mixed` | `null` | AppImage Type 2 combines an uncompressed ELF runtime stub with a compressed SquashFS payload |
| `ar` | `none` | `null` | Unix ar static library archive, uncompressed |
| `arc` | `compressed` | `null` | Compressed archive or framing stream |
| `argus_audit_record` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `arj` | `compressed` | `null` | ARJ LZSS/Huffman-compressed archive |
| `arrow` | `unknown` | `null` | Apache Arrow IPC stream/file supports uncompressed and LZ4/Zstd compressed buffers |
| `art` | `compressed` | `null` | AOL Johnson-Grace ART compressed image |
| `arw` | `unknown` | `null` | Sony ARW camera RAW supports uncompressed and compressed modes |
| `asam_mdf2` | `none` | `null` | Uncompressed binary automotive CAN log or ASAM MDF 2/3 measurement file |
| `asam_mdf3` | `none` | `null` | Uncompressed binary automotive CAN log or ASAM MDF 2/3 measurement file |
| `asar` | `none` | `null` | Electron ASAR archive with JSON header and concatenated uncompressed files |
| `asdf` | `unknown` | `null` | ASDF combines YAML metadata with binary arrays that may be zlib/bz2/lz4-compressed |
| `ase` | `none` | `null` | Adobe Swatch Exchange uncompressed binary color palette |
| `asf` | `compressed` | `null` | Microsoft ASF container for WMV/WMA compressed media |
| `astc` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `atr` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `au` | `none` | `null` | Sun/NeXT .au audio normally storing uncompressed PCM/mu-law samples |
| `audiomulch_document` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `avi` | `compressed` | `null` | RIFF AVI multimedia container typically wrapping compressed video/audio codecs |
| `avif` | `compressed` | `null` | ISO-BMFF AV1-compressed still/animated image |
| `avro` | `unknown` | `null` | Apache Avro OCF supports null (uncompressed) as well as deflate/snappy/zstd codecs |
| `avs` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `avs2` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `baf` | `none` | `null` | Bruker BAF uncompressed mass spectrometry binary |
| `bag` | `unknown` | `null` | Robotics/firmware container supporting optional LZ4/Zstd/bz2/gzip/LZF compression |
| `basis` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `bc` | `none` | `null` | LLVM bitcode IR stream (uncompressed bit-packed records) |
| `bcf` | `compressed` | `null` | BCF2 genomic variant format using BGZF/zlib compression by default |
| `bcfks` | `compressed` | `null` | Bouncy Castle FIPS KeyStore encrypted near entropy limit |
| `bcm_trx` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `bdf_biosemi` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `beam` | `none` | `null` | Erlang BEAM IFF module with uncompressed chunks |
| `bgi` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `bhyve_nvram_image` | `none` | `null` | Uncompressed VM firmware NVRAM or guest save state |
| `big` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `bigbed_annotation` | `compressed` | `null` | UCSC bigBed indexed binary format using zlib-compressed data blocks |
| `bik` | `compressed` | `null` | RAD Game Tools Bink compressed video/audio stream |
| `bip_binary_raster` | `none` | `null` | Uncompressed binary raster elevation or heightfield grid |
| `bit` | `none` | `null` | Xilinx FPGA uncompressed configuration bitstream |
| `bitcoin_blk_dat` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `bitcoin_testnet_blk` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `bitwig_preset_bw` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `bkd` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `blend` | `none` | `null` | Uncompressed Blender .blend DNA/data blocks (compressed .blend is gzip/zstd) |
| `blf` | `compressed` | `null` | Vector BLF CAN log using zlib compression on log objects |
| `blindwrite_b5t` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `blindwrite_b6t` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `bnk` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `bootimg` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `bpg` | `compressed` | `null` | Compressed raster or document image format |
| `bplist` | `none` | `null` | Apple binary property list (bplist00), uncompressed |
| `bps` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `bsp` | `unknown` | `null` | Game engine bundle/map supporting uncompressed and LZ4/LZMA/zlib compressed lumps |
| `btsnoop` | `none` | `null` | Uncompressed binary telecom framing or HCI/RF capture |
| `bufr` | `none` | `null` | WMO BUFR bit-packed meteorological tables without entropy compression |
| `bzip2` | `compressed` | `null` | Bzip2 Burrows-Wheeler + Huffman compressed stream |
| `bzip3_archive` | `compressed` | `null` | BZip3 BWT+LZP+arithmetic-coded compressed archive |
| `c4d` | `unknown` | `null` | Proprietary video/3D binary project; internal compression unknown |
| `cab` | `compressed` | `null` | Microsoft Cabinet archive using MSZIP/LZX/Quantum compression |
| `caf` | `unknown` | `null` | Apple Core Audio Format can wrap raw PCM or compressed AAC/ALAC/Opus audio |
| `cardano_chunk` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `cas` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `cbfs` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `cbor` | `none` | `null` | CBOR self-describing binary data, uncompressed |
| `cdx` | `none` | `null` | ChemDraw binary tagged record format, uncompressed |
| `cfb` | `unknown` | `null` | MS-CFB compound binary container; streams may be uncompressed or contain CAB streams (see cfb_cab_streams) |
| `cff` | `none` | `null` | Uncompressed or lightweight bitmap/outline font or TeX DVI stream |
| `cfile` | `none` | `null` | Raw uncompressed complex float32 IQ SDR samples |
| `cgm` | `none` | `null` | Uncompressed binary vector graphics metafile or slide |
| `ch8` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `chd` | `compressed` | `null` | MAME Compressed Hunks of Data disc image |
| `chia_plot_v1` | `compressed` | `null` | Chia Proof-of-Space plot containing pseudorandom lookup tables near entropy limit |
| `chm` | `compressed` | `null` | Microsoft ITSF Compiled HTML Help using LZX compression on content sections |
| `chr` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `cin` | `none` | `null` | Kodak Cineon uncompressed 10-bit film raster image |
| `cinrad` | `none` | `null` | CINRAD radar uncompressed base data binary |
| `clamav_cvd` | `compressed` | `null` | ClamAV CVD header followed by gzip-compressed tar signature database |
| `claris_works_cwk` | `unknown` | `null` | Proprietary legacy office/DTP binary; internal compression unknown |
| `class` | `none` | `null` | JVM class file with uncompressed constant pool and bytecode |
| `clickhouse_bin_column` | `compressed` | `null` | ClickHouse .bin column file using LZ4/ZSTD block compression by default |
| `cnt_neuroscan` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `coad_network_log` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `corel_presentations_shw` | `unknown` | `null` | Proprietary legacy office/DTP binary; internal compression unknown |
| `couchdb_couch_file` | `unknown` | `null` | Database storage engine format with optional/configurable block or string compression |
| `cpio` | `none` | `null` | POSIX cpio archive with uncompressed headers and member bytes |
| `cpm_imd` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `cpt` | `unknown` | `null` | Creative design binary format supporting optional RLE or internal compression |
| `cr2` | `compressed` | `null` | Canon CR2 camera RAW uses lossless JPEG compression on sensor data |
| `cr3` | `compressed` | `null` | Canon CR3 ISO-BMFF container with lossless-compressed RAW sensor data |
| `cram` | `compressed` | `null` | CRAM genomic alignment format using gzip/bzip2/lzma/rANS slice compression |
| `cramfs_img` | `compressed` | `null` | Linux CramFS filesystem with zlib-compressed read-only pages |
| `crn` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `crt_c64` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `crx` | `compressed` | `null` | Chrome CRX package header wrapping a compressed ZIP archive |
| `cryengine_chunk` | `unknown` | `null` | Game engine asset container supporting optional or per-entry compression |
| `cso` | `compressed` | `null` | Compressed ISO (CISO) zlib/LZ4 disc image |
| `cuneiform_fed` | `unknown` | `null` | Cuneiform OCR binary document format; internal compression unknown |
| `cur` | `unknown` | `null` | Windows CUR cursor resource can embed uncompressed BMP/DIB bitmaps or compressed PNG frames |
| `cxd` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `cxp` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `daa` | `compressed` | `null` | PowerISO Direct-Access-Archive compressed disc image |
| `dalvik_oat` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `dalvik_odex` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `dalvik_vdex` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `dar` | `unknown` | `null` | DAR archive supports per-file compression or uncompressed storage |
| `dds` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `deb` | `compressed` | `null` | Debian ar package whose payload is dominated by compressed control.tar and data.tar members |
| `der` | `none` | `null` | ASN.1 DER uncompressed binary encoding |
| `dex` | `none` | `null` | Android Dalvik Executable uncompressed bytecode and metadata tables |
| `dfu` | `none` | `null` | STMicroelectronics DfuSe firmware wrapping raw flash blocks |
| `dgn` | `none` | `null` | Bentley MicroStation DGN uncompressed binary CAD design |
| `dicom` | `unknown` | `null` | DICOM medical image supports uncompressed pixels and JPEG/JPEG2000/RLE transfer syntaxes |
| `dim` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `discjuggler_cdi` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `djvu` | `compressed` | `null` | Compressed raster or document image format |
| `dlink_fw` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `dls` | `none` | `null` | Downloadable Sounds RIFF bank with uncompressed PCM wave pool |
| `dmg` | `unknown` | `null` | Apple UDIF DMG supports raw uncompressed blocks as well as zlib/bzip2/lzfse chunks |
| `dmp` | `none` | `null` | Windows Minidump MDMP uncompressed memory/thread streams |
| `dmr_capture` | `unknown` | `null` | Digital voice/trunked radio capture mixing framing headers with low-rate vocoder frames |
| `dng` | `unknown` | `null` | Adobe DNG TIFF-based RAW supports uncompressed and lossless JPEG-compressed tiles |
| `dogecoin_blk_dat` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `dorade` | `unknown` | `null` | Sensor/radar/seismic format supporting raw or Steim/RLE/proprietary compression |
| `dpx` | `none` | `null` | SMPTE DPX uncompressed digital cinema raster image |
| `drc` | `compressed` | `null` | Dirac wavelet-compressed video bitstream |
| `dsk` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `dsk_cpc` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `dstar_voice` | `unknown` | `null` | Digital voice/trunked radio capture mixing framing headers with low-rate vocoder frames |
| `dtb` | `none` | `null` | Flattened Devicetree Blob, uncompressed binary |
| `dted_elevation` | `none` | `null` | Uncompressed binary raster elevation or heightfield grid |
| `dts` | `compressed` | `null` | DTS Coherent Acoustics compressed audio bitstream |
| `duckdb` | `unknown` | `null` | DuckDB storage file uses mixed lightweight encodings and optional Zstd/LZ4 compression |
| `dvd_bup` | `none` | `null` | DVD-Video IFO/BUP uncompressed binary navigation metadata |
| `dvi` | `none` | `null` | Uncompressed or lightweight bitmap/outline font or TeX DVI stream |
| `dwf` | `unknown` | `null` | Autodesk DWF may be uncompressed ASCII/binary or ZIP-packaged |
| `dwg` | `unknown` | `null` | AutoCAD DWG uses uncompressed sections in legacy versions and LZ77 compression in R13+ |
| `dxf_bin` | `none` | `null` | AutoCAD Binary DXF uncompressed tagged records |
| `e57` | `none` | `null` | ASTM E57 uncompressed 3D point cloud binary + XML trailer |
| `eac3` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `ecm` | `none` | `null` | ECM error-code-stripped raw disc sector image without entropy compression |
| `ecw_compressed` | `compressed` | `null` | ERDAS ECW wavelet-compressed geospatial imagery |
| `edf` | `none` | `null` | European Data Format uncompressed 16-bit biosignal binary |
| `elf` | `none` | `null` | ELF executable/shared object with uncompressed code and data segments |
| `elixir_beam_chunk` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `emf` | `none` | `null` | Uncompressed binary vector graphics metafile or slide |
| `eot` | `unknown` | `null` | Embedded OpenType supports both raw SFNT and MTX-compressed fonts |
| `eps_bin` | `none` | `null` | Uncompressed binary vector graphics metafile or slide |
| `erdas_imagine_raw` | `unknown` | `null` | Geospatial raster format supporting both raw and compressed tile/row storage |
| `esp32_img` | `none` | `null` | Uncompressed embedded bootloader or flash firmware image |
| `etcd_wal_segment` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `etherpeek_v7` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `evtx` | `none` | `null` | Windows EVTX event log storing uncompressed binary XML chunks |
| `ewf` | `compressed` | `null` | EnCase Expert Witness Format EWF storing zlib-compressed disk chunks |
| `exr` | `unknown` | `null` | Image container supporting both uncompressed and compressed pixel representations |
| `fbx` | `unknown` | `null` | Autodesk FBX binary nodes may contain zlib-compressed array properties |
| `fcp` | `unknown` | `null` | Proprietary video/3D binary project; internal compression unknown |
| `fcs` | `none` | `null` | Flow Cytometry Standard ASCII header + uncompressed binary event records |
| `fh` | `unknown` | `null` | Creative design binary format supporting optional RLE or internal compression |
| `figma` | `compressed` | `null` | Figma .fig binary wraps zlib/zstd-compressed kiwi scene data |
| `firebird_fdb` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `fits` | `none` | `null` | FITS astronomical image with ASCII headers and uncompressed raster array |
| `flac` | `compressed` | `null` | Xiph FLAC lossless entropy-coded audio frames |
| `flc` | `compressed` | `null` | Compressed image or delta/RLE animation format |
| `fli` | `compressed` | `null` | Compressed image or delta/RLE animation format |
| `flif` | `compressed` | `null` | Compressed image or delta/RLE animation format |
| `flv` | `compressed` | `null` | Flash Video container wrapping compressed video and audio streams |
| `fnt` | `none` | `null` | Uncompressed or lightweight bitmap/outline font or TeX DVI stream |
| `fpa` | `unknown` | `null` | Sensor/radar/seismic format supporting raw or Steim/RLE/proprietary compression |
| `freebsd_minidump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `freesurfer_surf` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `fsdb` | `compressed` | `null` | Synopsys/Novas FSDB waveform database using proprietary signal compression |
| `fxb` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `fxp` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `gamecube_gcm_raw` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `gamecube_iso_gcm` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `gamejack_xmd` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `gb` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `gba` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `gbs` | `none` | `null` | Game Boy Sound uncompressed Z80 chiptune program |
| `gdsii` | `none` | `null` | GDSII uncompressed binary IC layout stream |
| `gear_mastering_p01` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `gen` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `gf` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `gguf` | `none` | `null` | GGUF LLM model with raw/quantized uncompressed tensor weights |
| `ghdl_ghw` | `none` | `null` | GHDL uncompressed binary simulation waveform |
| `gif` | `compressed` | `null` | GIF87a/GIF89a LZW-compressed raster image stream |
| `gig` | `none` | `null` | GigaSampler RIFF bank storing uncompressed PCM samples |
| `glb` | `unknown` | `null` | Binary glTF 2.0 container may mix raw vertex buffers with compressed textures or Draco meshes |
| `gpkg` | `unknown` | `null` | OGC GeoPackage over SQLite3; may store uncompressed vector tables or compressed raster tiles |
| `graal_truffle_cache` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `grass_gis_raster` | `unknown` | `null` | Geospatial raster format supporting both raw and compressed tile/row storage |
| `grib` | `unknown` | `null` | Scientific container supporting both uncompressed arrays and deflate/szip/JPEG2000 filters |
| `grp` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `gxt` | `unknown` | `null` | Binary geospatial/game table; internal compression unknown |
| `gzip` | `compressed` | `null` | RFC 1952 DEFLATE compressed stream (includes tar.gz/svgz) |
| `h264` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `h265` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `hdf4` | `unknown` | `null` | Scientific container supporting both uncompressed arrays and deflate/szip/JPEG2000 filters |
| `hdf5` | `unknown` | `null` | Scientific container supporting both uncompressed arrays and deflate/szip/JPEG2000 filters |
| `hdi` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `hdlc_stream` | `none` | `null` | Uncompressed binary telecom framing or HCI/RF capture |
| `hdr` | `unknown` | `null` | Legacy raster format supporting both raw uncompressed and RLE-encoded scanlines |
| `heic` | `compressed` | `null` | ISO-BMFF HEVC-compressed still/sequence image |
| `heif` | `compressed` | `null` | ISO-BMFF HEIF-compressed image container |
| `het` | `unknown` | `null` | Hercules Emulated Tape supports uncompressed, zlib, and bzip2 tape blocks |
| `hfv` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `hlp` | `unknown` | `null` | Windows HLP binary supports optional LZ77 phrase compression |
| `hpux_crash_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `hve` | `none` | `null` | Windows Registry hive binary storing uncompressed cell bins |
| `icns` | `unknown` | `null` | Image container supporting both uncompressed and compressed pixel representations |
| `ico` | `unknown` | `null` | Windows ICO resource can embed uncompressed BMP/DIB bitmaps or compressed PNG frames |
| `ilbm` | `unknown` | `null` | Legacy raster format supporting both raw uncompressed and RLE-encoded scanlines |
| `infinity_ward_ff` | `compressed` | `null` | Call of Duty FastFile zlib-compressed asset stream |
| `intel_conf` | `none` | `null` | Uncompressed embedded bootloader or flash firmware image |
| `internet_archive_arc` | `unknown` | `null` | Internet Archive ARC container records may be uncompressed or gzip-compressed |
| `ipf` | `unknown` | `null` | SPS IPF preservation image combines uncompressed headers with zlib-compressed track chunks |
| `ipfix_stream` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `ips` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `iris` | `unknown` | `null` | Sensor/radar/seismic format supporting raw or Steim/RLE/proprietary compression |
| `isc` | `compressed` | `null` | InstallShield compressed cabinet archive |
| `iso` | `mixed` | `null` | ISO 9660 disc image mixing uncompressed directory structures with arbitrary member payloads |
| `isz` | `compressed` | `null` | UltraISO compressed ISO disc image |
| `it` | `unknown` | `null` | Impulse Tracker module supports uncompressed PCM and IT214/215 compressed samples |
| `itb` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `ivf` | `compressed` | `null` | IVF frame wrapper for VP8/VP9/AV1 compressed video bitstreams |
| `jed` | `none` | `null` | Plain ASCII EDA/automotive hardware description or simulation text |
| `jks` | `unknown` | `null` | Java KeyStore mixing encrypted private keys with unencrypted certificate entries |
| `jmod` | `unknown` | `null` | Java JMOD module package wrapping class/native payloads |
| `jp2` | `compressed` | `null` | Compressed raster or document image format |
| `jpeg` | `compressed` | `null` | ISO/IEC 10918-1 JPEG DCT + Huffman/arithmetic entropy-coded image |
| `jxl` | `compressed` | `null` | Compressed image or delta/RLE animation format |
| `kbx` | `none` | `null` | GnuPG Keybox uncompressed binary key store |
| `kdb` | `compressed` | `null` | KeePass 1.x encrypted binary database near entropy limit |
| `kdbx` | `compressed` | `null` | KeePass 2.x encrypted and gzip-compressed database |
| `ksd` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `ktx` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `ktx2` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `kvaser_memorator_kme` | `none` | `null` | Uncompressed binary automotive CAN log or ASAM MDF 2/3 measurement file |
| `las` | `none` | `null` | ASPRS LAS uncompressed binary LiDAR point cloud |
| `ledger_backup_apdu` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `leveldb_log` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `lha` | `compressed` | `null` | Compressed archive or framing stream |
| `lit` | `compressed` | `null` | Microsoft Reader .lit e-book using LZX compression |
| `litecoin_blk_dat` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `lmdb_data_mdb` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `lnk` | `none` | `null` | Microsoft Shell Link binary structure, uncompressed |
| `lnx` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `logic_pro_project_legacy` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `lotus_123_wk1` | `none` | `null` | Uncompressed legacy spreadsheet/word-processor binary or manifest |
| `lotus_123_wk4` | `none` | `null` | Uncompressed legacy spreadsheet/word-processor binary or manifest |
| `lotus_word_pro` | `unknown` | `null` | Proprietary legacy office/DTP binary; internal compression unknown |
| `luac` | `none` | `null` | Compiled Lua bytecode chunk, uncompressed |
| `lwo` | `none` | `null` | Uncompressed 3D chunked binary mesh format |
| `lz` | `compressed` | `null` | lzip LZMA-compressed stream |
| `lz4` | `compressed` | `null` | Compressed archive or framing stream |
| `lzo` | `compressed` | `null` | Compressed archive or framing stream |
| `m2ts` | `compressed` | `null` | BDAV MPEG-2 Transport Stream carrying compressed Blu-ray A/V |
| `m4a` | `compressed` | `null` | ISO-BMFF MPEG-4 compressed audio (AAC/ALAC) |
| `m4b` | `compressed` | `null` | ISO-BMFF compressed audiobook stream |
| `macho` | `none` | `null` | Mach-O / Universal binary with uncompressed code and data segments |
| `mat5` | `unknown` | `null` | Scientific container supporting both uncompressed arrays and deflate/szip/JPEG2000 filters |
| `maxima_wxmx_manifest` | `none` | `null` | Plain ASCII/XML computer algebra notebook, worksheet, or proof script |
| `mcap` | `unknown` | `null` | Robotics/firmware container supporting optional LZ4/Zstd/bz2/gzip/LZF compression |
| `mcl` | `unknown` | `null` | Sensor/radar/seismic format supporting raw or Steim/RLE/proprietary compression |
| `mdb` | `none` | `null` | Microsoft Access Jet uncompressed page database |
| `mdf` | `unknown` | `null` | ASAM MDF4 measurement file supports uncompressed and zlib-compressed data blocks |
| `mdi` | `compressed` | `null` | Compressed raster or document image format |
| `med` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `mer` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `micromed_trc` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `microsoft_works_wps` | `none` | `null` | Uncompressed legacy spreadsheet/word-processor binary or manifest |
| `mid` | `none` | `null` | Standard MIDI File uncompressed event tracks |
| `minitab_mtw` | `unknown` | `null` | Statistical/math binary serialization supporting optional compression |
| `mkv` | `compressed` | `null` | Matroska EBML container carrying compressed video/audio streams |
| `mlp` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `mng` | `compressed` | `null` | MNG animated image stream using zlib-compressed PNG/JNG frames |
| `mo` | `none` | `null` | GNU gettext compiled message catalog, uncompressed |
| `mobi` | `compressed` | `null` | Mobipocket/PalmDOC e-book using PalmDOC LZ77 or Huff/CDIC compression |
| `mod` | `none` | `null` | ProTracker MOD module with uncompressed 8-bit PCM samples |
| `monero_block_cache` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `mov` | `compressed` | `null` | QuickTime ISO-BMFF container carrying compressed media streams |
| `mp3` | `compressed` | `null` | MPEG-1/2 Audio Layer III Huffman-coded bitstream |
| `mp4` | `compressed` | `null` | ISO-BMFF MP4 container carrying compressed audio/video streams |
| `mpt1327` | `none` | `null` | Uncompressed binary telecom framing or HCI/RF capture |
| `mrc` | `none` | `null` | Uncompressed binary scientific vector, density map, or trace data |
| `mseed` | `unknown` | `null` | Sensor/radar/seismic format supporting raw or Steim/RLE/proprietary compression |
| `mus` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `mwp` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `mxf` | `unknown` | `null` | SMPTE MXF container can wrap uncompressed PCM/YUV or compressed essence streams |
| `mysql_innodb_ibd` | `unknown` | `null` | Database storage engine format with optional/configurable block or string compression |
| `n64` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `nds` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `nef` | `unknown` | `null` | Nikon NEF camera RAW supports uncompressed, lossless, and lossy compression |
| `neo4j_store_db` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `neogeo_pocket_ngp` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `nero_nrg2` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `nes` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `netbsd_core_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `netcdf` | `unknown` | `null` | Scientific container supporting both uncompressed arrays and deflate/szip/JPEG2000 filters |
| `netgear_fw` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `netmon_2_capture` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `nexrad` | `compressed` | `null` | NEXRAD Level II archive containing bzip2-compressed radial blocks |
| `nfd` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `ni_tdms` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `nifti2` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `nii` | `none` | `null` | NIfTI-1 uncompressed neuroimaging volume (gzipped variant is gzip) |
| `nintendo_yaz0` | `compressed` | `null` | Nintendo Yaz0 LZ77-compressed data stream |
| `nitf` | `unknown` | `null` | Image container supporting both uncompressed and compressed pixel representations |
| `nki` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `novatel_gps` | `none` | `null` | NovAtel OEM uncompressed binary GNSS logs |
| `npy` | `none` | `null` | NumPy .npy array header + raw uncompressed dense binary buffer |
| `nrg` | `none` | `null` | Nero NRG raw optical disc sector image |
| `nsf` | `none` | `null` | NES Sound Format uncompressed 6502 chiptune program |
| `nsp` | `unknown` | `null` | Nintendo Switch PFS0 container wrapping encrypted/compressed NCA partitions |
| `nut` | `unknown` | `null` | NUT multimedia container can hold raw PCM/YUV or compressed streams |
| `oasis` | `unknown` | `null` | SEMI P39 OASIS IC layout supports uncompressed records and CBLOCK compression |
| `ogg` | `compressed` | `null` | RFC 3533 Ogg container wrapping Vorbis/Opus/Theora/Speex compressed streams |
| `ogre3d_mesh` | `none` | `null` | Uncompressed compiled 3D game mesh binary |
| `olympus_orf` | `unknown` | `null` | Olympus ORF camera RAW supports uncompressed and lossless-compressed frames |
| `onnx` | `none` | `null` | ONNX Protobuf model graph with uncompressed float/int tensor weights |
| `openvms_crash_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `openwrt_trx` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `orc` | `unknown` | `null` | Apache ORC columnar file supports NONE, ZLIB, SNAPPY, LZO, LZ4, and ZSTD |
| `otf` | `none` | `null` | OpenType SFNT font with uncompressed CFF or TrueType tables |
| `ova` | `mixed` | `null` | DMTF OVA tar archive bundling OVF XML descriptors and virtual disk images |
| `pack200` | `compressed` | `null` | Java Pack200 entropy-coded/gzipped archive |
| `padus_cdi_v3` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `pak` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `pam` | `none` | `null` | Netpbm/XPM uncompressed bitmap or ASCII pixmap |
| `panasonic_rw2` | `unknown` | `null` | Panasonic RW2 camera RAW; compression depends on camera model |
| `parquet` | `unknown` | `null` | Apache Parquet columnar pages support uncompressed as well as Snappy/Gzip/Zstd codecs |
| `pat` | `unknown` | `null` | Creative design binary format supporting optional RLE or internal compression |
| `pbf` | `compressed` | `null` | OpenStreetMap PBF protobuf blobs compressed with zlib by default |
| `pbm` | `none` | `null` | Netpbm/XPM uncompressed bitmap or ASCII pixmap |
| `pcap` | `none` | `null` | libpcap packet capture storing uncompressed packet records |
| `pcapng` | `none` | `null` | PCAPNG capture storing uncompressed section and packet blocks |
| `pcd` | `unknown` | `null` | Robotics/firmware container supporting optional LZ4/Zstd/bz2/gzip/LZF compression |
| `pcf` | `none` | `null` | X11 PCF uncompressed bitmap font (compressed variant is gzip) |
| `pcg` | `none` | `null` | KORG synthesizer patch binary, uncompressed |
| `pcidsk_database` | `unknown` | `null` | Geospatial raster format supporting both raw and compressed tile/row storage |
| `pck` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `pcx` | `compressed` | `null` | PCX RLE-encoded raster image |
| `pdf` | `unknown` | `null` | ISO 32000-1 PDF stream compression depends on per-object filters (/FlateDecode, /DCTDecode, etc.) |
| `pe` | `unknown` | `pe_overlay` | PE/COFF executable payload derived from pe_overlay (none without overlay, mixed with overlay); fallback unknown |
| `pea` | `compressed` | `null` | Compressed archive or framing stream |
| `pf` | `unknown` | `null` | Windows Prefetch covers both Xpress-Huffman compressed (MAM\\x04) and uncompressed (SCCA) variants |
| `pfb` | `unknown` | `null` | PostScript Type 1 PFB mixes ASCII header with eexec-encrypted charstrings |
| `pfm` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `pfx` | `unknown` | `null` | PKCS#12 PFX mixes unencrypted metadata/certificates with encrypted key bags |
| `pgm` | `none` | `null` | Netpbm/XPM uncompressed bitmap or ASCII pixmap |
| `pk` | `none` | `null` | Uncompressed or lightweight bitmap/outline font or TeX DVI stream |
| `pkm` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `plex_tools_pxi` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `plink_bed_binary` | `none` | `null` | PLINK uncompressed 2-bit packed binary genotype matrix |
| `ply` | `none` | `null` | Plain ASCII/uncompressed 3D mesh, CAD, or motion-capture format |
| `png` | `compressed` | `null` | ISO/IEC 15948 PNG with DEFLATE-compressed IDAT image data |
| `postgresql_base_block` | `none` | `null` | Uncompressed database engine page store or write-ahead log |
| `ppm` | `none` | `null` | Netpbm/XPM uncompressed bitmap or ASCII pixmap |
| `pro_codesys` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `pro_tools_session_pts` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `ps2_npo_memory_card` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `psd` | `unknown` | `null` | Adobe PSD supports both raw uncompressed and RLE/ZIP-compressed layer channels |
| `pst` | `unknown` | `null` | Microsoft Outlook PST/OST supports uncompressed and LZFu-compressed item data |
| `pvr` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `pvrt` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `pyc` | `none` | `null` | Python marshaled bytecode, uncompressed |
| `qcow` | `unknown` | `null` | QEMU QCOW v1 supports optional zlib cluster compression |
| `qcow2` | `unknown` | `null` | QEMU QCOW2 disk image supports uncompressed and zlib/zstd-compressed clusters |
| `qemu_cow_v1` | `unknown` | `null` | QEMU COW v1 virtual disk; optional compression/sparse layout |
| `qnx_core_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `qnxifs` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `qoi` | `compressed` | `null` | Compressed raster or document image format |
| `quark_xpress_qxd` | `unknown` | `null` | Proprietary legacy office/DTP binary; internal compression unknown |
| `quattro_pro_wq1` | `none` | `null` | Uncompressed legacy spreadsheet/word-processor binary or manifest |
| `r_workspace_rdata` | `none` | `null` | Uncompressed statistical/R serialization dataset (gzipped RData is gzip) |
| `rad` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `raf` | `unknown` | `null` | Fujifilm RAF camera RAW supports uncompressed and lossless-compressed sensor data |
| `rar` | `compressed` | `null` | RAR4/RAR5 compressed archive stream |
| `ras` | `unknown` | `null` | Legacy raster format supporting both raw uncompressed and RLE-encoded scanlines |
| `rdata` | `none` | `null` | Uncompressed binary scientific vector, density map, or trace data |
| `realm` | `none` | `null` | Realm memory-mapped uncompressed B-tree database |
| `reaper_peak_file` | `none` | `null` | REAPER uncompressed waveform peak summary cache |
| `redis_dump_rdb9` | `unknown` | `null` | Database storage engine format with optional/configurable block or string compression |
| `rfcat_capture` | `none` | `null` | Uncompressed binary telecom framing or HCI/RF capture |
| `rfl` | `compressed` | `null` | Reason ReFill packed archive using zlib/audio compression |
| `rkfw` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `rm` | `compressed` | `null` | RealMedia container for RealVideo/RealAudio compressed streams |
| `rocksdb_sst_file` | `unknown` | `null` | Database storage engine format with optional/configurable block or string compression |
| `rockstar_rpf` | `unknown` | `null` | Game engine asset container supporting optional or per-entry compression |
| `root` | `unknown` | `null` | CERN ROOT binary file supports uncompressed and zlib/LZ4/Zstd-compressed branches |
| `rpa` | `unknown` | `null` | Ren'Py RPA archive with zlib-compressed index over raw or pre-compressed assets |
| `rpm` | `compressed` | `null` | RPM package header followed by gzip/xz/zstd-compressed cpio payload |
| `s3m` | `none` | `null` | Scream Tracker 3 module with pattern data and uncompressed PCM samples |
| `s7opt` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `s7p` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `sad` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `safetensors` | `none` | `null` | HuggingFace SafeTensors JSON header + raw uncompressed tensor buffers |
| `sage_math_sobj` | `unknown` | `null` | Statistical/math binary serialization supporting optional compression |
| `sas7bdat` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `scylladb_sstable` | `unknown` | `null` | Database storage engine format with optional/configurable block or string compression |
| `segy` | `none` | `null` | Uncompressed binary scientific vector, density map, or trace data |
| `sf2` | `none` | `null` | SoundFont 2 RIFF bank containing uncompressed 16-bit PCM wavetables |
| `sflow_v5_dump` | `none` | `null` | Uncompressed binary network telemetry or packet capture |
| `sg2` | `none` | `null` | SEG-2 seismic uncompressed binary trace data |
| `sgi` | `unknown` | `null` | Legacy raster format supporting both raw uncompressed and RLE-encoded scanlines |
| `sharp_x68000_xdf` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `shp` | `none` | `null` | Uncompressed binary scientific vector, density map, or trace data |
| `sid` | `none` | `null` | C64 SID music dump with uncompressed 6502 code and register data |
| `simg` | `none` | `null` | Android sparse image storing uncompressed raw/fill blocks |
| `singularity_sif` | `compressed` | `null` | Singularity SIF image wrapping a compressed SquashFS rootfs |
| `sit` | `compressed` | `null` | StuffIt compressed archive |
| `sld` | `none` | `null` | Uncompressed binary vector graphics metafile or slide |
| `smc` | `unknown` | `null` | Proprietary industrial PLC/SCADA binary project; internal compression unknown |
| `smk` | `compressed` | `null` | Compressed GPU texture or Smacker video format |
| `snappy` | `compressed` | `null` | Compressed archive or framing stream |
| `snf` | `none` | `null` | Uncompressed or lightweight bitmap/outline font or TeX DVI stream |
| `snoop` | `none` | `null` | RFC 1761 snoop uncompressed binary packet capture |
| `solana_ledger_slice` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `solaris_savecore_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `soundfont_3` | `compressed` | `null` | SoundFont 3 bank using Ogg Vorbis compressed samples |
| `source_bsp` | `unknown` | `null` | Game engine asset container supporting optional or per-entry compression |
| `source_mdl` | `none` | `null` | Uncompressed compiled 3D game mesh binary |
| `sparseimage` | `none` | `null` | Apple sparse disk image storing uncompressed allocated bands |
| `spc` | `none` | `null` | SNES SPC700 uncompressed 64 KiB RAM and DSP register snapshot |
| `spd` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `spike2_smr` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `spirv_shader` | `none` | `null` | Khronos SPIR-V uncompressed 32-bit binary intermediate representation |
| `spk` | `none` | `null` | Uncompressed astronomy/geodesy ASCII table or ephemeris record |
| `spss_sav_system` | `unknown` | `null` | Statistical/math binary serialization supporting optional compression |
| `sqlite3` | `unknown` | `null` | SQLite3 B-tree database pages; uncompressed by default but may hold compressed user blobs |
| `squashfs` | `compressed` | `null` | SquashFS read-only filesystem using zlib/xz/lzo/zstd compressed blocks by default |
| `sqx` | `compressed` | `null` | SQX compressed archive |
| `sstable` | `unknown` | `null` | SSTable data blocks may be uncompressed or Snappy/LZ4/Zstd compressed |
| `staroffice_calc_sdc` | `unknown` | `null` | Proprietary legacy office/DTP binary; internal compression unknown |
| `stata_dta_118` | `none` | `null` | Uncompressed statistical/R serialization dataset (gzipped RData is gzip) |
| `steinberg_vstpreset` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `stl` | `none` | `null` | EBU Tech 3264 binary subtitling data block format |
| `stx` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `surfer_grid_bin6` | `none` | `null` | Uncompressed binary raster elevation or heightfield grid |
| `surfer_grid_bin7` | `none` | `null` | Uncompressed binary raster elevation or heightfield grid |
| `swf` | `unknown` | `null` | Adobe SWF supports uncompressed FWS, zlib CWS, and LZMA ZWS streams |
| `swift_module_sib` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `t64` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `tak` | `compressed` | `null` | TAK lossless compressed audio stream |
| `tap` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `tar` | `none` | `null` | POSIX ustar archive with uncompressed headers and member payloads |
| `terragen_terrain` | `none` | `null` | Uncompressed binary raster elevation or heightfield grid |
| `tetra_capture` | `unknown` | `null` | Digital voice/trunked radio capture mixing framing headers with low-rate vocoder frames |
| `text` | `none` | `null` | Uncompressed UTF-8 or UTF-16 plain/structured text |
| `tflite` | `none` | `null` | TensorFlow Lite FlatBuffer model with uncompressed tensor weights |
| `tiff` | `unknown` | `null` | TIFF 6.0 container supports uncompressed strips/tiles as well as LZW/Deflate/JPEG |
| `tm2` | `none` | `null` | PlayStation 2 TIM2 uncompressed texture image |
| `tmsi_poly5` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `toast` | `none` | `null` | Roxio Toast raw optical disc image |
| `torrent` | `none` | `null` | BitTorrent bencoded metadata dictionary, uncompressed |
| `tpl` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `tpm2_key` | `none` | `null` | TPM2 binary key blob, uncompressed |
| `trezor_metadata` | `none` | `null` | Uncompressed binary blockchain block/ledger/device dump |
| `truehd` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `trx` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `ts` | `compressed` | `null` | MPEG-2 Transport Stream carrying compressed broadcast A/V |
| `tta` | `compressed` | `null` | True Audio lossless compressed audio |
| `ttf` | `none` | `null` | TrueType SFNT font with uncompressed glyph tables |
| `tvp` | `unknown` | `null` | Proprietary video/3D binary project; internal compression unknown |
| `two_bit_dna` | `none` | `null` | UCSC 2bit uncompressed 2-bit-per-base DNA sequence archive |
| `tzx` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `u3d` | `compressed` | `null` | ECMA-363 Universal 3D format using arithmetic bit-coding compression |
| `uasset` | `unknown` | `null` | Game engine bundle/map supporting uncompressed and LZ4/LZMA/zlib compressed lumps |
| `ubifs` | `unknown` | `null` | Embedded firmware container wrapping uncompressed headers with optionally compressed kernel/rootfs |
| `ubnt` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `ubx` | `none` | `null` | u-blox UBX uncompressed binary GNSS frames |
| `uf2` | `none` | `null` | Uncompressed embedded bootloader or flash firmware image |
| `uimage` | `unknown` | `null` | Robotics/firmware container supporting optional LZ4/Zstd/bz2/gzip/LZF compression |
| `unity3d` | `unknown` | `null` | Game engine bundle/map supporting uncompressed and LZ4/LZMA/zlib compressed lumps |
| `unityweb` | `unknown` | `null` | Pro-audio/scientific container supporting both raw and compressed chunks |
| `unreal_upk` | `unknown` | `null` | Game engine asset container supporting optional or per-entry compression |
| `ups` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `usdc` | `compressed` | `null` | USD Crate binary format using LZ4 compression on path/value arrays |
| `v64` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `v8_code_cache` | `none` | `null` | Uncompressed serialized compiler module, bytecode cache, or AOT binary |
| `vc1` | `compressed` | `null` | Compressed elementary video or audio bitstream |
| `vdi` | `none` | `null` | VirtualBox VDI disk image allocating uncompressed 1 MiB blocks |
| `vectrex_game_rom` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `veg` | `unknown` | `null` | Proprietary video/3D binary project; internal compression unknown |
| `vf` | `none` | `null` | Uncompressed legacy font metric, bitmap font, or BGI resource |
| `vfb` | `unknown` | `null` | FontLab VFB proprietary binary; internal compression unknown |
| `vgm` | `none` | `null` | Uncompressed Video Game Music register stream (gzipped variant is gzip) |
| `vhd` | `none` | `null` | Microsoft VHD fixed/dynamic virtual disk blocks are uncompressed |
| `vhdx` | `none` | `null` | Microsoft VHDX virtual hard disk blocks are uncompressed |
| `virtual_cd_vc4` | `none` | `null` | Uncompressed optical disc descriptor or raw sector mastering image |
| `vmdk` | `unknown` | `null` | VMware VMDK supports raw/sparse uncompressed extents and streamOptimized deflate compression |
| `vmware_nvram_image` | `none` | `null` | Uncompressed VM firmware NVRAM or guest save state |
| `voc` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `vpk` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `vtf` | `unknown` | `null` | GPU texture container supporting both raw pixel formats and BC/ETC/ASTC/Zstd compression |
| `vxworks_core_dump` | `none` | `null` | Uncompressed OS kernel or process crash dump |
| `w64` | `none` | `null` | Sony Wave64 uncompressed PCM audio |
| `wad` | `none` | `null` | Uncompressed game resource pack, ROM, or raw PCM voice file |
| `warc` | `none` | `null` | ISO 28500 uncompressed WARC web archive (warc.gz is gzip) |
| `wasm` | `none` | `null` | WebAssembly binary module with uncompressed sections |
| `wav` | `none` | `null` | RIFF WAVE audio container normally carrying uncompressed PCM samples |
| `webm` | `compressed` | `null` | WebM EBML container with VP8/VP9/AV1 video and Vorbis/Opus audio |
| `webp` | `compressed` | `null` | RIFF WebP VP8/VP8L lossy or lossless compressed image |
| `wii_iso_wbfs` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `wim` | `unknown` | `null` | Microsoft WIM image supports uncompressed, XPRESS, LZX, and LZMS resources |
| `winhelp` | `unknown` | `null` | Windows WinHelp binary supports optional LZ77 phrase compression |
| `wmf` | `none` | `null` | Uncompressed binary vector graphics metafile or slide |
| `woff` | `compressed` | `null` | WOFF 1.0 font with zlib-compressed SFNT tables |
| `woff2` | `compressed` | `null` | WOFF 2.0 font with Brotli-compressed glyph and table streams |
| `wonderswan_wsc_rom` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
| `wpg` | `unknown` | `null` | Creative design binary format supporting optional RLE or internal compression |
| `wri` | `none` | `null` | Microsoft Write legacy document, uncompressed |
| `wv` | `compressed` | `null` | WavPack lossless/hybrid compressed audio |
| `xar` | `unknown` | `null` | XAR archive with zlib-compressed XML TOC and per-file compression choices |
| `xbe` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `xcf` | `unknown` | `null` | Image container supporting both uncompressed and compressed pixel representations |
| `xdf` | `none` | `null` | Legacy uncompressed floppy/hard disk sector or cartridge image |
| `xdf_biosignals` | `none` | `null` | Uncompressed binary biosignal, EEG, or neuroimaging data |
| `xen_save_record` | `none` | `null` | Uncompressed VM firmware NVRAM or guest save state |
| `xex` | `none` | `null` | Uncompressed retro disk/tape image, ROM, tracker module, or executable |
| `xm` | `none` | `null` | FastTracker II Extended Module with patterns and uncompressed/delta-PCM samples |
| `xnb` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `xz` | `compressed` | `null` | XZ container wrapping LZMA2 compressed stream |
| `yac` | `unknown` | `null` | Firmware, forensic, or game binary container with optional or mixed compression |
| `yaesu_fusion` | `unknown` | `null` | Digital voice/trunked radio capture mixing framing headers with low-rate vocoder frames |
| `yamaha_tyros_voice` | `unknown` | `null` | Proprietary audio DAW/plugin binary format; internal compression unknown |
| `yubikey_oath` | `none` | `null` | YubiKey OATH uncompressed binary/metadata record |
| `z` | `compressed` | `null` | Compressed archive or framing stream |
| `z64` | `none` | `null` | Uncompressed console ROM image, tape snapshot, or binary ROM patch |
| `zip` | `unknown` | `zip_central_directory` | ZIP archive payload derived dynamically from zip_central_directory byte rule; fallback unknown when limited |
| `zoo` | `compressed` | `null` | Zoo LZW/LZSS-compressed archive |
| `zpaq` | `compressed` | `null` | Compressed archive or framing stream |
| `zstd` | `compressed` | `null` | RFC 8878 Zstandard compressed stream |
| `zstd_dict` | `none` | `null` | Zstandard trained dictionary raw entropy tables and content |
| `zx81_p_tape` | `none` | `null` | Uncompressed retro console ROM, memory card, or raw/scrubbed disc image |
