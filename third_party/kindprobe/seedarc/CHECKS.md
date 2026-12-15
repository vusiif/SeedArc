# KindProbe `seedarc` Structural Checks Specification (`CHECKS.md`)

This document specifies the **closed set** of named structural `check`s referenced by `seedarc/rules.json` (`schema: "kindprobe-seedarc-rules/1"`). Every check carries an explicit integer `version` in `rules.json` `.checks[]` and is defined purely in terms of `head`, `tail`, `size`, bounded `extra_reads`, bounded `zip_directory_bytes` reads, fixed-width unsigned integer arithmetic, and exact byte predicates.

Together with `seedarc/BRIEF.md` §5 and `seedarc/rules.json`, this specification is self-contained for a C++23 implementation to reproduce every vector in `seedarc/vectors.jsonl` bit-for-bit.

---

## 1. Input Window, Match Semantics, and Resource Caps

### 1.1 Budget Constants (`rules.json` `.budget`)

| Constant | Default Value | Meaning |
| --- | ---: | --- |
| `head` (`H`) | `65536` | Max bytes read from file offset `0` (`head.len() == min(size, H)`). |
| `tail` (`T`) | `65536` | Max bytes read ending at EOF (`tail.len() == min(size, T)`). |
| `extra_reads` | `2` | Max `read_extra` calls per detection. |
| `extra_read_bytes` | `4096` | Max byte length per `read_extra` call. |
| `zip_directory_bytes` | `1048576` | Max byte length of the single dedicated `read_zip_directory` call (1 MiB; does **not** consume `extra_reads`). |
| `max_entries` | `10000` | Max directory entries inspected by `zip_central_directory` and `cfb_cab_streams`. |

### 1.2 Integer Arithmetic & Helper Primitives

- **No floating-point math** anywhere. All offsets, lengths, sums, and ratios use unsigned integer arithmetic (`uint64_t`, `uint32_t`, `uint16_t`, `uint8_t`).
- **Checked arithmetic (`checked_add`, `checked_sub`, `checked_mul`)**: Every offset/length calculation MUST check for unsigned overflow before bounds comparison. On overflow or out-of-bounds, a recognition check returns **fail** (`false`), and a container fact check marks **`limited = true`**.
- **Byte-order readers**:
  - `u16_le(b, i)` = `uint16_t(b[i]) | (uint16_t(b[i+1]) << 8)`
  - `u16_be(b, i)` = `(uint16_t(b[i]) << 8) | uint16_t(b[i+1])`
  - `u32_le(b, i)` = little-endian 32-bit unsigned integer at `b[i..i+4]`
  - `u32_be(b, i)` = big-endian 32-bit unsigned integer at `b[i..i+4]`
  - `u64_le(b, i)` = little-endian 64-bit unsigned integer at `b[i..i+8]`
  - `u64_be(b, i)` = big-endian 64-bit unsigned integer at `b[i..i+8]`
- **`tail_start`**: `size - tail.len()` (using `checked_sub`).
- **`tail_contains(offset, len)`**: returns `true` iff `checked_add(offset, len)` yields `end` and `offset >= tail_start && end <= size`.
- **`read_from_head_or_tail(offset, len)`**: succeeds iff `checked_add(offset, len)` yields `end <= size` and one of:
  1. `end <= head.len()` -> slice `head[offset .. end]`;
  2. `offset >= tail_start` -> slice `tail[offset - tail_start .. end - tail_start]`;
  3. `offset < head.len() && head.len() >= tail_start` (bridging contiguous/overlapping `head` + `tail` when `size <= H + T`) -> concatenate `head[offset .. head.len()]` with `tail[head.len() - tail_start .. end - tail_start]`.
- **`read_extra(offset, max_len)`**:
  - Fails if `extra_reads_used >= budget.extra_reads` (`2`) or `max_len > budget.extra_read_bytes` (`4096`).
  - Fails if `offset > size` or (`offset == size && max_len > 0`).
  - Otherwise consumes 1 `extra_read` slot and reads `to_read = min(max_len, size - offset)` bytes at file offset `offset`.
- **`read_zip_directory(offset, len)`**:
  - Fails if `zip_directory_used` is already `true`, or `len > budget.zip_directory_bytes` (`1048576`), or `checked_add(offset, len) > size`, or `tail_contains(offset, len)` is `true`.
  - Otherwise sets `zip_directory_used = true` and reads `len` bytes at file offset `offset`.

### 1.3 Rule Evaluation & `match` Semantics (`at: "head"` and `at: "tail"`)

Rules in `rules.json` are evaluated in strictly increasing `order`. The **first** matching rule determines the result. A rule matches when **every** item in its `match` array holds AND its `check` (if non-null) passes (for recognition checks) or executes (for container fact checks).

For each `match` item `{at, offset, hex, mask}` where `n = hex.len() / 2`:
- Let `pattern[0..n]` be the decoded bytes of `hex`, and `mask_bytes[0..n]` be the decoded bytes of `mask` (or `0xFF` for every byte when `mask` is `null`).
- **`at == "head"`**:
  - `offset` is the byte offset forward from the start of the file (`0`).
  - Requires `checked_add(offset, n) <= head.len()`.
  - Slice `s = head[offset .. offset + n]`.
- **`at == "tail"`**:
  - `offset` is the number of bytes **back from EOF** to the **start** of the match (`file_offset = size - offset`).
  - Requires `offset <= tail.len()` AND `n <= offset` (equivalently `checked_sub(tail.len(), offset)` yields `start`, and `checked_add(start, n) <= tail.len()`).
  - Slice `s = tail[tail.len() - offset .. tail.len() - offset + n]`.
  - Example: `dmg` (`koly` + version `4` at 512 bytes before EOF) uses `at: "tail", offset: 512, hex: "6b6f6c7900000004"` (`n = 8`), matching `tail[tail.len() - 512 .. tail.len() - 504]`.
- **Byte comparison**:
  - For every `i` in `0..n`: `(s[i] & mask_bytes[i]) == (pattern[i] & mask_bytes[i])`.

### 1.4 Recognition Checks vs. Container Fact/Payload Checks

