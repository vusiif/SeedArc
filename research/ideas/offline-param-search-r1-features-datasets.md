# 离线参数搜索前置盘点：零额外开销特征清单与研究数据集缺口（offline-param-search-r1-features-datasets）

- 日期：2026-12-15
- 执行：搜索 Agent（Gemini 4 Neon），任务 DEV-071，分支 `param-search`
- 状态：**纯只读源码与清单盘点，未改 `core/`，未碰任何留出集（`holdout-r1/r2/r3`、`g5-holdout-r1`、`b2r5-corpus-r2` test）**。
- 关联：[offline-param-search-r0](offline-param-search-r0.md) §3、§6；[offline-param-search-r1-params](offline-param-search-r1-params.md)。

## 1. 打包管线实查：哪些特征真正“零额外开销”

逐行核查 `core/solid/solid_archive.cpp`、`core/solid/layout.cpp`、`core/solid/encode.cpp` 与 `core/codec/x86_filter.hpp` 后，**修正 [r0 §6.3](offline-param-search-r0.md) 中的两处粗略假设**：
1. 现有管线里的 `x86` 可执行判定（`x86_filter_applies`，读前 4 KiB）位于 `encode.cpp:209-214` 的逐帧编码内部——**发生在选定配方并写出 GEN 记录之后**，选种前并不免费可得。
2. 现有 `dedup` 阶段（`layout.cpp:94-171`）**并不对全部文件算哈希**，只对“同组内存在相同非空大小”的文件算 **CRC32C** 并逐字节比较 `same()`，且当前发生在选定 `recipe` 与 `grouping_of()` 之后。

因此，选种前可用的确定性廉价特征必须按真实 I/O 成本分成三层：

### Tier 0：严格零额外读盘（`list_input` 已免费产出，耗时 ~0 ms）

数据来源：`solid_archive.cpp:346-378` 枚举出的规范相对路径 `path`、字节数 `size` 与空目录列表。完全不读取任何文件内容，跨平台 100% 确定性（不使用 mtime）：

| 特征组 | 具体统计量（确定性计算） | 对时间–体积选种的预期作用 |
| --- | --- | --- |
| **规模与切分压力** | `total_bytes`、`file_count`、`empty_file_count`、`max_file_bytes`、大小分位（p50 / p90）、超过 16 / 32 / 64 MiB 的大文件字节占比 | 决定总帧数、并行度与跨帧切分比例（ADR-0019 跨帧文件不走 x86 过滤） |
| **目录结构** | 路径深度均值 / 最大值、`dir1` / `dir2` 字节集中度（复用 `recipe.hpp:123` `group_key`） | 判断是否为多项目 / 多版本源码树，评估分组或帧边界敏感度 |
| **扩展名类别字节占比** | 按固定小写扩展名表统计字节占比：源码/纯文本、可执行/目标二进制、已压缩媒体/归档/安装包（`.jpg/.png/.mp4/.zip/.7z/.zst/.gz/.pdf/.whl/.jar/.apk` 等）、ZIP 容器文档（`.docx/.xlsx/.pptx`）、其他/无扩展名 | 快速区分可压文本、二进制与已压缩媒体；局限在于无扩展名或伪装后缀 |
| **同大小重复上界** | `dup_size_candidate_bytes / total_bytes`（复用 `layout.cpp:97-102` 的同大小计数逻辑） | 不读盘即给出整文件去重率的严格上界 |

### Tier 1a：零额外读盘但需微调管线顺序（借道 `dedup`）

- **前提**：当默认开 `dedup` 且候选只在同一分组规则（如现行五档全部为 `g1-r0` 单组）内选种时，将 `layout.cpp:97-170` 的“同大小 CRC32C + `same()`”前置到选种之前。
- **所得特征**：**真实整文件去重率**（`dedup_saved_bytes / total_bytes`）与**去重后净字节数**（`unique_bytes`）。
- **成本**：**0 额外读盘**（后续 `encode_one` 通过 `crc_known` 照旧复用已算 CRC32C，不重复读盘）。

### Tier 1b：有界内容探测（少量额外读盘，需实测 Windows/Linux 延迟）

仅靠扩展名无法识别“无扩展名可执行文件”或“96% 已压缩内容的 `.exe` 安装包”（如 `holdout-r3` image 池的教训）。若 Tier 0 + 1a 不足，可采用**确定性有界前 4 KiB 探测**（例如按 `(size 降序, path 升序)` 扫描至多前 $K$ 个 `size >= 4 KiB` 文件，如 $K=512$ 或覆盖总字节 90%，读盘上限 $\le 2$ MiB，避开海量小文件在 NTFS 上逐个 `open()` 的元数据抖动）：

