# 把固实配方从研究工具搬进 core 的计划

- 状态：**草案，等用户审阅**。没有开始实现。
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
- 不读旧的研究格式（v4、带 plan 的 seed-solid、显式 plan）：它们从没对外承诺过。core 只读写"配方"这一种（研究工具的 revision 5 + 映射修订 3）。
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
- **第一条是格式问题**：大文件要么拆成多帧（索引里一个文件对应多个块），要么单独成帧、允许超过帧上限，要么按别的规则处理。研究容器里条目已经有"块列表"字段（旧的分块设计留下的），能不能直接用要读代码确认。这会改变"同一配方 → 同一字节"的切帧规则，必须在冻结格式前定，并补测含大文件的数据（见 §9 第 5 条）。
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
- 现有的 `--codec store|zstd|lzma2`（M3 格式）怎么处理，见 §8 待定事项 1。

## 4. 格式：先标成实验，不冻结

- A 段：包的字节与研究工具完全相同，头里已有的版本字段照旧。core 的读取端**只接受** rev 5 + 映射修订 3 的配方包，其他版本明确拒绝，报"不支持的格式版本"，而不是"尽力而为"地去解。
- B 段：一次格式修订，内容是：
  1. **预发布标记**：头里加一位"实验格式，不承诺兼容"。读取端看到这一位才接受，并在 `describe` 里显示；
  2. **trailer 压缩级别**：最快档用 zstd-19 压 trailer 太重（T3：写索引和 trailer 占 11%）。候选是按档取级别，或固定成较低级别，在印度量过再定；
  3. **大于帧上限的文件**和**可配置的资源上限**（§2.1）；
  4. 修订号加一，配新的金样本，写 ADR。
- 正式冻结在 E2、T4、留出集都在 core 上做完之后，另写 ADR，属 C 级。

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

- 边写边验不能削弱"写出的包可以被解开"的保证：每帧解码用的是读取端同一套代码，最后再做一次轻量的整体结构检查。
- 每一步都要先过字节核对，再上印度测时间；时间结论只认印度 Release 实测（AGENTS"性能"底线）。
- 预计三项不改字节的合起来能省三到四成。这只是估算，以实测为准。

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
| P1 | codec 升格：固实 Zstd、LZMA SDK、liblzma 帧接口从 `codec::research` 移进正式 codec 边界 | 现有测试全过；研究工具字节不变 | — |
| P2 | 照搬 rev 5 配方路径进 `core/solid/`，加 `solid_archive.hpp` | §7 字节一致全部通过 | P1 |
| P3 | CLI：`compress`（`--tier` / `--recipe`）、`describe`、`verify`（新写，不要源目录）、`extract`（新写，整树，经 `safe_output`） | 往返、负面、档测试；ASan + UBSan | P2 |
| P4 | 研究工具的 `recipe-pack` 等改调 core | 研究工具的 CTest 与参考哈希不变 | P2 |
| P5 | §6 前三项提速 | 每项先过字节核对，再印度实测 | P3 |
| P6 | B 段格式修订（预发布标记、trailer 级别、大文件的存法、可配置的资源上限） | 新金样本、ADR、fuzz；含大文件的往返与实测 | P5，§9 第 5 条 |
| P7 | 第二批：追加、合并、单文件提取 | 搬研究工具对应测试 | P6 |

之后才是 E2、T4、留出集、冻结格式，那些各有计划，不在本文。

规模：要搬的研究代码约 3 200 行（不含测试），其中约一半是容器读写与检查。P2 到 P3 是主要工作量。

## 9. 待用户定的事

1. **M3 的 `.sarc` 格式怎么办**：它一直标着实验格式，没有对外承诺。建议：
   - 新的 `compress` 默认出固实配方包；
   - `.sarc` 先保留读取，写入改成要显式指定；
   - 冻结 v1 时再决定删不删。删除旧格式的读取属于兼容性决定，到时按 C 级请示。
2. **文件扩展名**：`.sadx`（研究工具在用）、`.spk`（archive-format.md 提过，未定），或别的。只影响 CLI 的默认名和文档，不影响字节。
3. **最快档要不要允许跳过边写边验**：建议不跳过，因为边写边验已经和编码并行，代价应该很小；做完 P5 量过再看。跳过会削弱"写出的包一定能解开"的保证。
4. **研究工具改调 core（P4）**：建议做，避免两份实现；代价是研究工具从此跟着 core 变，做实验时要记下 core 的提交号。
5. **大于帧上限的文件怎么存**（§2.1）：建议先写一份提案比较几种做法（拆成多帧、单独成帧、按大小换帧），用含大文件的数据实测体积和提取代价，再定。这是格式决定，定了要写 ADR。也说明 E2、T4、留出集用的数据**必须包含大文件**，否则测不到这条路径。

## 10. 风险

- **T2 已有结论（DEV-070）**：常规档配方不变。它查出帧边界位置会明显影响体积（一对相关文件被拆开就多 30%），所以"按内容放帧边界"与"大于帧上限的文件怎么存"是同一处切帧规则，建议在 P6 之前一起研究、一起写进格式修订。
- **遍历顺序与研究工具不同**：一旦不同，字节就不同。P2 一开始就用参考哈希卡住。
- **边写边验与内存**：每帧的原文要在内存里多留到解码比对结束，峰值内存会略增；`--jobs auto` 的预算公式（ADR-0009）要相应调整，并在印度核对峰值。
- **两份实现分叉**：P4 之前研究工具和 core 各有一份，期间只修 bug、不加功能。
