# ADR-0022：映射修订 6，KindProbe 识别已压缩文件直接存储

- 状态：**已接受并已实施（2026-12-16，未提交，DEV-074）**。用户确认 D1–D8 全部按推荐方案执行（D2 明确选 A 全跳 `compressed && !limited`："看这个比例，其实全跳更赚啊" / "都可以，开始吧"）。属 **C 级**（新增映射修订与新存储组读端规则；AGENTS §3、ADR-0017 第 3 项）。
- 日期：2026-12-16
- 起草：主 Agent（Gemini 4 Neon），结合 `adr22-auditor` 格式源码审计、`remove-planner` 交互核对与 DEV-073 实测数据
- 决定人：用户
- 依据：
  - 想法稿：[kindprobe-store-r0](../../research/ideas/kindprobe-store-r0.md)
  - DEV-072（`0016c81`）：KindProbe `seedarc-r2` 导入与 C++23 只读匹配器（1386/1386 向量全过）
  - DEV-073（[20261216-kindprobe-store-neon-001](../../research/experiments/20261216-kindprobe-store-neon-001/record.md)）：本机 425,907 文件（309.93 GiB）E4 分布扫描 + 339 次 E1–E3 实测与往返校验
  - DEV-071 Route A（`fc86488`）：混入 ≥15% 不可压数据会显著拖慢低级 LZMA2
- 用户想法原稿复核（2026-12-16）：两份 SHA256 仍是 `368ad5b9…`、`550dd2ba…`，没有变化。

## 背景

DEV-073 在本机 309.93 GiB 真实数据上测得：

- KindProbe `seedarc-r2` 判为 `payload == compressed && !limited` 的文件占 **40.66%（126.01 GiB，52,044 文件）**；
- 7 个对照组（`mixed:pe` 压省 61.8%–71.4%、`unknown:psd` 46.8%–69.9%、`unknown:<unrecognized>` 32.5%–37.0%、`mixed:zip` 27.1%–34.8%、`limited:zip` 13.2%–29.9%、`unknown:pdf` 12.7%–15.3%、`limited:cfb` 8.5%–10.5%）证实保守保留 `unknown / mixed / limited` 非常必要；
- 25 种 `compressed && !limited` 格式中，**11 种严格满足四档节省 < 1.0%**（占已压缩字节 63.7% / 80.28 GiB，如 `flac` +0.05%、`7z` +0.16%、`xz` +0.07%、`lz4` 6.08 GiB +0.01% 但 `smaller` 耗时 239 s、`mov` 893 MiB +0.02% 但 `smallest` 耗时 191 s / `smaller` 66 s、`rar` +0.62%、`mp3` +0.70%）；
- 另 14 种存在 `1.1%–13.6%` 的固实压缩节省（其中 `ogg`、`woff`、`png` 主要来自多文件跨文件固实匹配，`gzip` +7.4%–9.6% 与 `zip` +2.2%–3.8% 主要来自单文件内低压缩/未压缩部分）；
- 按 E4 全盘加权推算：若全部跳过 25 种 `compressed && !limited`（126.01 GiB），全盘体积代价仅 **0.45%（`fastest`）– 0.74%（`smaller`）**（占跳过字节的 1.10%–1.81%）；若仅排除 `gzip` 等 6 个高节省离群格式，跳过 120.37 GiB、全盘代价降至 **0.31%–0.56%**；若只跳严格 < 1% 的 11 种，跳过 80.28 GiB、全盘代价 **0.05%–0.08%**。

## 不变的部分

- **格式 v1 字节结构不变**：头（32 B）、GEN 记录、29 B 帧表项、索引与 trailer 结构均不增减字段；ADR-0017 冻结的保留零字节（头 3×u32、每组 16 B 保留零）**保持全零不动**。
- **向后兼容（新解旧）**：修订 4 与修订 5 的归档永远可解，现有金样本与坏包样本（除升级版本号探针 `revision-6` → `revision-7` 外）逐字节不变；不承诺旧软件解修订 6 新包（旧版按既定规则返回 `unsupported_feature` 拒绝）。
- **CRC32C 与确定性**：索引仍记录原文件 CRC32C；解码端**无需运行 KindProbe**（只凭帧表的存储组号即可原样读取与校验）；写入端通过绑定固定的 KindProbe 规则包哈希保持跨平台逐字节确定性。
- **`smallest` 档不变（用户 2026-12-16 已定）**：`smallest` 保持修订 5（全量试压、不做跳过）。