| Category | Checks | Pass/Fail & Result Semantics |
| --- | --- | --- |
| **Container fact/payload checks** (`3`) | `cfb_cab_streams`, `pe_overlay`, `zip_central_directory` | **Always confirm** the matched rule (`format`, `container`) once its `match` conditions hold. Never reject the rule. Emit `facts`, `limited`, and (where `formats[].payload_from` names the check) `payload` (falling back to `formats[].payload`, which is `"unknown"`, if `limited == true` or the check is not executed). |
| **Recognition checks** (`17`) | `binary_not_ascii`, `der_nonzero_len`, `ebml_doctype_webm`, `ico_header`, `isobmff_ftyp_brand`, `java_class_version`, `mp3_frame_sync`, `onnx_protobuf`, `pdf_header_scan`, `pfx_asn1`, `safetensors_header`, `sfnt_table_count`, `tar_header_checksum`, `tar_ova_ovf`, `text_utf8`, `tiff_ifd_offset`, `tiff_raw_subtype` | Return **pass (`true`) / fail (`false`)** only. On fail, the rule does not match and evaluation continues to the next rule in `order`. Do not emit `facts` or set `limited`. |

---

## 2. Closed `checks` Registry (20 Checks, Alphabetical)

| `name` | `version` | Kind | Applies To Format(s) |
| --- | ---: | --- | --- |
| `binary_not_ascii` | `2` | Recognition | `3ds`, `abf`, `ape`, `bik`, `blf`, `cram`, `crn`, `dds`, `dicom`, `duckdb`, `eot`, `gen`, `gxt`, `hfv`, `ips`, `kbx`, `lha`, `m2ts`, `mod`, `mrc`, `mwp`, `orc`, `pak`, `pf`, `pkm`, `rfl`, `s3m`, `sg2`, `spd`, `stl`, `tflite`, `ts`, `ubnt`, `yac` |
| `cfb_cab_streams` | `1` | Container fact | `cfb` |
| `der_nonzero_len` | `1` | Recognition | `der` |
| `ebml_doctype_webm` | `1` | Recognition | `webm` |
| `ico_header` | `1` | Recognition | `ico`, `cur` |
| `isobmff_ftyp_brand` | `1` | Recognition | `mov`, `m4a`, `m4b`, `3gp`, `3g2`, `cr3`, `avif`, `heic`, `heif`, `mp4` |
| `java_class_version` | `1` | Recognition | `class` |
| `mp3_frame_sync` | `1` | Recognition | `mp3` |
| `onnx_protobuf` | `1` | Recognition | `onnx` |
| `pdf_header_scan` | `1` | Recognition | `pdf` |
| `pe_overlay` | `1` | Container fact + payload | `pe` |
| `pfx_asn1` | `1` | Recognition | `pfx` |
| `safetensors_header` | `1` | Recognition | `safetensors` |
| `sfnt_table_count` | `1` | Recognition | `ttf`, `otf` |
| `tar_header_checksum` | `1` | Recognition | `tar` |
| `tar_ova_ovf` | `1` | Recognition | `ova` |
| `text_utf8` | `2` | Recognition | `text` |
| `tiff_ifd_offset` | `1` | Recognition | `tiff` |
| `tiff_raw_subtype` | `1` | Recognition | `nef`, `arw`, `dng` |
| `zip_central_directory` | `1` | Container fact + payload | `zip` |

---

## 3. Exact Check Specifications

### 3.1 `binary_not_ascii` (`version: 2`)

- **Kind**: Recognition check (returns pass/fail).
- **Ordering**: Rules using `binary_not_ascii` MUST have lower `order` than `text` (`text_utf8`).
- **ASCII text byte predicate**:
  ```text
  is_ascii_text_byte(b):
      b == 0x09 (TAB)
   || b == 0x0A (LF)
   || b == 0x0D (CR)
   || (0x20 <= b && b <= 0x7E) (SPACE .. '~')
  ```
- **Rule-driven window (`match_end`)** — no per-format lookup table:
  - Every rule using `binary_not_ascii` has non-empty `at == "head"` clauses (including any length-guard clause `{at: "head", offset: min_len - 1, hex: "00", mask: "00"}`).
  - Define `match_end = max over clause in rule.match of (clause.offset + clause.hex.len() / 2)`.
- **Algorithm**:
  1. Require `head.len() >= match_end` (guaranteed once `rule.match` holds); otherwise **Fail**.
  2. Let `scan_end = min(head.len(), max(16, match_end))`.
  3. Scan `head[0 .. scan_end]`:
     - **Pass** iff **at least 1** byte `b` in `head[0 .. scan_end]` satisfies `!is_ascii_text_byte(b)` (i.e. `b` is in `0x00..=0x08`, `0x0B..=0x0C`, `0x0E..=0x1F`, or `0x7F..=0xFF`).
     - **Fail** if every byte in `head[0 .. scan_end]` satisfies `is_ascii_text_byte(b)` (allowing pure ASCII prose, source code, tables, or DNA sequences that accidentally collide with a short/offset ASCII magic to fall through to `text`).

---

### 3.2 `cfb_cab_streams` (`version: 1`)

- **Kind**: Container fact check (`format = "cfb"`, `container = "cfb"`).
- **Payload**: Always `"unknown"`.
- **Facts emitted** (always all 3 keys, unsigned integers):
  - `"cab_bytes"`
  - `"cab_streams"`
  - `"unprobed_candidates"`
- **Constants**:
  - `CFB_MAGIC = D0 CF 11 E0 A1 B1 1A E1` (8 bytes at offset `0`)
  - `CFB_MAX_REG_SECTOR = 0xFFFFFFFA`
  - `CFB_ENDOFCHAIN = 0xFFFFFFFE`
  - `CFB_NOSTREAM = 0xFFFFFFFF`
  - `CFB_MINI_STREAM_CUTOFF = 4096`
  - `CFB_MAX_CANDIDATES = 2`
  - `max_entries = 10000`
