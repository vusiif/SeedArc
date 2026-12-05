# 把固实配方从研究工具搬进 core 的计划

- 状态：**§9 的 5 件事用户已全部定下（2026-12-02）。P0.5 删除已做（用户看过 §9.2 清单后同意），未提交**：MSVC / GCC 全量构建 0 warning；us2 上 GCC 14 CTest 31/31、ASan+UBSan 30/30、append4 参考哈希不变、`g5_study` 通过（见 STATUS）。P0.5 已提交（341f0cd）。**P1 已做并提交（7e86ace）**：固实帧移到 `core/codec/solid.*`、LZMA SDK 进 libseedarc；us2 上 CTest 31/31、ASan+UBSan 30/30、研究工具参考哈希不变、fuzz 构建与冒烟通过（见 STATUS）。**P2 已做并提交（6051a87，2026-12-03）**：`core/solid/` 与 `solid_archive.hpp`；边写边验因安全输出的限制提前到 P2。§7 字节一致在 MSVC（小样本）、GCC 15（小样本）、GCC 14 与 Clang 20 ASan+UBSan（us2，`research.core_identity` 全部三段）通过；us2 上 GCC 14 全量 CTest 32/33（唯一失败是测试脚本作用域错误，已修后复验通过）、ASan 报告 0、TSan 报告 0（见 STATUS）。Clang 只在 sanitizer 构建上验过。**P3 已做并提交（d45468d，2026-12-03）**：`extract_archive`、CLI 四个命令、`solid` fuzz 目标；MSVC / GCC 15 构建 0 warning、短测试全过；us2 上 GCC 14 全量 CTest 39/39、ASan+UBSan 产品测试 25/25、TSan 3/3、`solid` fuzz 600 s 冒烟无产物（见 STATUS）。**P4 已做并提交（d1042ce，收窄范围）**：研究工具的配方映射与档表改用 core，`recipe-pack` 自己的写入路径保留（理由见 §9.4）；MSVC / GCC 15 构建 0 warning、短测试全过；us2 上 GCC 14 全量 CTest 39/39、参考哈希不变、ASan+UBSan 研究测试 13/13 报告 0（见 STATUS）。
- 日期：2026-12-02
- 起草：主 Agent（Claude）
- 来由：用户 2026-12-02 同意的顺序：T2 验证（DEV-070）→ 把研究工具搬进 core（同时洗掉工程开销）→ 在 core 上做 E2、T4 → 留出集 → 冻结格式。
- 相关：[ADR-0013 修订 1](decisions/0013-preference-tiers.md#修订-12026-12-02五档与新档名)（五档与新档名）、[preference-search-r1](../research/ideas/preference-search-r1.md)、[T3 记录](../research/experiments/20261202-t3-fastest-main-001/record.md)（开销在哪）、[architecture.md](architecture.md)、[archive-format.md](archive-format.md)。

## 1. 目标与不做的

**目标**：普通用户能用 `seedarc` 按偏好档压缩一棵目录树、校验、整树解压；用的是研究工具里已经测过的固实配方，字节与研究工具相同；代码满足 core 的要求：
- 核心库不依赖 Qt；
- 第三方 C API 只在 `core/codec/`；
- 检查过的算术、资源上限、安全输出；
- 失败不留半成品。

**完成的样子**：

- `seedarc compress DIR -o OUT --tier medium`（或 `--recipe 配方文本`）打出的包，与研究工具 `recipe-pack seed` 同一配方打出的包**逐字节相同**；
- 在 MSVC、GCC、Clang 上都与参考哈希一致；
- `seedarc verify OUT` 不需要源目录也能校验整包；
- `seedarc extract OUT -o NEW_DIR` 把整树安全写出；
- ASan + UBSan、TSan、fuzz 都有证据。

**不做的（这一轮）**：

- 不冻结格式。core 打出的包仍是实验格式，见 §4。
- 不搬研究工具里只为测量存在的东西：g5、`codec-probe`、`dup-probe`、`cut-probe`、`drift-probe`、`plan search`、卷（volumes）、`peek` / `partial`、`trailer-fault` 等。
- 不读旧的研究格式（v4、带 plan 的 seed-solid、显式 plan）：它们从没对外承诺过。core 只读写"配方"这一种（研究工具的 revision 5 + 映射修订 3；2026-12-04 起 core 与研究工具一起改为映射修订 4，见 [ADR-0015](decisions/0015-dense-seed-mapping.md)）。
- 不做"要求解压快"等约束规则（T4 时再做），不做"存还是压"分类器（等 KindProbe），不做 GUI。
- 不引进新依赖。

## 2. 现状

| 部分 | 现在在哪 | 说明 |
| --- | --- | --- |
| 配方文本、映射修订 3、种子编码 | `research/tools/solid_plan.hpp`（292 行） | 纯计算，无 I/O |
| 偏好档表 | `research/tools/preference_tiers.hpp`（39 行） | 旧三档名 |
| 切帧、dedup、并行编码、按序写出 | `append4_encode.hpp`（841 行）、`stream_pack.hpp`（364 行） | 流式；`--jobs auto` 的预算算法（ADR-0009） |
| 容器读写、trailer | `append4_container.hpp`（1 074 行） | 同时支持 v4 / rev 5 / 卷等多种研究格式 |
| 解码 | `append4_decode.hpp`（315 行） | |
| 单文件提取 | `bounded_extract.hpp`（355 行） | 已用 core 的 `safe_output` |
| 追加、合并 | `append4_commands.hpp`、`recipe_commands.hpp` | 第二批再搬 |
| Zstd 固实、LZMA SDK、liblzma | `core/codec/dictionary.*`、`core/codec/lzma_sdk.*` | 已在 codec 边界内，但挂在 `codec::research` 命名空间、单独的研究目标里 |
| 目录枚举、Unicode 路径规则、安全输出 | `core/filesystem/` | M2 / M3 已验收，Windows 和 POSIX 两套 |
| 现在的产品格式 | `core/store_archive.cpp` 等 | M3 的实验容器 `.sarc`：按块压缩，不固实 |

研究工具**没有整树解压**；它的 `verify` 要拿源目录逐字节比对，不能单独校验一个包。这两样要在 core 里新写。

### 2.1 研究工具的上限，产品不能照搬（重要）

写这份计划时核对代码发现，研究工具有三条为实验设的上限（`study_common.hpp`、`append4_encode.hpp`）：

| 上限 | 研究工具的行为 | 对产品的影响 |
| --- | --- | --- |
| 单个文件大于帧上限 | 直接报错 "file exceeds the requested solid frame limit" | 常规、较快、最快三档的帧都是 32 MiB：**任何一个超过 32 MiB 的文件都会让整次压缩失败**。视频、镜像、安装包都会碰到 |
| 整棵树合计 1 GiB | 超出就报错 | 普通用户的目录很容易超过 |
| 20 万个文件 | 超出就报错 | 大的源码树、node_modules 会碰到 |

dev 树最大的文件只有 14 MB、合计 545 MB，所以以前的实验一次也没碰到这些上限。五档的实测结论也只覆盖这类数据。

- 后两条是资源上限，产品里要改成"可配置、默认够大、超出时明确报资源错误"（archive-format.md 的要求），不改格式。
- **第一条是格式问题**（已定：v1 切成几段、每段一帧，见 §9 第 5 条；以下是当初的分析）：大文件要么拆成多帧（索引里一个文件对应多个块），要么单独成帧、允许超过帧上限，要么按别的规则处理。研究容器里条目已经有"块列表"字段（旧的分块设计留下的），能不能直接用要读代码确认。这会改变"同一配方 → 同一字节"的切帧规则，必须在冻结格式前定，并补测含大文件的数据（见 §9 第 5 条）。
- A 段照搬时先保持研究工具的行为（超出就明确报错），保证字节一致；大文件的处理放进 B 段的格式修订。

## 3. 做法：分两段，先逐字节照搬，再改

为了让"搬对了"可以被证明，搬和改分开：

- **A 段（只搬，不改字节）**：core 的实现与研究工具逐字节相同，用现有的参考哈希证明。
- **B 段（再改）**：所有会改字节的变化（预发布标记、trailer 级别）集中成一次带版本号的格式修订，配新的金样本。

不改字节的提速（§6 的前三项）放在 A 段之后、B 段之前，每一步都要重新对一遍参考哈希。

### 3.1 模块划分

按现有 core 的平铺风格，不新造框架：

| 新位置 | 来自 | 内容 |
| --- | --- | --- |
| `core/codec/`（升格，不再是 research） | `dictionary.*` 中的固实 Zstd、`lzma_sdk.*` | 帧编码 / 解码：Zstd 固实帧、LZMA2（liblzma 与 SDK）。仍是第三方 API 的唯一边界 |
| `core/solid/recipe.*` | `solid_plan.hpp` | 配方文本的解析与规范写法、映射修订 3、种子编码 |
| `core/solid/tiers.*` | `preference_tiers.hpp` | 五档表，新名（ADR-0013 修订 1）；唯一定义偏好档的地方 |
| `core/solid/layout.*` | `append4_encode.hpp` 的 layout | 切帧、CRC32C、dedup |
| `core/solid/encode.*` | `append4_encode.hpp`、`stream_pack.hpp` | 并行编码、按序写出、`--jobs auto` 的预算 |
| `core/solid/container.*` | `append4_container.hpp` 中 rev 5 的部分 | 头、索引、trailer 的读写与检查 |
| `core/solid/decode.*` | `append4_decode.hpp` | 按帧解码、校验 |
| `core/include/seedarc/solid_archive.hpp` | 新 | 对外接口，见 §3.2 |

研究工具这边：A 段完成、字节核对通过以后，研究工具的 `recipe-pack`、`describe`、`verify`、`extract` 改为调用 core，只留一份实现；各种 probe 留在研究工具里。这样以后就不会有两份代码各改各的。`g5_study.cpp` 不动（AGENTS 约定）。

### 3.2 对外接口（草案）

与现有 `store_archive.hpp` 同一风格：`std::expected`、无异常、`std::stop_token` 可取消。

```cpp
namespace seedarc::experimental {
struct PackOptions {
    std::string recipe;                  // 规范配方文本；或者由档名展开
    std::optional<unsigned> jobs;        // 不设则按 ADR-0009 自动算
    std::optional<std::uint64_t> memory_budget;
    ArchiveLimits limits{};
};
std::expected<PackSummary, Error> pack_tree(const fs::path &input, const fs::path &output,
                                            const PackOptions &, std::stop_token = {});
std::expected<ArchiveDescription, Error> describe_archive(const fs::path &archive);
std::expected<VerifySummary, Error> verify_archive(const fs::path &archive, std::stop_token = {});
std::expected<ExtractSummary, Error> extract_archive(const fs::path &archive, const fs::path &new_dir,
                                                     std::stop_token = {});
std::optional<std::string_view> tier_recipe(std::string_view tier_name); // 五档
}
```

运行方式（`jobs`、内存预算）不改变字节，不进种子（ADR-0013）。

### 3.3 CLI（第一批）

```text
seedarc compress DIR -o OUT [--tier smallest|smaller|medium|faster|fastest | --recipe RECIPE]
                            [--jobs N|auto] [--memory-budget B]
seedarc describe ARCHIVE        # JSON：配方、帧数、文件数、大小
seedarc verify ARCHIVE          # 不需要源目录
seedarc extract ARCHIVE -o NEW_DIR
```

- 不写 `--tier` 也不写 `--recipe` 时，用常规档 `medium`。
- 旧档名报错（退出码 2），并提示新名，不写任何文件。
- 现有的 `--codec store|zstd|lzma2`（M3 格式）删掉，默认输出名用 `.sarc`（§9 第 1、2 条，已定）。

## 4. 格式：先标成实验，不冻结

- A 段：包的字节与研究工具完全相同，头里已有的版本字段照旧。core 的读取端**只接受** rev 5 + 映射修订 3 的配方包，其他版本明确拒绝，报"不支持的格式版本"，而不是"尽力而为"地去解。
- B 段：一次格式修订，内容是：
  1. **预发布标记**：头里加一位"实验格式，不承诺兼容"。读取端看到这一位才接受，并在 `describe` 里显示；
  2. **trailer 压缩级别**：最快档用 zstd-19 压 trailer 太重（T3：写索引和 trailer 占 11%）。候选是按档取级别，或固定成较低级别，在印度量过再定；
  3. **大于帧上限的文件**和**可配置的资源上限**（§2.1）；
  4. 修订号加一，配新的金样本，写 ADR。
- 正式冻结在 E2、T4、留出集都在 core 上做完之后，另写 ADR，属 C 级。

### 4.1 P6 方案（2026-12-04，主Agent/Claude 起草；**用户 2026-12-04 全部按推荐确认**：方案 "Approve"、空目录 "Record them"、修改时间 "mtime only"、大文件真实数据 "Music/Desktop/Downloads"）

已定的不再问：大文件用做法 A（§9 第 5 条）；边写边验不可关（§9 第 3 条）；扩展名 `.sarc`；格式仍是实验格式，不冻结。

| # | 项 | 推荐做法 | 改字节 | 谁定 |
| --- | --- | --- | --- | --- |
| 1 | 魔数与版本 | 产品格式换成自己的魔数（`SEEDARC1` / 尾 `SARCEND1`），格式版本 1，头里一位"实验格式"；读取端只认这一种，研究格式 `SADXR004` 一律拒绝。研究工具的 `.sadx` 不动 | 是 | 推荐 |
| 2 | 大于帧上限的文件 | 先收掉当前帧，按帧上限切段、每段一帧、只装这个文件。条目加"跨帧数"（u32，普通文件为 1）；读取端检查这些帧只属于这一个文件、各帧原文长度之和等于文件大小。读文件改为按区间读，内存上限不变 | 是 | 已定（A），字段是推荐 |
| 3 | trailer 压缩级别 | 印度对每档量 zstd 3 / 9 / 19 的时间和 trailer 大小，再定"按档取级别"还是"一个固定级别"；级别写进头，读取端不依赖它 | 是 | 由实测定 |
| 4 | 资源上限 | 整树 1 GiB 上限取消（逐帧处理，总量只做 checked arithmetic）；文件数默认上限放宽到 200 万（受 trailer 原文 256 MiB 约束），CLI 加 `--max-files`；超出报资源错误，不写半成品 | 否 | 推荐 |
| 5 | 空目录 | 加目录条目（只有路径），解压时创建；顺带让"只含空目录的树"也能打包 | 是 | 用户定：记录 |
| 6 | 修改时间 / 权限 | 只记文件 mtime（纳秒，8 字节），解压时恢复；权限位不记（Windows / Linux 语义不同） | 是 | 用户定：只记 mtime |
| 7 | 按内容放帧边界（DEV-070） | **不放进 P6**：它只改编码端怎么切，不改读取端，格式冻结前随时可以作为配方修订加入；先做完大文件 | 否（格式） | 推荐 |
| 8 | `research.core_identity` | core 换格式后不再和研究工具逐字节相同，改为比较"解开后的文件内容 + 每帧原文"相同，另加新格式的金样本哈希 | — | 推荐 |

测试：新金样本（五档 × dev 子集，MSVC 与 us2 GCC / Clang 相同）、含大文件的往返（合成：刚好等于帧上限、上限 + 1、几个上限、全零与随机）、负面（跨帧数伪造、段帧混入别的文件、长度和不符）、fuzz 读取端改到新格式并沿用语料、ASan / UBSan / TSan、印度五档复测。真实大文件数据：用户定用 Music / Desktop / Downloads（同日已允许作测试数据），先只看元数据挑出大于 32 MiB 的文件，只在本机用、不上传，记录只写类别、大小和数量。

**进度（2026-12-04）**：第 1、2、4、5、6、8 项已在 libseedarc 实现，见 [ADR-0014](decisions/0014-format-version-1.md)；第 3 项暂把级别 19 写进头，等印度实测。第 8 项实际做法是比较 GEN 记录和全部帧的字节（`research/tools/compare_frames.py`），比"解开后的内容"更严。本机已完成：MSVC 全量 CTest，合成的切段与负面测试，fuzz 语料，以及真实大文件往返（三类数据、三档，全部一致）。远端（2026-12-04）：印度五档 × 3 轮通过，core 的 GEN 和帧与研究工具相同、三轮字节相同，时间比与 P5 相当；us2 GCC 全量 CTest 和切段树的跨平台哈希通过，ASan 查出一处测试自身的越界读、`solid.archive` 超时，两处测试已改，sanitizer 待重跑。第 3 项的测量已有（级别 3 / 9 / 19 的大小与时间），待用户定。数字和细节见 [STATUS](../STATUS.md) 的 P6 条。

## 5. 安全与资源（照 AGENTS 底线，不因"照搬"放松）

- 读取端把归档当作不可信输入：长度、偏移、帧数、文件数都要做 checked arithmetic 并设上限；解码内存按帧的声明大小限额。这些检查研究工具里大多已有，搬的时候逐项对照 [archive-format.md §4](archive-format.md#4-解析器的检查顺序) 再审一遍。
- 解压只经过 core 的 `safe_output`：限定根目录、Unicode 路径规则、不覆盖已有文件、失败清理。
- 写包仍是"写到临时文件 → 校验 → 改名"；失败不留半成品。
- 输入枚举改用 core 的 `input_tree`（已处理符号链接、重解析点、读取期间文件变化）。前提是它的遍历顺序与研究工具相同（路径的 UTF-8 字节序）；不同的话，以字节核对为准修到相同。

## 6. 洗掉最快档的工程开销（T3 实测：一次 4.96 s，压缩只占 14.5%）

| 开销 | 占比 | 做法 | 改字节吗 |
| --- | ---: | --- | --- |
| 写完后整包读回校验 | 31% | 改成边写边验：每帧编码后立刻解码比对原文（数据还在内存里），与其他帧的编码并行；写完只核对文件长度和 trailer。整包读回留给 `verify` 命令 | 不改 |
| 列目录 | 19% | 一次遍历同时取路径、大小、类型，不重复 stat；必要时并行 stat | 不改（顺序必须不变） |
| 串行 CRC32C + dedup | 17% | 先按大小分桶，只对大小撞上的文件算内容比较；CRC32C 在编码 worker 里并行算 | 不改 |
| 写索引和 trailer | 11% | trailer 级别，见 §4 B 段 | **改** |

- 边写边验对所有档都开，不能关（§9 第 3 条，用户已定）。它不能削弱"写出的包可以被解开"的保证：每帧解码用的是读取端同一套代码，最后再做一次轻量的整体结构检查。
- 每一步都要先过字节核对，再上印度测时间；时间结论只认印度 Release 实测（AGENTS"性能"底线）。
- 预计三项不改字节的合起来能省三到四成。这只是估算，以实测为准。

### 6.1 P5 实测与做法（2026-12-04；分阶段计时在本机 MSVC Release，只作定位；时间结论见文末印度实测）

上表是研究工具的数。core 的开销在别处：P2 已把整包读回换成边写边验，但 core 自己多了逐级重开目录链。在 core 上分阶段计时（dev 树 520 MB、16 258 个文件，最快档，热缓存，16 线程），一次 4.6 s 的分布是：

| 阶段 | 时间 | 说明 |
| --- | ---: | --- |
| 列目录 | 0.53 s | Windows 每个文件单独打开一次取元数据，约占 0.37 s；Linux 用 `fstatat`，不打开 |
| 排帧（CRC32C + 去重） | 3.0 s | 串行把每个文件整读一遍算 CRC，再串行逐对比较 3 218 对重复文件 |
| 编码 + 边写边验 | 0.65 s | |
| 写索引和 trailer + 结构复查 | 0.28 s | trailer 级别属 B 段，留给 P6 |
| 提交（按 CRC32C 重读） | 0.08 s | |

做了的两项（都不改字节）：

1. **CRC32C 和去重**：只有"开了去重、非空、且同组里有别的文件和它一样大"的文件才在排帧前读，其余文件的 CRC32C 由编码 worker 在拼帧时顺手算；提前读的部分并行；逐字节比较按"同组、同大小、同 CRC32C"分类并行，每一类里先到者为本、后到者逐个与本比较，结果与按归档顺序串行比较相同。dev 树上只需提前读 10 593 个文件、106 MB（原来全部 520 MB）。排帧 3.0 → 0.65 s。
2. **目录链缓存**：每个读取者借一个 `DirectoryCache`，记住上一个文件的目录链（最多 16 层，更深的用完即关），同目录的下一个文件只再开文件本身；打开后照旧核对身份、大小、修改时间。缓存数不超过同时读取的线程数，Linux 上最多约 256 个目录描述符，远低于默认 1 024 的软上限。单线程时打开文件原占 2.3 s（3 万次），16 线程时各线程合计 7.5 s（争用）。

结果：最快档 16 线程 4.6 → 2.3 s（第 1 项）→ 2.0 s（第 2 项）；`--jobs 1` 时第 2 项单独把 6.3 s 降到 4.75 s。五档在 dev 树上与研究工具逐字节相同。没做：Windows 列目录时逐个打开文件（只影响 Windows，正式计时在 Linux）；trailer 级别（改格式，P6）。

印度 Release 实测（任务 `20261204T140048Z-ebbbb7c3`：GCC 14 固定工具链，EPYC 7K62 4 核，dev "all" 树，五档 × 3 轮，core 与研究工具交替先后）：30 个包全部与 MSVC 哈希逐字节相同，0 失败，第 1 轮 `verify` 通过。

| 档 | core 平均 | 研究工具平均 | core / 研究工具 | 峰值 RSS（core） |
| --- | ---: | ---: | ---: | ---: |
| 最快 | 2.86 s | 5.27 s | 0.543 | 0.46 GB |
| 较快 | 40.08 s | 43.55 s | 0.920 | 0.70 GB |
| 常规 | 74.67 s | 80.90 s | 0.923 | 1.20 GB |
| 较小 | 129.19 s | 133.47 s | 0.968 | 3.41 GB |
| 最小 | 271.48 s | 275.24 s | 0.986 | 3.43 GB |

读法：省下的是压缩以外的固定开销（约 2.4–6 s），所以快档受益最大，慢档几乎全是压缩本身。峰值内存与研究工具持平。us2 任务 `20261204T140029Z-667b8e28`：GCC 14 全量 CTest 39/39、参考哈希全同；ASan+UBSan 26/26、TSan 3/3，报告都是 0。P5 验收通过。

## 7. 测试与验收

| 层 | 内容 |
| --- | --- |
| 字节一致 | 研究工具已有的 MSVC 参考哈希（`check_bounded_solid`、SDK 11 包）在 core 上全部复现；五档各打一包，与研究工具同配方的包相同；Linux GCC / Clang 由 us2 核对 |
| 往返 | 空目录、空文件、大量小文件、非 ASCII 路径、高熵数据、重复文件（dedup）、刚好等于帧上限的文件、超过帧上限的文件（应明确报错） |
| 负面 | 截断、坏长度、坏偏移、帧数 / 文件数超限、坏 trailer、未知版本、旧研究格式，都要明确拒绝、不写出 |
| 档 | 五档配方写死；旧名拒绝并提示新名；运行方式不改变字节 |
| 动态分析 | ASan + UBSan 全量 CTest；TSan 跑多 worker 打包和边写边验；fuzz 目标改为 core 的读取端，语料沿用 `research/tools/fuzz-corpus/append4/` 中的 rev 5 部分 |
| 性能 | 印度 Release，五档各 3 轮，对照研究工具的 DEV-068 / 069 数字 |
| IDE | 阶段验收前做一次 CLion 诊断（`errorsOnly=false`）；MCP 连不上时如实记录 |

## 8. 分步

| 步 | 内容 | 验收 | 依赖 |
| --- | --- | --- | --- |
| P0 | 用户定 §9 的待定事项 | 记进 STATUS / ADR | — |
| P0.5 | 删除 M3 与建在它上面的早期种子研究（§9.1） | 0 warning；剩余 CTest 全过；append4 参考哈希不变；`g5_study` 照常构建 | P0 |
| P1 | codec 升格：固实 Zstd、LZMA SDK、liblzma 帧接口从 `codec::research` 移进正式 codec 边界 | 现有测试全过；研究工具字节不变 | — |
| P2 | 照搬 rev 5 配方路径进 `core/solid/`，加 `solid_archive.hpp` | §7 字节一致全部通过 | P1 |
| P3 | CLI：`compress`（`--tier` / `--recipe`）、`describe`、`verify`（新写，不要源目录）、`extract`（新写，整树，经 `safe_output`） | 往返、负面、档测试；ASan + UBSan | P2 |
| P4 | 研究工具的配方映射与档表改用 core（收窄，见 §9.4） | 研究工具的 CTest 与参考哈希不变 | P2 |
| P5 | §6 前三项提速 | 每项先过字节核对，再印度实测 | P3 |
| P6 | B 段格式修订（预发布标记、trailer 级别、大文件的存法、可配置的资源上限） | 新金样本、ADR、fuzz；含大文件的往返与实测 | P5，§9 第 5 条 |
| P7 | 第二批：追加、合并、单文件提取（2026-12-05 已实现，未提交，见 [ADR-0016](decisions/0016-appended-generations.md)） | 搬研究工具对应测试 | P6 |

之后才是 E2、T4、留出集、冻结格式，那些各有计划，不在本文。

规模：要搬的研究代码约 3 200 行（不含测试），其中约一半是容器读写与检查。P2 到 P3 是主要工作量。

## 9. 待用户定的事

1. **M3 的 `.sarc` 格式：已定（用户 2026-12-02），直接删除。**用户原话：".sarc只是早期测试产物，现在没有用了，因为那个阶段我们的思路和现在完全不同，所以可以直接删掉，然后把.sarc留出来现在用"。这是用户明确授权的兼容性变更（AGENTS C 级），不保留读取。删除的连带范围和时机见 §9.1。
2. **文件扩展名：已定，`.sarc`**（同上）。新格式的魔数与 M3 不同，偶尔遇到旧的 `.sarc` 文件，读取端会按"不支持的格式"明确拒绝，不会误读。研究工具的 `.sadx` 不变，只用于研究。
3. **边写边验：已定（用户 2026-12-02），所有档都验，不提供跳过的选项。**用户原话："不省，所有档都验，作为一个压缩软件，安全性还是很重要的，不能为了任何东西，牺牲安全性"。P5 实测边写边验的代价只用来优化它本身，不作为取消它的理由。
4. **研究工具改调 core（P4）：已定（用户 2026-12-02："可以，改调 core，只留一份"）。**core 版与研究工具逐字节一致后，研究工具的 `recipe-pack`、`describe`、`verify`、`extract` 改为调用 core，原来那份实现删掉；各种 probe 留在研究工具里。之后的实验记录要写明所用的 core 提交。
   - **范围收窄（用户 2026-12-03 选 "Mapping and tiers only"）**：动手时发现 ecipe-pack 的写入路径（ppend4_encode、容器、流式写出）同时被 append、pack、分卷和各 probe 共用，改调 core 删不掉研究代码，还会改掉研究测试和 16 个脚本读的测量 JSON。所以 P4 只做：配方的文本 / 种子 / 合法性和五档表只在 core 定义，研究工具转调（solid_plan.hpp、ecipe_commands.hpp，删 preference_tiers.hpp）；研究工具的档名改为新五档，旧名报错并给新名。ecipe-pack、describe、erify、xtract 仍用研究工具自己的实现，esearch.core_identity 继续证明两边写出的字节相同；E2、T4、留出集改在 core 的 CLI 上跑。
5. **大于帧上限的文件：已定（用户 2026-12-02），v1 用做法 A。**用户原话："这一个版本先做A，C的话其实也是一种解法，但感觉可能得留到下一个大版本，也就是v2.0了，因为改动太大了，需要重新设计一套工具。测试数据的话，E盘有很多"。
   - **A（v1）**：遇到大于帧上限的文件，先收掉当前帧，把它按帧上限切成几段，每段单独一帧，下一个文件再开新帧。内存上限不变，规则确定，只存不压的文件同样适用，每段照常边写边验。代价是同一文件各段之间不能互相引用。
   - **B 不采用**：大文件独占一帧、允许超过上限，内存跟着文件大小走，违反资源上限的底线。
   - **C 留到 v2.0**：大文件流式压缩、不整帧放进内存。要重新设计编码、边写边验和解码，改动太大。
   - A 会改变切帧规则和包的字节，写成 ADR，放进 P6 的格式修订，和 DEV-070 的"按内容放帧边界"一起考虑。研究容器条目里已有的"块列表"字段能否直接表示"一个文件分在几帧"，P2 时读代码确认。
     - **P2 读代码的结论（2026-12-03）**：不能。块列表只属于 v4 的分块模式（每块 64 KiB、各自压缩）；rev 5 固实模式的条目只有"帧号 + 帧内偏移 + 大小 + CRC"一组，trailer 里没有块列表字段。一个文件跨几帧要在 P6 给条目加字段（或另记分段表），属于格式修订。
   - **测试数据**：用户说 E 盘有很多。到 P6 时先列出 E 盘的候选（要含视频、镜像、安装包这类大文件），由用户选定；数据是用户的个人文件，**默认只在本机使用**，要不要上传到服务器、用多大的磁盘预算（印度任务默认 2 GiB 装不下），到时另行请示。E2、T4、留出集的数据也必须包含大文件。

### 9.1 删除 M3 的连带范围（已定，用户 2026-12-02）

用户原话："可以，一起删掉，斩草要除根，尽早把陈旧的东西删掉有利于后续开发，当断则断，毕竟我们还处在Alpha阶段，完全没有人用过我的工具打过包"。所以下面第 2 项也删；时机改为尽早，见第 4 项。

M3 的代码和别的东西缠在一起，不能整块删：

1. **删**：M3 容器本身：
   - `core/store_archive.*`、`core/archive_index.*`、`archive_plan.hpp`；
   - `archive.hpp` 里的头编码 / 解码；
   - CLI 的 `--codec` 路径；
   - `tests/fixtures/m3/` 和 M3 的测试（`store_*`、`index_tests`、`archive_tests`、`m3_compatibility_tests`）；
   - fuzz 的 `header`、`archive` 两个目标及语料。
2. **也删（已定）**：建在 M3 容器上的早期种子研究：
   - `core/seed/`（`strategy.hpp` 直接引用了 `store_archive.hpp`）；
   - 研究工具 `seed_archive`、`seed_plan`、`seed_scope_*`，以及 `append_study`；
   - 对应测试。

   这些都是 11 月中旬 B2 阶段的实验，思路已被固实配方取代；Git 历史里都在。`research/experiments/*/source/` 下的源码快照是实验证据，**不删**（research 归档规则）。
3. **留**：别的模块也在用的零件：
   - CRC32C、`ArchiveLimits` 这类上限结构（`safe_output`、`input_tree` 和研究工具 append4 都在用）；
   - `core/filesystem/`、`core/codec/` 全部；
   - `archive_path`、Unicode 规则。

   `g5_study.cpp` 按约定不能改，它只用到 CRC32C 和 codec，所以 CRC32C 留在原来的头文件名下，g5 不受影响。
4. **时机：尽早，作为搬迁的第一步（P0.5）**。删完到 P3 之间，CLI 暂时没有 `compress`；还在 Alpha、没有用户，用户已接受。删的时候：
   - 先列出要删的文件和 CTest 项清单，再删；
   - 删后 MSVC 全量构建 0 warning、剩余 CTest 全过，研究工具 append4 的参考哈希不变，`g5_study` 照常构建；
   - 同步把 ADR-0001 至 0003 标成"已被取代"，architecture.md、archive-format.md、testing.md 里提到 M3 的地方随之更新。

### 9.2 P0.5 的删除清单（2026-12-02 核对代码与 CMake 后列出，等用户过目）

**整个删除**

| 区域 | 文件 | CTest 项 / 目标 |
| --- | --- | --- |
| core：M3 容器 | `store_archive.cpp`、`include/seedarc/store_archive.hpp`、`archive_index.cpp`、`include/seedarc/archive_index.hpp`、`archive_plan.hpp` | — |
| core：早期种子研究 | `core/seed/` 全部 10 个文件 | 库 `seedarc_seed_study` |
| tests：M3 | `store_archive_tests.cpp`、`store_acceptance_tests.cpp`、`store_memory_test.cpp`、`m3_compatibility_tests.cpp`、`index_tests.cpp`、`fixtures/m3/`（4 个文件） | `archive.store_round_trip`、`archive.store_acceptance`、`archive.store_bounded_memory`、`codec.zstd_bounded_memory`、`codec.lzma2_bounded_memory`、`archive.m3_compatibility`、`index.boundaries` |
| tests：早期种子研究 | `seed_strategy_tests.cpp`、`seed_file_override_tests.cpp`、`seed_path_override_tests.cpp`、`seed_archive_tests.cpp`、`seed_adaptive_tests.cpp` | `seed.candidate_plans`、`seed.file_rank_overrides`、`seed.path_rank_overrides`、`seed.archive_integration`、`seed.adaptive_file` |
| CLI 测试：M3 的打包路径 | `check_cli.cmake` 中对应的分支 | `cli.round_trip`、`cli.codec_round_trip`、`cli.compress_usage`、`cli.extract_usage`、`cli.verify_usage`、`cli.verify_missing`、`cli.codec_usage`、`cli.posix_refusals`（P3 按新格式重写） |
| fuzz：M3 | `header_fuzz.cpp`、`archive_fuzz.cpp`、`make_corpus.py`、`corpus/header/`、`corpus/archive/` | `fuzz.replay.header`、`fuzz.replay.archive` 及对应的 libFuzzer 目标 |
| 研究工具：早期 | `seed_plan.cpp`、`seed_scope_plan.cpp`、`seed_scope_contract.cpp`、`seed_archive.cpp`（B2 种子研究）、`append_study.cpp` 与 `check_append.cmake`（追加研究 v3）、`dict_study.cpp`（DEV-013，读 M3 包） | 目标同名；`research.append_study` |

**删一部分、留一部分**

| 文件 | 删 | 留 |
| --- | --- | --- |
| `core/archive.cpp`、`include/seedarc/archive.hpp` | M3 的 96 字节头、`ArchiveHeader`、`BlockDescriptor`、`encode_header` / `decode_header` / `validate_header` / `validate_block_layout` | `crc32c` / `Crc32c`（安全输出、研究工具、`g5_study` 都在用）；`ArchiveLimits` 中 `input_tree` 用到的上限 |
| `archive_index.hpp` 中的 `archive_path_less` | — | 挪到 `archive_path.hpp`：`input_tree` 用它给输入排序 |
| `tests/archive_tests.cpp` | 头部的边界测试 | CRC32C 的测试向量（改名为 `crc32c_tests.cpp` 或并进 `core_tests`） |
| `tests/codec_tests.cpp` | 用 `compress_archive` 打 M3 包的端到端部分 | codec 边界本身的测试（`codec.cpp` 还在，研究工具 append4 的解码和 `g5_study` 都用它） |
| `cli/main.cpp` | `compress` / `verify` / `extract` 的 M3 实现、`--codec` | 帮助与版本；三个命令暂时报"新格式还没做好"并以非零退出码退出，P3 补上。`cli.help`、`cli.version`、`cli.unknown` 等仍保留 |
| fuzz | — | `path_fuzz.cpp` 与 `corpus/path/`（路径规则还在） |

**不动**

- `core/filesystem/`（安全输出、目录枚举、Unicode 规则）、`core/codec/`、`core/checked_arithmetic.*`、`version.*`、`error.hpp`、`safe_output.hpp`。
- 研究工具 append4 及其所有测试、`g5_study.cpp`（不改，只靠 CRC32C 和 codec）、`path_check.cpp`、`unicode_win_diff.cpp`、各种 probe。
- `research/experiments/*/source/` 下的源码快照。

**删完之后要更新的文档**：ADR-0001 至 0003 标"已被取代"（ADR-0004 文件系统、0005 路径规则仍有效）；`architecture.md`、`archive-format.md`、`testing.md`、`development-plan.md`、STATUS 的 M2 / M3 行。

**验收**：MSVC 全量构建 0 warning；剩下的 CTest 全过（预计少 23 项：M3 7 项、早期种子 5 项、CLI 8 项、fuzz 2 项、`research.append_study` 1 项）；`research.bounded_solid` 等 append4 测试与参考哈希不变；`g5_study` 照常构建、`research.g5_study` 通过；WSL GCC 构建通过。之后的 us2 / ASan 复核在 P2 完成后一起做。

**顺带发现，影响 P2**：`input_tree` 按"逐段比较、`/` 排在最前"给路径排序（`archive_path_less`），研究工具按整条路径的 UTF-8 字节序排序。两者对 `a/b` 与 `a-c` 这类路径给出相反的顺序，而顺序决定切帧，进而决定字节。P2 换用 `input_tree` 时必须保持研究工具的顺序，或者把顺序的改变放进 P6 的格式修订。

## 10. 风险

- **T2 已有结论（DEV-070）**：常规档配方不变。它查出帧边界位置会明显影响体积（一对相关文件被拆开就多 30%），所以"按内容放帧边界"与"大于帧上限的文件怎么存"是同一处切帧规则，建议在 P6 之前一起研究、一起写进格式修订。
- **遍历顺序与研究工具不同**：一旦不同，字节就不同。P2 一开始就用参考哈希卡住。
- **边写边验与内存**：每帧的原文要在内存里多留到解码比对结束，峰值内存会略增；`--jobs auto` 的预算公式（ADR-0009）要相应调整，并在印度核对峰值。
- **两份实现分叉**：P4 之后配方映射与档表只有 core 一份，但写入 / 读取仍各有一份；研究工具那份只修 bug、不加功能，`research.core_identity` 守住字节一致。