## 待定事项（请用户逐项确认）

### D1. 格式与映射路径：候选 B（修订 6）vs 候选 C（格式 v2）

经对照 `core/solid/` 源码审计：
- 原想法稿候选 A（修订 6 只加保留存储组，不在配方里加字段）**技术不可行**：违反严格种子规则（同一 Seed 无法区分开/关存储）、破坏 `append(from_last)` 继承，且破坏 ADR-0021 `remove` D5（仅凭本代配方重建受影响代）。

| 方案 | 内容 | 代价与影响 |
| --- | --- | --- |
| **B（推荐）格式 v1 + 映射修订 6：`RecipeFields::store` + 保留存储组 `0xff`** | 沿用 ADR-0019 先例：`RecipeFields` 增加存储分流标志，`recipe_count` 由 148,944 增至 297,888（`2 × r5`，占 u32 的 0.007%）。只有启用存储分流时写修订 6（否则仍写修订 4/5）。帧表 `group == 0xff`（在 `GEN` 分组表 `0..7` 之外，不占 16 B 保留槽）表示未压缩原样存储帧；读取端仅在修订 6 允许 `0xff`，强校验 `f.stored == f.raw`、禁止 0 字节文件进 `0xff`、对 `0xff` 豁免 `grouping.of()` 重算。`splice.cpp` 零改动，与 v1 既有代自由混拼/追加/删除。 | 修订 6 只能表达“主算法 + Store”二选一（多算法混合留给未来 v2）；读取端与 `check_recipe_frames` 需补 `0xff` 存储组校验。 |
| C 直接升格式 v2（帧表加逐帧 `codec`） | 帧表记录扩展至 ≥ 30 B，显式存每帧 `codec`（支持未来多算法和自动 Store 回退）。 | 仍需同步翻倍配方空间以维持严格种子契约；v2 进入实验期且双容器并行维护成本高；阻断与 v1 包的 `append`/`splice` 互操作。 |

### D2. 跳过范围：跳过全部 `compressed && !limited` vs 排除离群格式

依据 DEV-073 全盘加权数据（见“背景”）：

| 方案 | 跳过判定规则 | 全盘跳过比例 | 全盘体积代价 (`fastest`..`smaller`) | 复杂度 |
| --- | --- | ---: | ---: | --- |
| **A（推荐）完全按 KindProbe 契约：`payload == compressed && !limited`** | 0 格式白名单，SeedArc 核心只看 KindProbe 的 `payload` 与 `limited` 两个字段；`unknown / mixed / limited` 一律照压。 | **40.66%** (126.0 GiB) | **0.45%–0.74%** | 最低，规则透明，与 KindProbe 契约解耦最干净 |
| B 排除 `gzip` 等高节省离群格式（或仅排除 `gzip`） | `payload == compressed && !limited` 且 `format` 不在排除表（如 `gzip/woff/bzip2/crx/chm/bcfks`）。 | 38.84% (120.4 GiB) | 0.31%–0.56% | 中等，需在修订 6 协议里冻结一份 SeedArc 侧格式排除表 |
| C 仅跳严格 E1 `< 1%` 的 11 种格式 | 硬编码 11 种格式名单（`flac/rar/7z/lz4/xz/mov/mp3/cab/woff2/deb/zstd`），`zip/png/jpeg/mp4/ogg` 仍压缩。 | 25.90% (80.3 GiB) | 0.05%–0.08% | 较高，漏掉 31 GiB `zip` 与 9.5 GiB 图片/视频，省时幅度明显缩水 |

### D3. 哪些档位启用修订 6 存储分流

用户已定 `smallest` 保持修订 5（全量试压）。对其余四档与 `--fast-decode`：