- **Algorithm**:
  1. **Header validation** (strictly within `head`):
     - Require `head.len() >= 512` and `head[0..8] == CFB_MAGIC`.
     - `major_version = u16_le(head, 26)`: require `major_version == 3 || major_version == 4`.
     - `byte_order = u16_le(head, 28)`: require `byte_order == 0xFFFE`.
     - `sector_shift = u16_le(head, 30)`:
       - `9` -> `sector_size = 512`, `entries_per_sector = 4`
       - `12` -> `sector_size = 4096`, `entries_per_sector = 32`
       - Any other value -> return `limited = true`, `cab_streams = 0`, `cab_bytes = 0`, `unprobed_candidates = 0`.
     - `first_dir_sector = u32_le(head, 48)`: require `first_dir_sector <= CFB_MAX_REG_SECTOR`.
     - On any failure above: return `limited = true`, `cab_streams = 0`, `cab_bytes = 0`, `unprobed_candidates = 0`.
  2. **Sector addressing in `head`**:
     - `sector_slice_in_head(sector_id)`:
       - Require `sector_id <= CFB_MAX_REG_SECTOR`.
       - `start = checked_mul(checked_add(uint64_t(sector_id), 1), sector_size)`.
       - `end = checked_add(start, sector_size)`.
       - Require `end <= head.len()`. Returns `head[start .. end]`.
  3. **FAT & DIFAT lookup in `head`**:
     - `fat_entries_per_sector = sector_size / 4` (`128` for 512B; `1024` for 4096B).
     - `fat_idx = sector_id / fat_entries_per_sector`, `slot_idx = sector_id % fat_entries_per_sector`.
     - Resolve `fat_sector_id`:
       - If `fat_idx < 109`: `u32_le(head, 76 + fat_idx * 4)`.
       - Else (`fat_idx >= 109`):
         - `entries_per_difat = (sector_size / 4) - 1`.
         - `rem = fat_idx - 109`.
         - `difat_sector = u32_le(head, 68)`, `num_difat = u32_le(head, 72)`.
         - `max_hops = min(max(num_difat, 1), 256)`.
         - Maintain visited set of `difat_sector` values; loop up to `max_hops`:
           - Require `difat_sector <= CFB_MAX_REG_SECTOR` and not previously visited.
           - `difat_slice = sector_slice_in_head(difat_sector)` (if out of `head`, fail lookup).
           - If `rem < entries_per_difat`: return `u32_le(difat_slice, rem * 4)`.
           - `rem -= entries_per_difat`; `difat_sector = u32_le(difat_slice, entries_per_difat * 4)`.
         - If loop finishes without returning -> fail lookup.
     - `fat_slice = sector_slice_in_head(fat_sector_id)` (if out of `head`, fail lookup).
     - Next sector = `u32_le(fat_slice, slot_idx * 4)`.
  4. **Directory chain walk (strictly within `head`)**:
     - `max_dir_sectors = max(ceil_div(max_entries, entries_per_sector) * 4, 4)` (saturated).
     - Initialize `visited_dir_sectors = {}`, `dir_entries = []`, `cur = first_dir_sector`, `chain_limited = false`.
     - For `step` in `0..=max_dir_sectors`:
       - If `cur == CFB_ENDOFCHAIN`: break.
       - If `step == max_dir_sectors` or `cur > CFB_MAX_REG_SECTOR` or `cur` already in `visited_dir_sectors`: set `chain_limited = true`; break.
       - Insert `cur` into `visited_dir_sectors`.
       - `sec = sector_slice_in_head(cur)`: if out of `head`, set `chain_limited = true`; break.
       - Append each 128-byte chunk of `sec` to `dir_entries`; if `dir_entries.len() >= max_entries` before finishing all chunks (or when reaching cap), set `chain_limited = true`; break.
       - Advance `cur = next_fat_sector_in_head(cur)`; if lookup fails, set `chain_limited = true`; break.
     - Require `!dir_entries.is_empty()` and `dir_entries[0][66] == 5` (Root Storage Object). Otherwise return `limited = true`, `cab_streams = 0`, `cab_bytes = 0`, `unprobed_candidates = 0`.
  5. **Root child BST traversal**:
     - `root_child = u32_le(dir_entries[0], 76)`.
     - Initialize `bst_limited = false`, `candidates = []`.
     - If `root_child != CFB_NOSTREAM`:
       - `visited_sids = {0}`, `stack = [root_child]`, `steps = 0`.
       - While `stack` non-empty:
         - Pop `sid`. If `sid == CFB_NOSTREAM`, continue.
         - `steps += 1`; if `steps > max_entries` or `sid >= dir_entries.len()` or `sid` in `visited_sids`: set `bst_limited = true`; break.
         - Insert `sid` into `visited_sids`.
         - Let `entry = dir_entries[sid]`.
         - `left_sid = u32_le(entry, 68)`, `right_sid = u32_le(entry, 72)`.
         - If `right_sid != CFB_NOSTREAM`, push `right_sid`; if `left_sid != CFB_NOSTREAM`, push `left_sid`.
         - If `entry[66] == 2` (Stream Object — **do not inspect stream names**):
           - `start_sector = u32_le(entry, 116)`.
           - `stream_size = (major_version == 3) ? uint64_t(u32_le(entry, 120)) : u64_le(entry, 120)`.
           - If `stream_size >= 4096` (ignore mini-stream entries) AND `start_sector <= CFB_MAX_REG_SECTOR`:
             - Append `{dir_id: sid, start_sector, stream_size}` to `candidates`.
  6. **Candidate selection & `MSCF` probing**:
     - Sort `candidates` by `stream_size` DESC, tie-breaking by `dir_id` ASC.
     - Keep at most the first `2` candidates.
     - Initialize `cab_streams = 0`, `cab_bytes = 0`, `unprobed_candidates = 0`, `overflow_limited = false`.
     - For each candidate:
       - Compute `offset = checked_mul(checked_add(uint64_t(start_sector), 1), uint64_t(sector_size))`. On overflow: `unprobed_candidates += 1`; continue.
       - Read 4 bytes at `offset`:
         1. Try `read_from_head_or_tail(offset, 4)` (uses no `extra_reads`).
         2. Otherwise call `read_extra(offset, 4)`.
       - If 4 bytes could not be read (error or length `< 4`): `unprobed_candidates += 1`.
       - Else if those 4 bytes equal `4D 53 43 46` (`"MSCF"`):
         - `cab_streams += 1`.
         - `cab_bytes = checked_add(cab_bytes, stream_size)` (on overflow: `overflow_limited = true`, `cab_bytes = UINT64_MAX`).
  7. **Result**:
     - `limited = chain_limited || bst_limited || overflow_limited || (unprobed_candidates > 0)`.
     - `payload = "unknown"`.
     - `facts = {"cab_bytes": cab_bytes, "cab_streams": cab_streams, "unprobed_candidates": unprobed_candidates}`.

---

### 3.3 `der_nonzero_len` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `der` (`match`: `head @ 0 == 30 82`, ASN.1 SEQUENCE long-form 2-byte length).
- **Algorithm**:
  1. Require `head.len() >= 4`.
  2. Read `len = u16_be(head, 2)`.
  3. **Pass** iff `len > 0` (rejects `30 82 00 00`).

---