| 特征 | 规则 | 预期作用 |
| --- | --- | --- |
| **精确 x86 魔数占比** | 直接复用 `codec::x86_filter_applies`（前 4 KiB 判 PE/ELF/Mach-O x86） | 识别未加壳 x86 比例 |
| **魔数已压缩格式占比** | 检查前 16 字节常见已压缩魔数（ZIP/PK、PNG、JPEG、MP4/ftyp、PDF、GZIP、ZSTD、7z、XZ、WebP、FLAC、MP3/ID3 等） | 不依赖扩展名识别不可压文件 |
| **文本 vs 二进制占比** | 沿用 `codec-capabilities-r0` 规则（前 4 KiB 无 NUL 且可打印字节 $\ge 95\%$） | 区分源码/文本与二进制（服务于 `lc/lp/pb` 与 `medium`/`faster` 拐点） |
| **高熵 / 一阶字节熵占比** | 基于前 4 KiB 256-bin 字节直方图算确定性整点/定点香农熵，统计高熵文件（如 $> 7.5$ bit/byte）字节占比 | **直接预警不可压内容**（包括已加壳/内嵌压缩流的安装包，规避慢编码器在不可压数据上空耗时间） |

> **第二轮特征消融原则**：先测 **Tier 0** 单独能追回多少时间–体积余量，再分别叠加 **Tier 1a** 与 **Tier 1b**；只有在增量收益跨过门槛且探测本身耗时可忽略时，才引入 Tier 1b。

---

## 2. 非留出研究数据集现状盘点

严格排除全部留出集（`holdout-r1`、`holdout-r2`、`holdout-r3`、`g5-holdout-r1`）及已评过的 `b2r5-corpus-r2/test`。

### 2.1 现有可用研究池总览

| 数据集 / 池 | 规模（文件 / 字节） | 主要内容类型 | 重复率 | 存放与上传边界 |
| --- | ---: | --- | ---: | --- |
| `dev040` / `cargo`（来自 `dup-local-dev-r1`） | 14,888 / 268.4 MB | Rust 源码（多版本 crate） | 13.1% | **已在印度 `~/seedarc-data/dev040`**；不对外分发 |
| `dev040` / `rustup`（来自 `dup-local-dev-r1`） | 283 / 257.3 MB | Rust 工具链（大二进制、`.rlib`/`.pdb`，含 ~35 MB PE-x64） | 6.3% | **已在印度 `~/seedarc-data/dev040`**；不对外分发 |
| `dev040` / `npm`（来自 `dup-local-dev-r1`） | 1,087 / 19.0 MB | JS 源码与包 | 10.1% | **已在印度 `~/seedarc-data/dev040`**；不对外分发 |
| `dev040` / `linux-src`（来自 `append-r1` dev） | 3,625 / 50.3 MB | Linux 6.12 C 源码 | 0% | **已在印度 `~/seedarc-data/dev040`**；公开 GPL-2.0 |
| `dev040` / `native-bin`（来自 `append-r1` dev） | 63 / 67.1 MB | MSVC / MSYS2 原生二进制 | 0% | **已在印度 `~/seedarc-data/dev040`**；不对外分发 |
| `dev040` / `silesia`（来自 `append-r1` dev） | 5 / 74.4 MB | Silesia dev 5 文件（综合基准） | 0% | **已在印度 `~/seedarc-data/dev040`**；公开 |
| `dev040` / `wiki-text`（来自 `append-r1` dev） | 50 / 50.0 MB | enwik8 前 50 段（1 MB 切段 XML） | 0% | **已在印度 `~/seedarc-data/dev040`**；公开 CC BY-SA |
| 确定性合成 `hard`（见 `sevenzip-levels-r1.md`） | 可按需切片 / 约 519 MB | 固定种子伪随机 + `zstd -3` 压缩流切片（不可压缩） | 0% | **任意服务器现场生成，零上传流量** |
| `bin-local-dev-r1`（`image` + `object`） | 752 / 451.1 MB | 未加壳 x86 PE/ELF（268.4 MB）+ `.lib/.a/.rlib/.obj`（182.7 MB） | 2.3% | **仅限本机，不得上传服务器**（第三方程序文件） |
| `append-linux-large-dev-r2` / `solid-linux-dev-r1` / `bounded-expand-dev-r1` | 最高 30,134 / 536.9 MB | 更大规模的 Linux 6.12 源码 + enwik8/Silesia 文本 | 0% | 公开许可，与留出集内容不相交 |
| `solid-mixed-version-dev-r1`（v0 / v1） | 7,993 / 236.9 MB | Linux 6.12 → 6.12.5 真实补丁（127 修改 / 7,866 不变）+ 文本 | 跨版本高重复 | 公开许可 |
| `b2r5-corpus-r2` **dev 划分** | 约 2,434 唯一内容 | CMake 文档、Python 标准库、CMake/包配置 | 0% | 仅限本机（`test` 划分已用过，禁调参） |