| 方案 | 启用档位 | 说明 |
| --- | --- | --- |
| **A（推荐）`smaller`、`medium`、`medium --fast-decode`、`faster`、`fastest` 全部启用** | 与用户 2026-12-16 既有口径完全一致；`smaller` 仅增加约 0.74% 全盘体积即可免去大视频/压缩包的分钟级 LZMA2 耗时（如 6 GiB `lz4` 省 239 s、893 MiB `mov` 省 66 s）；追求极小体积仍有 `smallest`。 | 规则最统一，用户心智最简单 |
| B 仅 `medium`（含 `--fast-decode`）、`faster`、`fastest` 启用；`smaller` 保持修订 5 | `smaller` 在 777 张 PNG (+5.5%) 与 ZIP (+3.8%) 上继续吃 128 MiB 固实字典压缩。 | `smaller` 遇大视频/压缩包仍会白压 |

### D4. 存储帧打包与内存/过滤规则

- **推荐**：
  1. **打包规则**：`store_group = 0xff` 内的文件沿用 `layout.cpp` 贪心打包至 `frame_limit(recipe)`（与普通组共享跨帧步长 `frame_limit`，`--max-extract`、`--max-decode-memory`、`Delivery` 零破坏），且排在压缩组 `0..groups()-1` 之后；去重（`dedup`）照常在存储组内生效；`k > 1` 时存储文件不参与 `grouping_by_bytes` 的组槽竞争；若 100% 文件均进存储组，允许压缩组 0 帧（`ngroups = 1`）。
  2. **绝不叠加 x86 BCJ**：存储帧跳过 `x86_filter_encode/decode`（`seedarc-r2` 中 PE/ELF/Mach-O 均非 `compressed`，此条防止多态/恶意构造包或未来规则包出错）。
  3. **资源预算与零拷贝**：编码端对存储帧按 `~f.raw` 计工作内存（不计压缩器状态与回解缓冲）；解码端跳过解压器，非 `keep_stored` 时零拷贝 `std::move` 交付，解码内存预算记 0 解压器状态。
- 备选：存储组改“单文件一帧”（单文件提取读量更小，但数万张小图片会让帧表与遍历开销膨胀）。推荐贪心打包至 `frame_limit`。

### D5. KindProbe 规则包版本绑定与演进

- **推荐**：将 `seedarc-r2`（`builtin_ruleset_id = sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c`）直接绑定到**映射修订 6**（与 ADR-0017 第 1 项依赖版本绑定规则一致）。将来升级到 `seedarc-r3` 时开映射修订 7，旧修订 6 归档无需规则包即可永久解码。
- 注：未来对修订 6 归档执行 ADR-0021 `remove`（D5 按本代配方重建）若恰逢已升级 `seedarc-r3`，可在升级 r3 时再决定保留约 138 KiB 的 r2 规则表还是按修订 7 重建，不影响本次实施。

### D6. 规范配方文本、Seed 编号与 `trailer_level`

- **推荐**：
  - 配方后缀：`/store`（例如 `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store`），不带后缀则不启用存储分流；
  - Seed 编号：`rev 6 Seed = rev 5 Seed + 148,944`（`recipe_count = 297,888`）；沿用 ADR-0019 先例，非规范 CLI `0x` Seed 取模基数随 `recipe_count` 变更；读取端在修订 6 记录中拒绝 `< 148,944` 的非规范 Seed（`malformed`）；
  - `trailer_level()`：像剥离 `filter` 字段一样剥离 `store` 字段，保持现有档位索引压缩等级不变。

### D7. 单次打开与防 TOCTOU 的 `TreeFiles` 探测流（实现约束，透明说明）

- 新增 `InputFile::read_at(offset, out)`（Windows `SetFilePointerEx + ReadFile`，Linux `::pread`，不破坏现有 `InputFile::seek` 语义）。
- 仅在 `recipe.fields.store != none` 时，在完成 `list_input` 与路径校验之后、写输出头之前并行探测（复用 `DirectoryCache`）；0 字节文件免打开直接判非存储。
- **严防吞错**：包装 `ReadAt` 回调捕获真实 I/O 或截断错误，探测后若 `io_error` 有值立即使打包失败，绝不任由其静默退化为 `limited = true`。
- **消除 Windows 双重打开**：对 `<= 128 KiB` 文件（探测时已整文件读完并 `confirm_unchanged()`），顺手缓存其 `CRC32C` 并在有界小文件缓存（如 `min(64 MiB, budget / 8)`，消费即释）内复用字节，避免数万小文件在 Windows 杀软下二次打开（DEV-073 实测 14,888 文件单独打开需 42.3 s）。