### 3.4 `ebml_doctype_webm` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Ordering**: `webm` rule (`match`: `head @ 0 == 1A 45 DF A3`, `check: "ebml_doctype_webm"`) MUST have lower `order` than the fallback `mkv` rule (`head @ 0 == 1A 45 DF A3`, `check: null`).
- **Algorithm**:
  1. Require `head.len() >= 4` and `head[0..4] == 1A 45 DF A3`.
  2. Let `scan_limit = min(head.len(), 512)`.
  3. If `scan_limit <= 4`, **Fail**.
  4. Scan `i` from `4` through `scan_limit - 3` (inclusive):
     - If `head[i] == 0x42 && head[i + 1] == 0x82`:
       - Let `len_byte = head[i + 2]`.
       - Let `len = ((len_byte & 0x80) != 0) ? (len_byte & 0x7F) : 0`.
       - Let `val_start = i + 3`.
       - If `len > 0` and `val_start + len <= head.len()` (checked against `head.len()`, not `scan_limit`):
         - Slice `val = head[val_start .. val_start + len]`.
         - Require `val` to be valid UTF-8 (RFC 3629), strip leading and trailing `0x00` bytes from `val`, and check whether the remaining bytes equal `"webm"` ASCII case-insensitively (4 bytes where byte `0` is `'w'`/`'W'`, `1` is `'e'`/`'E'`, `2` is `'b'`/`'B'`, `3` is `'m'`/`'M'`).
         - If equal -> **Pass**.
       - **Stop scanning immediately** (only the first `0x42 0x82` element is inspected) and return **Fail**.
  5. If loop completes without finding `0x42 0x82` -> **Fail**.

---

### 3.5 `ico_header` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `ico` (`head @ 0 == 00 00 01 00`) and `cur` (`head @ 0 == 00 00 02 00`).
- **Algorithm**:
  1. Require `head.len() >= 6`.
  2. Read `count = u16_le(head, 4)`.
  3. **Pass** iff `1 <= count && count <= 256`.
- *Note*: If `rules.json` instead unrolls `count in 1..=256` into 9 pure-`match` rules per format (`00 01` at offset `4`, plus 8 bit-test masks `01/01`, `02/02`, ..., `80/80` at offset `4` with `00/ff` at offset `5`), `ico_header` is not referenced by any rule and the behavior is identical.

---

### 3.6 `isobmff_ftyp_brand` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `head @ 4 == 66 74 79 70` (`"ftyp"`).
- **Ordering**: Specific brand rules MUST precede the generic `"mp4"` fallback rule (`mov`, `m4a`, `m4b`, `3gp`, `3g2`, `cr3`, `avif`, `heic`, `heif` before `mp4`), and all `ftyp` rules precede legacy `moov`/`wide`/`free` `mov` rules.
- **Algorithm**:
  1. Require `head.len() >= 8` and `head[4..8] == "ftyp"` (`66 74 79 70`).
  2. Read `box_size = u32_be(head, 0)`.
  3. Extract 4-byte `major_brand`:
     - **If `box_size == 1`** (64-bit extended box size):
       - Require `head.len() >= 20`.
       - Read `large_size = u64_be(head, 8)`.
       - Require `large_size >= 24`.
       - `major_brand = head[16..20]`.
     - **Else (`box_size != 1`)**:
       - Require `box_size >= 16`.
       - Require `head.len() >= 12`.
       - `major_brand = head[8..12]`.
  4. Map `major_brand` (exact 4-byte ASCII match) to canonical format ID:
     - `"qt  "` -> `"mov"`
     - `"M4A "` -> `"m4a"`
     - `"M4B "` -> `"m4b"`
     - `"3gp4"`, `"3gp5"`, `"3gp6"`, `"3gp7"`, `"3gp8"`, `"3gp9"` -> `"3gp"`
     - `"3g2a"`, `"3g2b"`, `"3g2c"` -> `"3g2"`
     - `"crx "` -> `"cr3"`
     - `"avif"`, `"avis"` -> `"avif"`
     - `"heic"`, `"heix"`, `"hevc"`, `"hevx"`, `"heim"`, `"heis"` -> `"heic"`
     - `"mif1"`, `"msf1"`, `"heif"` -> `"heif"`
     - Any other 4 bytes -> `"mp4"`
  5. **Pass** iff the mapped format ID equals the current rule's `format`. (If the rule also includes 32-bit/64-bit brand bytes in `match`, step 4–5 agrees identically.)

---

### 3.7 `java_class_version` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `class` (`head @ 0 == CA FE BA BE`).
- **Ordering**: `class` rule (`check: "java_class_version"`) MUST have lower `order` than the universal Mach-O fallback rule (`macho`, `head @ 0 == CA FE BA BE`, `check: null`).
- **Algorithm**:
  1. Require `head.len() >= 8`.
  2. `minor = u16_be(head, 4)`.
  3. `major = u16_be(head, 6)`.
  4. **Pass** iff `(minor == 0 || minor == 0xFFFF) && (43 <= major && major <= 100)`.

---

### 3.8 `mp3_frame_sync` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Ordering**: Evaluated after `jpeg` (`FF D8 FF`) and disjoint from `aac` (`FF F1`, `FF F9`) via Layer bits.
- **Helper `is_mp3_frame_sync(b0, b1)`**:
  - `b0 == 0xFF`
  - `(b1 & 0xE0) == 0xE0` (11-bit frame sync)
  - `((b1 >> 3) & 0x03) != 0x01` (MPEG Audio version != reserved `01`)
  - `((b1 >> 1) & 0x03) == 0x01` (Layer == `01`, Layer III)
  - (Combined mask form: `b0 == 0xFF && (b1 & 0xE6) == 0xE2 && (b1 & 0x18) != 0x08`.)
- **Algorithm** (handles both ID3v2-tagged MP3 and raw MPEG-1/2 Layer III frames):
  1. **ID3v2 branch**: If `head.len() >= 3` and `head[0..3] == 49 44 33` (`"ID3"`):
     - Require `head.len() >= 10`.
     - Require `head[3] < 0xFF` (major version != `0xFF`).
     - Require synchsafe size MSB clear on all 4 bytes: `head[6] < 0x80 && head[7] < 0x80 && head[8] < 0x80 && head[9] < 0x80`.
     - If all hold -> **Pass** (does not require a frame sync inside `head[10..]`, since ID3v2 tags with artwork may exceed `head`). Otherwise -> **Fail**.
  2. **Raw MPEG L3 branch**: Otherwise, require `head.len() >= 3` and `is_mp3_frame_sync(head[0], head[1])`:
     - `bitrate_idx = (head[2] >> 4) & 0x0F`: require `bitrate_idx != 0x0F`.
     - `sample_rate_idx = (head[2] >> 2) & 0x03`: require `sample_rate_idx != 0x03`.
     - If all hold -> **Pass**, else -> **Fail**.