### 2.2 关键类别缺口（面向第二轮学习式选种）

1. **缺口 1（最关键）：已压缩媒体 / 已压缩办公文档 / 加壳安装包比例梯度**
   - `dup-local-dev-r1` 与 `append-r1` 在建库时均**主动排除了 `.gz/.zip/.png/.jpg` 等已压缩格式**；现有 `dev040` 全部偏可压缩开发者数据。
   - 对“用较短时间打出较小包”而言，**不可压占比是影响时间–体积拐点的最大变量之一**（`tiers.cpp` 已记录 `zstd-17` 在不可压数据上比 `zstd-15` 慢 7.6 倍；`lzma2-9e` 在高不可压混合树上也会白耗时间）。
   - **低成本补齐**：第二轮在服务器上可直接把确定性生成的 `hard` 池（压缩流 + 随机流）作为不可压池，与 `dev040` 按 0% / 25% / 50% / 75% / 100% 混合，零上传成本即可覆盖不可压维度；后续如需真实媒体/PDF/Office 样本，可再选公开许可语料补充。
2. **缺口 2：服务器端的纯未加壳 x86 二进制样本偏少**
   - `dev040` 中 `rustup`（257 MB）仅含约 35 MB PE-x64，`native-bin` 仅 67 MB；体量充足的 `bin-local-dev-r1`（451 MB）受限只能本机使用。
   - **补齐思路**：如第一轮显示二进制类存在明显余量，可在服务器上直接采集开源许可的 Linux ELF（如 Ubuntu 公开仓库未剥离/未压缩二进制，固定清单与哈希，且与留出集彻底隔离）。
3. **缺口 3：高重复率场景（30%–80%）与自然小文本/JSON/日志**
   - `dev040` 最高重复率仅 `cargo` 的 13.1%；纯文本目前只有人为 1 MB 切段的 `wiki-text`，缺少大量小文件文本/JSON/日志/CSV 树（影响小文件 I/O、帧边界及 `lc/lp/pb` 表现）。
   - **补齐思路**：高重复可用多版本公开源码（如 `solid-mixed-version-dev-r1`）按比例混合；日志/JSON 可选公开数据集或固定脚本从公开文档抽取。
4. **缺口 4（用户 2026-12-15 明确提出）：中文文档与非 ASCII 语料代表性**
   - 现有公开文本池只有英文 `enwik8`（`wiki-text`）与英文源码；但 UTF-8 中文为 3 字节定长结构（首字节集中于 `0xE4–0xE9`），在词典匹配长度、Zstd/LZMA2 拐点以及 LZMA2 `(lc, lp, pb)` 上与 1 字节 ASCII 英文存在显著差异。
   - **用户选定收集策略（2026-12-15）**：
     - 因本机上传服务器太慢，**服务器端训练语料改为从 GitHub 等公开源直接在服务器拉取**（逐次经用户确认并记录来源、许可与 SHA256），显式纳入**中文公开池**（如开源中文技术文档仓库 `mdn/translated-content` `zh-cn` / `python-docs-zh-cn`、中文维基百科公开切片、开源中文 JSON/纯文本/教材 PDF 等）。
     - 已退役的本机 `holdout-r1/r2/r3` 用户确认可用于本机参考（不上传服务器、须明确披露、绝不再作为留出集），适合作为“公开中文语料学出的规则在真实本机文档上是否漂移”的本机核对，正式验收仍需新建独立留出集 `holdout-r4`。

## 3. 路线 A 必测项锁定（用户 2026-12-15 明确强调）

- **不可压反转边界（必测）**：
  - 背景：第一轮 `ops-headroom`（全为可压 `dev040`）显示 `lzma2-1/3/5-sdk` 在 `rustup` / `mix-bin` / `silesia` 上大幅支配现行 `faster`（`zstd-15`），但历史上 `zstd-17` 曾在不可压池上退化 7.6 倍。
  - 路线 A 必须构造不可压占比梯度（例如 `hard` / 已压缩媒体占比 `0% / 15% / 30% / 50% / 75% / 100%` 混入二进制、源码与中文树），在印度同机实测 `zstd-{3,9,12,15}` 与 `lzma2-{1,3,5,7,9,9e}-sdk`（及路线 B 筛出的候选）的体积与墙钟曲线，**精确定位“低级 LZMA2-SDK 被 Zstd 反超”的不可压占比临界点 $p^*$**，并验证廉价特征（Tier 0 已压缩扩展名占比 / Tier 1b 前 4 KiB 魔数与字节熵）能否稳定判别 $p > p^*$，避免媒体和加壳安装包目录踩坑。