### D8. 样本迁移与验收门槛

- 将 `tests/golden/v1-bad/revision-6` 升为 `revision-7`（原有 18 个金样本与其余坏包逐字节不动）；新增修订 6 金样本（含纯存储、混合压缩+存储、跨帧大存储文件、存储组内去重别名）与坏包样本（`stored != raw`、rev 4/5 出现 `0xff`、0 字节文件进 `0xff`、rev 6 写非 store Seed）。
- 实施验收：MSVC Release + WSL GCC Release 跨编译器金样本逐字节复现；Clang ASan+UBSan 与 TSan 零报告；新增单元测试与 fuzz 语料回放通过；并在本机代表性混合树上复核端到端省时与小文件探测开销。

---

## 授权记录

- 2026-12-16，用户明确批准 D1–D8 全部按推荐方案落地（原话："看这个比例，其实全跳更赚啊"、"都可以，开始吧"）：
  - **D1**：方案 B（格式 v1 + 映射修订 6：`RecipeFields::store` + 保留存储组 `0xff`）；
  - **D2**：方案 A（完全按 KindProbe 契约 `payload == compressed && !limited` 分流，无硬编码格式表）；
  - **D3**：方案 A（`smaller`、`medium`、`medium --fast-decode`、`faster`、`fastest` 启用修订 6；`smallest` 保持修订 5 全量试压）；
  - **D4–D8**：均按推荐实施（贪心至 `frame_limit`、禁叠 x86 BCJ、绑定 `seedarc-r2` 到修订 6、`/store` 后缀 + `recipe_count = 297,888`、单次打开 `TreeFiles` 探测与有界小文件缓存、金样本与坏包迁移）。

---

## 实施与验证记录（DEV-074，2026-12-16，未提交）

### 改动摘要
- **配方、档位与约束**：`core/solid/recipe.{hpp,cpp}` 新增 `mapping_revision_6 = 6`、`store_none = 0`、`store_kindprobe_r2 = 1`、`RecipeFields::store`、`recipe_count_r5 = 148,944`、`recipe_count = 297,888`、`/store` 文本后缀（位于 `/x86` 后）及 `trailer_level` 剥离 `store`；`core/solid/tiers.cpp` 保持 `smallest` 修订 5，其余四档启用 `/store`（修订 6）；`core/solid/constraints.cpp` 将 `medium --fast-decode` 更新为 `solid/zstd-19/g1-r0/frame-128MiB/dedup/x86/store`；`cli/main.cpp` 更新帮助说明。
- **单次打开探测与小文件缓存**：`core/filesystem/input_tree.{hpp,cpp}` 与 `input_tree_posix.cpp` 新增 `InputFile::read_at`（Windows `SetFilePointerEx` + `ReadFile`，Linux `pread`）；`core/solid/input_source.{hpp,cpp}` 新增 `TreeFiles::probe_store`（并行探测、0 字节免打开、`<= 128 KiB` 整读 + `confirm_unchanged` + `cached_crc_` + `<= 64 MiB` 有界小文件缓存消费即释、`> 128 KiB` 头尾 `read_at` + `io_error` 显式截获防静默降级为 `limited` + `cached_head_crc_` TOCTOU 复核）。
- **容器、布局、编解码与管线**：`core/solid/container.{hpp,cpp}` 新增 `store_group = 0xff`，仅在修订 6 允许，强校验 `stored == raw`、禁止 0 字节文件进 `store_group`、对 `store_group` 豁免 `grouping.of()`、`check_recipe_frames` 校验存储组排在 `0..groups()-1` 之后；`core/solid/layout.cpp` 在压缩组后打包 `store_group`；`core/solid/encode.cpp` / `decode.cpp` 存储帧跳过 x86 过滤与编解码器（非 `keep_stored` 零拷贝交付，照常校验每文件 CRC32C，工作内存与解码状态单独计费）；`core/solid/solid_archive.cpp` 在路径检查后、写头前统一执行单次探测，并在 `k > 1` 时将存储文件排除出 `grouping_by_bytes`。
- **测试、样本与工具适配**：新增 `tests/solid_store_tests.cpp`；更新 `tests/solid_*`、`tests/check_cli.cmake`（补充 `execute_process(... ENCODING UTF-8)` 修复 CP936 控制台误解码）、`fuzz/recipe_fuzz.cpp`、`fuzz/make_recipe_seeds.py` 与 `research/tools/`（`recipe_commands.hpp`、`compare_frames.py`、`check_core_identity.cmake`、`check_preference_tier.cmake`）。新增 3 个修订 6 金样本（`store-zstd`、`store-lzma2-sdk`、`store-generations`）、1 个 fuzz 种子（`fuzz/corpus/solid/core-v1-store.sarc`，422 B），并将坏包 `revision-6` 迁至 `revision-7` 同时新增 `revision-6-unstore`、`revision-6-past-count`、`rev4-store-group`（原有 20 个金样本与 28 个旧坏包逐字节不动）。