---

### 3.9 `onnx_protobuf` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `onnx` (`head @ 0 == 08`).
- **Algorithm**:
  1. Require `head.len() >= 16`.
  2. Require `head[0] == 0x08` AND `1 <= head[1] && head[1] <= 20` (ModelProto `ir_version` varint field).
  3. Let `scan = head[0 .. min(head.len(), 4096)]` (explicitly capped at **4096 bytes**, matching `v0.2.1` and `seedarc`).
  4. **Pass** iff `scan` contains at least one of these exact contiguous ASCII byte sequences:
     - `"onnx"` (`6F 6E 6E 78`, 4 bytes)
     - `"pytorch"` (`70 79 74 6F 72 63 68`, 7 bytes)
     - `"tf2onnx"` (`74 66 32 6F 6E 6E 78`, 7 bytes)
     - `"keras2onnx"` (`6B 65 72 61 73 32 6F 6E 6E 78`, 10 bytes)

---

### 3.10 `pdf_header_scan` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Ordering**: Evaluated AFTER fixed-offset signature rules and BEFORE generic `RIFF` fallback and `text` (`text_utf8`).
- **Algorithm**:
  1. Let `scan_limit = min(head.len(), 1024)`.
  2. If `scan_limit < 5`: **Fail**.
  3. **Pass** iff `head[0 .. scan_limit]` contains the contiguous 5-byte sequence `"%PDF-"` (`25 50 44 46 2D`) at any offset `i` with `0 <= i <= scan_limit - 5`.

---

### 3.11 `pe_overlay` (`version: 1`)

- **Kind**: Container fact + payload check (`format = "pe"`, `container = null`, `payload_from = "pe_overlay"`).
- **Match context**: `pe` (`head @ 0 == 4D 5A` `"MZ"` and `(head[3] & 0xFE) == 0x00`, i.e. MS-DOS `e_cblp < 512`). Always confirms `"pe"` once `match` holds.
- **Facts emitted**:
  - When no overlay (`size == max_section_end`) or header/section bounds are invalid (`limited == true` before overlay calculation): **empty object `{}`**.
  - When overlay exists (`size > max_section_end`): emits all 3 keys:
    - `"overlay_format"`: matched format string or `null`
    - `"overlay_offset"`: unsigned integer (`max_section_end`)
    - `"overlay_size"`: unsigned integer (`size - max_section_end`)
- **Algorithm**:
  1. Require `head.len() >= 0x40` and `head[0..2] == 4D 5A` (`"MZ"`). Otherwise return `limited = true`, `payload = "unknown"`, `facts = {}`.
  2. Read `e_lfanew = u32_le(head, 0x3C)`. Require `e_lfanew >= 0x40`.
  3. Compute `pe_offset = uint64_t(e_lfanew)`, `coff_start = checked_add(pe_offset, 4)`, `opt_start = checked_add(pe_offset, 24)`.
  4. Require `opt_start <= head.len()` and `head[pe_offset .. coff_start] == 50 45 00 00` (`"PE\0\0"`).
  5. Read COFF fields:
     - `num_sections = u16_le(head, coff_start + 2)` (file offset `pe_offset + 6`).
     - `size_of_opt = u16_le(head, coff_start + 16)` (file offset `pe_offset + 20`).
  6. Compute section table span:
     - `sections_start = checked_add(opt_start, uint64_t(size_of_opt))`
     - `table_bytes = checked_mul(uint64_t(num_sections), 40)`
     - `sections_end = checked_add(sections_start, table_bytes)`
     - Require no overflow and `sections_end <= head.len()`.
  7. Compute `max_section_end`:
     - If `num_sections == 0`: `max_section_end = sections_start`.
     - Else:
       - Initialize `max_end = sections_end`.
       - For `idx` in `0..num_sections`:
         - Let `sec = head[sections_start + idx * 40 .. sections_start + (idx + 1) * 40]`.
         - `raw_size = u32_le(sec, 16)` (`SizeOfRawData`). If `raw_size == 0` (e.g., `.bss`), skip this section.
         - `raw_ptr = u32_le(sec, 20)` (`PointerToRawData`).
         - `sec_end = checked_add_u32(raw_ptr, raw_size)`: if `u32` addition overflows -> return `limited = true`, `payload = "unknown"`, `facts = {}`.
         - `max_end = max(max_end, uint64_t(sec_end))`.
       - `max_section_end = max_end`.
  8. On any failure in steps 2–7: return `limited = true`, `payload = "unknown"`, `facts = {}`.
  9. Compare total `size` against `max_section_end`:
     - If `size < max_section_end` (truncated PE): return `limited = true`, `payload = "unknown"`, `facts = {}`.
     - If `size == max_section_end` (no overlay): return `limited = false`, `payload = "none"`, `facts = {}`.
     - If `size > max_section_end` (overlay present):
       - `overlay_offset = max_section_end`
       - `overlay_size = size - max_section_end`
       - `payload = "mixed"` (ALWAYS `"mixed"`, independent of `overlay_format` or extra-read status).
       - `probe_len = min(overlay_size, 4096)` (`budget.extra_read_bytes`).
       - Obtain `probe_bytes`:
         1. Try `read_from_head_or_tail(overlay_offset, probe_len)` (uses no `extra_reads`).
         2. Otherwise call `read_extra(overlay_offset, probe_len)` once.
       - If `probe_bytes` succeeded with `probe_bytes.len() == probe_len`:
         - `limited = false`.
         - `overlay_format = probe_overlay(probe_bytes)`: evaluate `rules.json` rules non-recursively over `probe_bytes` as a standalone `head` buffer (with `tail = []`, `size = probe_len`, no `extra_reads`, no `tail` rules, and without executing container fact checks `zip_central_directory` / `pe_overlay` / `cfb_cab_streams`), returning the matched `format` string or `null`.
       - Else (extra read error or short read):
         - `limited = true`, `overlay_format = null`.
       - Emit `facts = {"overlay_format": overlay_format, "overlay_offset": overlay_offset, "overlay_size": overlay_size}`.

---