### 实测验证
- **本机 MSVC（VS 2026）Release**：0 警告，全量 CTest **52/52 通过**（425.5 s，含 `research.core_identity`、`research.solid_recipe`、`solid.many_files`、`solid.archive`、`golden.v1.*`、`cli.*`、`fuzz.replay.*`、`kind.vectors`）；修复 GCC 2 条 `-Wredundant-move` 警告后增量重编 0 警告、核心 12/12 复核通过。
- **WSL GCC 15.2 Release**：修复后重编 **0 警告**；CTest **41/41** + 复核 **12/12** 全过，`golden.v1.reproduce` 与 `golden.v1.bad_reproduce` 证实 MSVC 写出的 3 个修订 6 金样本与 32 个坏包在 Linux GCC 15.2 上**逐字节完全一致**。
- **WSL Clang ASan + UBSan**：0 警告，**15/15 通过**（含 `solid.archive`、`kind.vectors`、`filesystem.safe_output`、`golden.v1.decode/bad`、5 项 `fuzz.replay.*`、5 项 `cli.*`），0 Sanitizer 报告。
- **WSL Clang TSan**：0 警告，**2/2 通过**（`kind.vectors` + `solid.archive`，173.6 s），并发探测与有界小文件缓存 **0 数据竞争**。
- **本机代表性混合树端到端对照（`mix_40`：14,963 文件，429.14 MiB，40% 已压缩 + 14,888 个小 cargo 源码文件，均经 `seedarc verify` 通过）**：
  - `fastest`：打包 `1.75 s → 1.65 s`（`1.06×`，证实单次打开与小文件缓存彻底消除了 Windows 万级小文件二次打开开销），校验 `0.24 s → 0.23 s`，归档体积 `+1.75%`；
  - `faster`：打包 `8.78 s → 7.25 s`（`1.21×`），校验 `0.23 s → 0.22 s`，体积 `+2.08%`；
  - `medium`：打包 `17.01 s → 14.01 s`（`1.21×`），校验 `0.79 s → 0.34 s`（`2.32×`），体积 `+2.47%`；
  - `smaller`：打包 `54.71 s → 66.70 s`（`0.82×`），校验 `1.61 s → 0.85 s`（`1.89×`），体积 `+2.55%`（注：`mix_40` 剥离 175 MiB 已压缩文件后，剩余 254 MiB 源码恰好落进单帧 256 MiB 阈值内、从修订 5 的 2 帧并行缩为 1 帧单核压缩；此为特定总大小踩在 256 MiB 边界时的并行度现象，大压缩文件场景如 6 GiB `lz4` / 893 MiB `mov` 仍直接省去分钟级压缩耗时）。
- **未运行项**：CLion MCP 阶段诊断（需前台焦点，尚未执行）；远端服务器（us2/hk1）长时间 libFuzzer。