### 3.12 `pfx_asn1` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `pfx` (`head @ 0 == 30 82` or `30 80`).
- **Ordering**: `pfx` rules MUST have lower `order` than `der` (`30 82`).
- **Algorithm**:
  1. Require `head.len() >= 24` and (`head[0..2] == 30 82` or `head[0..2] == 30 80`).
  2. Let `scan = head[0 .. min(head.len(), 64)]`.
  3. **Pass** iff `scan` contains **both**:
     - `02 01 03` (3 bytes, PKCS#12 `version = 3` INTEGER)
     - `06 09 2A 86 48 86 F7 0D 01 07 01` (11 bytes, PKCS#7 `data` OID `1.2.840.113549.1.7.1`)

---

### 3.13 `safetensors_header` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `safetensors` (`head @ 8 == 7B`, `'{'`).
- **Algorithm**:
  1. Require `head.len() >= 20` and `head[8] == 0x7B` (`'{'`).
  2. Read `meta_len = u64_le(head, 0)`.
  3. Require `2 <= meta_len && meta_len <= 100_000_000`.
  4. Let `check_end = min(head.len(), 8 + meta_len)` (overflow-safe since `meta_len <= 100_000_000`).
  5. Let `json_slice = head[8 .. check_end]`.
  6. **Pass** iff `json_slice` contains at least one of these exact ASCII substrings:
     - `"\"dtype\""` (`22 64 74 79 70 65 22`, 7 bytes)
     - `"\"__metadata__\""` (`22 5F 5F 6D 65 74 61 64 61 74 61 5F 5F 22`, 14 bytes)
     - `"\"shape\""` (`22 73 68 61 70 65 22`, 7 bytes)

---

### 3.14 `sfnt_table_count` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `ttf` (`head @ 0 == 00 01 00 00`) and `otf` (`head @ 0 == 4F 54 54 4F` `"OTTO"`).
- **Ordering**: `mdb` (`00 01 00 00 "Standard Jet DB"`) and `accdb` (`00 01 00 00 "Standard ACE DB"`) MUST have lower `order` than `ttf`.
- **Algorithm**:
  1. Require `head.len() >= 4` and (`is_ttf` or `is_otf`).
  2. If `is_ttf` and `head.len() >= 19` and (`head[4..19] == "Standard Jet DB"` or `head[4..19] == "Standard ACE DB"`): **Fail**.
  3. If `head.len() < 12` (`4 <= head.len() <= 11`): **Pass**.
  4. If `head.len() >= 12`: read `num_tables = u16_be(head, 4)`. **Pass** iff `1 <= num_tables && num_tables <= 200`.

---

### 3.15 `tar_header_checksum` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `tar` (`head @ 257 == "ustar\0"` or `"ustar "`, length guard `offset = 511, hex = "00", mask = "00"`).
- **Ordering**: `ova` (`tar_ova_ovf`) MUST have lower `order` than `tar`.
- **Algorithm** (aligned bit-for-bit with `src/detectors/archives/tar.rs` `check_tar_header`):
  1. Require `head.len() >= 512` and (`head[257..263] == 75 73 74 61 72 00` (`"ustar\0"`) or `head[257..263] == 75 73 74 61 72 20` (`"ustar "`)). Otherwise **Fail**.
  2. Compute unsigned byte sum over `head[0..512]` treating bytes `148..156` as `0x20` (`32`):
     - `sum = sum_{i=0..512} ( (148 <= i && i < 156) ? 0x20u32 : uint32_t(head[i]) )`.
  3. Parse octal checksum from `field = head[148..156]`:
     - Trim leading and trailing ASCII whitespace (`0x20`, `0x09`, `0x0A`, `0x0B`, `0x0C`, `0x0D`), then trim leading and trailing `0x00` bytes, then trim leading and trailing ASCII whitespace again; parse unsigned base-8 integer `expected_chk` (if invalid/empty/overflow, `expected_chk = 0xFFFFFFFF`).
  4. **Pass** whenever step 1 holds (matching `src/detectors/archives/tar.rs`, where `sum == expected_chk` only upgrades `Verification::Signature` to `Verification::Structure` and does not reject `format = "tar"` in `SeedArcResult` — e.g., 512-byte `ustar\0` headers with zeroed checksum bytes confirm `"tar"`).
- *Note*: If `tar` rules in `rules.json` instead omit `check` (pure `match` on `head @ 257` + `offset = 511, mask = "00"`), behavior is identical.

---

### 3.16 `tar_ova_ovf` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `ova` (`head @ 257 == 75 73 74 61 72` `"ustar"`).
- **Ordering**: `ova` MUST have lower `order` than `tar`.
- **Algorithm**:
  1. Require `head.len() >= 262` and `head[257..262] == "ustar"`.
  2. Find the smallest `name_end` in `0..100` where `head[name_end] == 0x00`; if no `0x00` appears in `head[0..100]`, set `name_end = 100`.
  3. **Pass** iff `name_end >= 4` and `head[name_end - 4 .. name_end] == 2E 6F 76 66` (`".ovf"`, case-sensitive).

---

### 3.17 `text_utf8` (`version: 2`)

- **Kind**: Recognition check (returns pass/fail).
- **Ordering**: `text` (`check: "text_utf8"`) MUST be ordered **after** all binary magic rules (including `binary_not_ascii` rules and `pdf_header_scan`).
- **Control-codepoint predicate** (pure integer, NO `char::is_control()`):
  ```text
  is_disallowed_control_cp(cp):
      (cp <= 0x1F || (0x7F <= cp && cp <= 0x9F))
   && cp != 0x09 (TAB)
   && cp != 0x0A (LF)
   && cp != 0x0D (CR)
  ```
- **Algorithm** (evaluates Path A first; if Path A fails, evaluates Path B):

  **Path A — UTF-8 / ASCII (with optional UTF-8 BOM)**:
  1. Require `head.len() >= 1`.
  2. Strip UTF-8 BOM if present: if `head.len() >= 3 && head[0..3] == EF BB BF`, `raw = head[3..]`; else `raw = head`.
  3. Require `raw.len() >= 2`.
  4. Fast starter byte check on `b0 = raw[0]`:
     - Require `b0 == 0x09 || b0 == 0x0A || b0 == 0x0D || (0x20 <= b0 && b0 <= 0x7E) || (0xC2 <= b0 && b0 <= 0xF4)`. Otherwise Path A fails.
  5. Scan `raw` from index `0` up to the first byte `>= 0x80` (if none, `ascii_end = raw.len()`):
     - Let `max_controls = raw.len() / 100` (integer floor division).
     - Maintain `control_count = 0`.
     - For each byte `b` before `ascii_end`:
       - If `b == 0x00` -> Path A fails.
       - If `(b < 0x20 && b != 0x09 && b != 0x0A && b != 0x0D) || b == 0x7F`: `control_count += 1`; if `control_count > max_controls` -> Path A fails.
  6. **Pure ASCII fast path** (`ascii_end == raw.len()`):
     - Since `raw.len() >= 2`, no `0x00` appeared, and `control_count <= raw.len() / 100`, **Pass**.
  7. **Non-ASCII UTF-8 path** (`ascii_end < raw.len()`):
     - If any byte in `raw[ascii_end .. raw.len()]` equals `0x00` -> Path A fails.
     - Validate `raw` as strict RFC 3629 UTF-8 (`0x00..=0x10FFFF` excluding `0xD800..=0xDFFF`, shortest-form encoding only):
       - If all of `raw` is valid UTF-8: `s = raw`.
       - Else if the first invalid byte position `valid_len > 0` starts an incomplete multi-byte UTF-8 sequence truncated at `raw.len()` (`raw.len() - valid_len` is `1..=3` bytes forming a valid prefix of a 2-, 3-, or 4-byte UTF-8 sequence): `s = raw[0 .. valid_len]`.
       - Otherwise -> Path A fails.
     - Require `s.len() >= 2` (byte length of `s`).
     - Decode all Unicode scalar values `cp` in `s`:
       - Increment `total_chars += 1`.
       - If `is_disallowed_control_cp(cp)`: increment `control_count += 1`.
     - If `control_count * 100 <= total_chars` (using `uint64_t` / checked multiply) -> **Pass**. Else Path A fails.

  **Path B — UTF-16 BOM text (evaluated only if Path A fails)**:
  1. Require `head.len() >= 4`.
  2. Check BOM:
     - Little-endian (`is_le = true`): `head[0..2] == FF FE` AND NOT (`head[2] == 0x00 && head[3] == 0x00`, which rejects UTF-32 LE BOM).
     - Big-endian (`is_le = false`): `head[0..2] == FE FF`.
     - Otherwise -> **Fail**.
  3. Slice `payload = head[2 .. min(head.len(), 4098)]`.
  4. Truncate to even byte length: `even_len = payload.len() & ~1`. Require `even_len > 0`.
  5. Trim trailing incomplete high surrogate at boundary: if `even_len >= 4`, read `last_unit = is_le ? u16_le(payload, even_len - 2) : u16_be(payload, even_len - 2)`. If `0xD800 <= last_unit && last_unit <= 0xDBFF`, set `even_len -= 2`.
  6. Decode `even_len / 2` `u16` code units (LE if `is_le`, BE otherwise) strictly as UTF-16:
     - Surrogate pair (`0xD800..=0xDBFF` followed by `0xDC00..=0xDFFF`) -> `cp = 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00)`.
     - Non-surrogate (`0x0000..=0xD7FF` or `0xE000..=0xFFFF`) -> `cp = uint32_t(unit)`.
     - Any remaining unpaired high/low surrogate -> **Fail**.
     - If `cp == 0x0000` (NUL) -> **Fail**.
     - Increment `char_count += 1`.
     - If `is_disallowed_control_cp(cp)`: increment `control_count += 1`.
  7. **Pass** iff `char_count > 0 && control_count * 100 <= char_count`.

---

### 3.18 `tiff_ifd_offset` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `tiff` (`head @ 0 == 49 49 2A 00` or `4D 4D 00 2A`).
- **Ordering**: `cr2` and `tiff_raw_subtype` (`nef`, `arw`, `dng`) MUST have lower `order` than `tiff`.
- **Algorithm**:
  1. Require `head.len() >= 8`.
  2. Determine endianness from `head[0..4]`:
     - `49 49 2A 00` (`"II*\0"`): `ifd = u32_le(head, 4)`
     - `4D 4D 00 2A` (`"MM\0*"`): `ifd = u32_be(head, 4)`
     - Otherwise -> **Fail**.
  3. **Pass** iff `8 <= ifd && ifd <= 0x7FFF_FFFF`.

---

### 3.19 `tiff_raw_subtype` (`version: 1`)

- **Kind**: Recognition check (returns pass/fail).
- **Match context**: `nef`, `arw`, `dng` (`head @ 0 == 49 49 2A 00` or `4D 4D 00 2A`).
- **Ordering**: `cr2` -> `nef` -> `arw` -> `dng` -> `tiff`, strictly in that `order`.
- **Algorithm**:
  1. Require `head.len() >= 12` and (`head[0..4] == 49 49 2A 00` or `head[0..4] == 4D 4D 00 2A`).
  2. Let `scan = head[0 .. min(head.len(), 4096)]` (case-sensitive ASCII substring search).
  3. Depending on the rule's `format`:
     - **`nef`**: **Pass** iff `scan` contains `"NIKON CORPORATION"` (17 bytes).
     - **`arw`**: **Pass** iff `scan` contains `"SONY"` (4 bytes) AND (`"ILCE-"` (5 bytes) OR `"DSC-"` (4 bytes) OR `"SLT-"` (4 bytes)).
     - **`dng`**: **Pass** iff `scan` contains `"Adobe"` (5 bytes) AND `"DNG"` (3 bytes).

---

### 3.20 `zip_central_directory` (`version: 1`)

- **Kind**: Container fact + payload check (`format = "zip"`, `container = "zip"`, `payload_from = "zip_central_directory"`).
- **Match context**: `zip` (`head @ 0 == 50 4B 03 04` `"PK\x03\x04"` or `50 4B 05 06` `"PK\x05\x06"`). Always confirms `"zip"` when matched.
- **Facts emitted** (always all 5 keys):
  - `"compressed_bytes"`
  - `"compressed_entries"`
  - `"entries"`
  - `"stored_bytes"`
  - `"stored_entries"`
  - When `limited == true`: all 5 values MUST be `null` (NO estimates!) and `payload = "unknown"`.
- **Constants**:
  - `EOCD_SIG = 50 4B 05 06` (22-byte fixed header)
  - `ZIP64_LOCATOR_SIG = 50 4B 06 07` (20 bytes)
  - `ZIP64_EOCD_SIG = 50 4B 06 06` (56-byte fixed prefix; body size `>= 44`)
  - `CD_HEADER_SIG = 50 4B 01 02` (46-byte fixed header)
  - `ZIP64_EXTRA_TAG = 0x0001`
  - `max_entries = 10000`
  - `zip_directory_bytes = 1048576`
- **Algorithm**:
  1. **Locate EOCD strictly inside `tail`**:
     - Compute `tail_start = checked_sub(size, tail.len())`. Require `tail.len() >= 22`.
     - Scan `pos` from `tail.len() - 22` down to `0` (selecting the match closest to EOF):
       - Check `tail[pos .. pos + 4] == EOCD_SIG`.
       - Read `comment_len = u16_le(tail, pos + 20)`.
       - Check `checked_add(checked_add(pos, 22), comment_len) == tail.len()`.
       - First matching `pos` wins.
     - If no EOCD found -> return `limited_unknown`.
     - Extract `total_entries = u16_le(tail, pos + 10)`, `cd_size = u32_le(tail, pos + 12)`, `cd_offset = u32_le(tail, pos + 16)`.
     - `eocd_file_offset = checked_add(tail_start, pos)`.
  2. **Resolve ZIP64 EOCD (if any sentinel is set)**:
     - `needs_zip64 = (total_entries == 0xFFFF) || (cd_size == 0xFFFFFFFF) || (cd_offset == 0xFFFFFFFF)`.
     - If `!needs_zip64`:
       - `expected_entries = uint64_t(total_entries)`
       - `cd_size_64 = uint64_t(cd_size)`
       - `cd_offset_64 = uint64_t(cd_offset)`
       - `dir_end_limit = eocd_file_offset`
     - If `needs_zip64`:
       - `loc_start = checked_sub(pos, 20)`. Require `tail[loc_start .. loc_start + 4] == ZIP64_LOCATOR_SIG`.
       - `z64_eocd_offset = u64_le(tail, loc_start + 8)`.
       - `loc_file_offset = checked_add(tail_start, loc_start)`.
       - Require `z64_eocd_offset >= tail_start` (ZIP64 EOCD must reside completely within `tail`).
       - `z64_rel = z64_eocd_offset - tail_start`, `z64_fixed_end = checked_add(z64_rel, 56)`. Require `z64_fixed_end <= loc_start`.
       - Require `tail[z64_rel .. z64_rel + 4] == ZIP64_EOCD_SIG`.
       - `z64_body_size = u64_le(tail, z64_rel + 4)`: require `z64_body_size >= 44`.
       - `z64_record_end = checked_add(checked_add(z64_eocd_offset, 12), z64_body_size)`: require `z64_record_end <= loc_file_offset`.
       - Read `z64_entries = u64_le(tail, z64_rel + 32)`, `z64_cd_size = u64_le(tail, z64_rel + 40)`, `z64_cd_offset = u64_le(tail, z64_rel + 48)`.
       - Cross-check any non-sentinel 16/32-bit EOCD field:
         - If `total_entries != 0xFFFF`: require `z64_entries == uint64_t(total_entries)`.
         - If `cd_size != 0xFFFFFFFF`: require `z64_cd_size == uint64_t(cd_size)`.
         - If `cd_offset != 0xFFFFFFFF`: require `z64_cd_offset == uint64_t(cd_offset)`.
       - Set `expected_entries = z64_entries`, `cd_size_64 = z64_cd_size`, `cd_offset_64 = z64_cd_offset`, `dir_end_limit = z64_eocd_offset`.
  3. **Bounds checks & Central Directory fetch**:
     - Require `expected_entries <= 10000` (`max_entries`).
     - Require `cd_size_64 <= 1048576` (`budget.zip_directory_bytes`).
     - `cd_end = checked_add(cd_offset_64, cd_size_64)`: require `cd_end <= size` AND `cd_end <= dir_end_limit`.
     - If `tail_contains(cd_offset_64, cd_size_64)`:
       - Slice `cd = tail[cd_offset_64 - tail_start .. cd_end - tail_start]` directly (do **not** call `read_zip_directory`).
     - Else:
       - Call `read_zip_directory(cd_offset_64, cd_size_64)` once; require success and `cd.len() == cd_size_64`.
     - On any failure in steps 1–3 -> return `limited_unknown`.
  4. **Sequential Central Directory entry walk**:
     - Initialize `p = 0`, `entries = 0`, `stored_entries = 0`, `stored_bytes = 0`, `compressed_entries = 0`, `compressed_bytes = 0`.
     - While `p < cd.len()`:
       - `fixed_end = checked_add(p, 46)`; require `fixed_end <= cd.len()`.
       - Require `cd[p .. p + 4] == CD_HEADER_SIG`.
       - `entries = checked_add(entries, 1)`; require `entries <= 10000`.
       - Read `method = u16_le(cd, p + 10)`, `comp_32 = u32_le(cd, p + 20)`, `uncomp_32 = u32_le(cd, p + 24)`, `fn_len = u16_le(cd, p + 28)`, `extra_len = u16_le(cd, p + 30)`, `comment_len = u16_le(cd, p + 32)`.
       - `extra_start = checked_add(fixed_end, fn_len)`, `extra_end = checked_add(extra_start, extra_len)`, `next_p = checked_add(extra_end, comment_len)`; require `next_p <= cd.len()`.
       - Resolve `(uncomp_size, comp_size)` from `extra = cd[extra_start .. extra_end]`:
         - `need_u64 = (uncomp_32 == 0xFFFFFFFF)`, `need_c64 = (comp_32 == 0xFFFFFFFF)`.
         - Walk TLV records `[tag: u16_le][data_size: u16_le][data: data_size bytes]` sequentially across `extra`, checking `checked_add(ep + 4, data_size) <= extra.len()`. (If truncated TLV -> return `limited_unknown`.)
         - For `tag == 0x0001`: reject duplicate `0x0001` record (`limited_unknown`); read `uncomp` (`u64_le` at cursor `0`, advance cursor by `8` if `need_u64`, else `uint64_t(uncomp_32)`), then `comp` (`u64_le` at cursor if `need_c64`, else `uint64_t(comp_32)`), checking bounds inside `data`.
         - If `need_u64 || need_c64` and no `0x0001` record was seen -> return `limited_unknown`.
       - Accumulate byte totals (`checked_add`, overflow -> `limited_unknown`):
         - If `method == 0`: `stored_entries += 1`, `stored_bytes += uncomp_size`.
         - Else: `compressed_entries += 1`, `compressed_bytes += comp_size`.
       - `p = next_p`.
     - After loop: require `entries == expected_entries` (mismatch -> `limited_unknown`).
  5. **Byte-based `payload` rule (evaluated strictly in this order)**:
     1. If `limited == true` -> `payload = "unknown"` (and all 5 fact values `null`).
     2. Else if `entries == 0` -> `payload = "none"`.
     3. Else if `stored_bytes == 0 && compressed_entries > 0` -> `payload = "compressed"`.
     4. Else if `compressed_bytes == 0` -> `payload = "none"`.
     5. Else -> `payload = "mixed"`.
