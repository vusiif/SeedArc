# ADR-0013：偏好档（快档 / 中档 / 小档）的默认配方

- 状态：**已接受**（用户 2026-11-30："按推荐定"），同日在研究工具中实现，用户说"开始吧"，见文末"实现"一节。**2026-12-02 修订 1**：扩为五档并改名，见文末"修订 1"（已实现）。**2026-12-06 修订 2**：约束规则，见文末"修订 2"。**2026-12-13 修订 4**：五档都加 x86 过滤器（映射修订 5），见文末"修订 4"。**2026-12-16 修订 5**：`smaller`、`medium`（含 `--fast-decode`）、`faster`、`fastest` 加 KindProbe 存储分流 `/store`（映射修订 6），`smallest` 保持修订 5，见文末"修订 5"。
- 日期：2026-11-30
- 起草：主 Agent（Claude）
- 决定人：用户

论证和完整数据见提案 [preference-tiers-r0](../../research/ideas/preference-tiers-r0.md)。实测来自 DEV-045 / 057 / 060 / 061 / 062，都是 dev 数据。

## 背景

用户的标准是"体积、速度、资源三项里，两项强就够了"。普通用户不直接写配方，而是选一个偏好档。

以前中间档一直被 7z 多线程占着。DEV-062 测出，SDK 编码器加上 DEV-061 的 `--jobs auto`，在 2 个 worker 时可以在体积和时间上同时胜过它。

## 决定

偏好档的每一档由两部分组成，对应用户 2026-11-29 定下的界面设计（[GUI 功能规划 §2.4](../gui-feature-plan.md#24-seed-相关)）：

- **压缩方式**：会进种子、会改变字节；
- **运行方式**：不进种子、不改变字节。

| 档 | 压缩方式（配方） | 运行方式 |
| --- | --- | --- |
| 快 | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | `--jobs auto`，默认 50% 预算 |
| 中 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | `--jobs auto`，**75% 预算** |
| 小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | 单帧，1 个 worker |

1. **三档都用 SDK 编码器**。已有配方的含义不改，旧种子不会被重新解释（AGENTS §6）。这也了结了 [ADR-0012](0012-lzma-sdk-encoder.md) 里"默认编码器"的未决项。
2. **中档默认用 75% 内存预算**，在所有机器上都用同一个配方，所以同一档在任何机器上都打出相同的种子和字节。
   - 不采用"按机器内存换配方"：那样同一档在不同机器上会打出不同的包。
   - 75% 是默认值，属于运行方式，用户可以在首次引导或设置里改。这类选项具体怎么呈现，用户还在想（[GUI 功能规划 §5](../gui-feature-plan.md#5-待用户决定的事不急)）。
3. **快档用 LZMA2（SDK）32 MiB 帧**，不用 Zstd。Zstd 解码快 8–9 倍，可以将来另设"快解码档"，另行决定。

## 实测（印度 4 vCPU、5.8 GiB，"全部"树 544.7 MB）

| 档 | 体积 | 对 7z `-mx9 -md=256m` 多线程 | 打包 | 峰值 |
| --- | --- | --- | --- | --- |
| 快 | 73 514 934 | +9.79% | 75.5 s | 1 129 MiB |
| 中（2 个 worker） | 65 209 427 | −2.61% | 135.8 s | 3 257 MiB |
| 小 | 64 058 342 | −4.33% | 262.5 s | 3 273 MiB |
| 7z 多线程 | 66 957 699 | — | 236.0 s | 2 719 MiB |

## 影响与风险

- **内存**：中档默认会占用最多 3/4 的物理内存。印度上实测峰值 3.2 GiB，7z 是 2.7 GiB。内存小的机器上压缩时，别的程序可能受影响，所以首次引导里应当说明这一点。
- **依据有限**：只有一台机器、一棵树，每格一次。将来如果在别的机器或数据上发现某档失去意义（例如中档在大机器上换成更小的帧更好），按新的提案修订本 ADR。已经写出的包不受影响，因为配方都记录在包里。
- **快档解码**：SeedArc 解码比 xz 慢 1.3–1.6×（4.3 s 对 3.4 s）。是否设快解码档，留给以后决定。

## 实现

2026-11-30 实现于研究工具（DEV-063）。正式 CLI 和 GUI 还没有，它们以后读同一张表。

- **映射表**：`research/tools/preference_tiers.hpp`。每一档是三项：档名、配方文本、内存预算占物理内存的百分比，0 表示沿用工具的默认值（一半）。这是唯一定义偏好档的地方。
- **命令**：`seedarc_append4_study [--jobs N|auto [--memory-budget B]] recipe-pack tier fast|middle|small DIR OUT`。
  - 档先展开成配方，再走与 `recipe-pack seed 配方` 完全相同的路径，所以字节相同；包里只记配方，不记档名。
  - 不写 `--jobs` 时，用 `--jobs auto` 加该档的预算，中档是物理内存的 75%。显式写的 `--jobs` 和 `--memory-budget` 优先。
  - stderr 先输出一行 `{"tier":{"name","recipe","jobs","memory_budget_bytes"}}`，再输出原有的 `jobs_auto` 行；stdout 与 `recipe-pack seed` 相同。
  - 档名拼错时退出码为 2，不写任何文件。
- **测试** `research.preference_tier`（`check_preference_tier.cmake`）：
  - 三档的配方文本写死在测试里，改了就失败；
  - 每档打出的包与 `--jobs 1 recipe-pack seed 同一配方` 逐字节相同，`describe` 只显示配方，不出现档名，`verify` 通过；
  - 中档的预算等于 `jobs_auto` 报告的预算，并且大于默认预算；
  - 显式 `--jobs auto`、`--jobs auto --memory-budget 1 GiB`、`--jobs 2` 都会覆盖档的默认值，打出的包字节不变；
  - 4 种错误拼写都被拒绝，不留输出。

## 修订 1（2026-12-02）：五档与新档名

- 状态：**已接受**，**还没实现**。
- 来由：
  - [preference-search-r1](../../research/ideas/preference-search-r1.md) 的五档设计，用户 2026-12-02 "Go with recommendations"；
  - 较快档由 T1（DEV-068）选出，DEV-069 复测后保留；最快档在 T3（DEV-069）之后保持 zstd-3；
  - 英文档名由用户 2026-12-02 提出："五个档，叫smallest smaller medium faster fastest怎么样？"。

### 决定

| 档 | 英文名 | 压缩方式（配方） | 运行方式 | 原名 |
| --- | --- | --- | --- | --- |
| 最小 | `smallest` | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | 单帧，1 个 worker | 小 `small` |
| 较小 | `smaller` | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | `--jobs auto`，75% 预算 | 中 `middle` |
| 常规 | `medium` | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | `--jobs auto`，默认 50% 预算 | 快 `fast` |
| 较快 | `faster` | `solid/zstd-17/g1-r0/frame-32MiB/dedup`（修订 3 改为 `zstd-15`） | `--jobs auto`，默认 50% 预算 | — |
| 最快 | `fastest` | `solid/zstd-3/g1-r0/frame-32MiB/dedup` | `--jobs auto`，默认 50% 预算 | — |

1. **前三档配方不变，只改名**。已有的包和种子都不受影响：包里只记配方，不记档名。
2. **较快档、最快档的配方**在映射修订 3 里本来就合法（`zstd-<级别>`），**不加新的种子字段**。LZ4 没有通过 T3，不引进。
3. **旧名 `small`、`middle`、`fast` 不再接受**。
   - 新旧名没有一个重合，旧脚本不会被悄悄解析成另一档的配方。
   - 遇到旧名时报错，退出码与拼错相同（2），不写任何文件，并在错误信息里给出对应的新名，例如 "`fast` 已改名为 `medium`"。不做静默映射：旧名 `fast` 指的是常规档，与新名 `faster` 只差两个字母，静默映射容易让人以为自己用的是较快档。
4. 上文"决定"第 3 条说的"快解码档"不再单独设档。"要求解压快"改为一条约束，在同一档里换成 Zstd 族，做不到就明说（r1 §3，用户 2026-12-02 已定）。这条约束不在本修订里实现。

### 实测（印度 4 vCPU，"全部"树 544.7 MB，dev 数据）

| 档 | 体积 | 打包 | 来源 |
| --- | ---: | ---: | --- |
| 较快 | 84.5 MB | 43.2 s；复测 3 轮平均 42.4 s | DEV-068、DEV-069 |
| 最快 | 106.5 MB | 5.1 s；4.96 s（其中压缩只占 14.5%） | DEV-068、DEV-069 |

前三档的数字见上文"实测"。

### 尚未定的

- **常规档的帧大小不变**：DEV-070 查明，LZMA2 帧从 32 MiB 变成 64 MiB 时包反而变大，是因为 64 MiB 的帧边界拆开了一对高度相关的文件（rustup 的 `libstd-….rlib` 与 `std-….dll` / `.pdb`），不是帧大小本身的问题。常规档选 32 MiB 的依据本来是速度和内存，不受影响。按内容放帧边界是否值得做，在冻结格式前另行研究；它会改变切帧规则，到时另写修订。
- **大于帧上限的文件**：研究工具遇到大于帧上限的文件直接报错，所以常规、较快、最快三档（32 MiB 帧）现在碰到任何超过 32 MiB 的文件都会失败。dev 树最大的文件只有 14 MB，以前的实测没碰到过。怎么存大文件是格式决定，见 [搬进 core 的计划 §2.1](../core-port-plan.md#21-研究工具的上限产品不能照搬重要)。
- **五档还没有在留出集上评估**；按用户 2026-12-02 同意的顺序，要搬进 core 以后再做。在那之前，五档是研究结论，不是对外的兼容承诺。

### 实现计划

按用户 2026-12-02 同意的顺序，研究工具不再改名，**搬进 core 时直接按新名做**。到时：

- 映射表仍是唯一定义偏好档的地方，从 `research/tools/preference_tiers.hpp` 搬进 core，五行；
- 测试沿用 `research.preference_tier` 的做法：
  - 五档的配方文本写死，改了就失败；
  - 每档打出的包与同一配方逐字节相同，包里不出现档名；
  - 三个旧名都被拒绝，错误信息含对应的新名，不留输出。
- ~~实现之前，研究工具仍认 `fast|middle|small`，含义是上文的旧三档。~~

**已实现**：表在 core/solid/tiers.cpp（P2，CLI 在 P3 接上）；P4（2026-12-03）研究工具的 `recipe-pack tier` 也改用这张表，认 `smallest|smaller|medium|faster|fastest`，旧名报错并给新名，`preference_tiers.hpp` 已删。上文"映射表"一节写的旧路径与旧三档只是历史记录。

## 修订 2（2026-12-06）：约束规则（规则修订 1）

- 状态：**已接受，已实现（未提交），T4 已完成（2026-12-06）**。约束规则修订号 `constraint_rules_revision = 1`。
- 来由：[preference-search-r1](../../research/ideas/preference-search-r1.md) §3；用户 2026-12-06 选定："All four"（四条规则都做）、"Largest frame ≤ Z"（提取上限取不超过 Z 的最大帧，不查实测表）、"New separate option"（压缩内存上限另设选项）、T4 在印度做。"打包时间上限"已放弃（E2，用户 2026-12-05）。

### 决定

档位给出配方，约束按固定顺序改配方里的字段；全部是档位和约束的纯函数，不探测机器，也不看要打包的文件，所以同一档加同一组约束在任何机器上得到同一个种子。所有估计都按帧上限算（整帧按 1 GiB）。

| 顺序 | 约束（CLI） | 改什么 | 规则 |
| --- | --- | --- | --- |
| 1 | 快解压 `--fast-decode` | 算法族 | LZMA2 档换成体积最接近的 Zstd 配方：只有常规档有，换成 `solid/zstd-19/g1-r0/frame-128MiB/dedup`（DEV-068：76.6 MB 对 73.5 MB，verify 3.4 s 对 6.0 s）；最小、较小两档没有，直接报错。Zstd 档不变 |
| 2 | 提取上限 Z `--max-extract` | 帧 | 帧超过 Z 时，取不超过 Z 的最大帧档（16 / 32 / 64 / 128 / 256 MiB、整帧）；Z 小于 16 MiB 报错 |
| 3 | 解压内存上限 D `--max-decode-memory` | 帧 | 估计的解压内存超过 D 时，帧一档一档往下降；16 MiB 帧仍超过就报错 |
| — | （帧被降低后） | 字典 | LZMA2 字典大于帧时降到不超过帧的最大档，没有就用级别预设（ADR-0011：字典大于帧没有用，编码器本来也按输入截断） |
| 4 | 压缩内存上限 M `--max-pack-memory` | 字典，然后帧 | 一个 worker 的估计内存超过 M 时，先把 LZMA2 字典降一档，降到预设后再降帧；16 MiB 帧仍超过就报错。M 同时作为 worker 数的内存预算（与 `--memory-budget` 取小者） |

- **解压内存只看帧，不看字典**：解码器的 LZMA2 字典按帧的原始大小分配（`solid_lzma2_dictionary`），Zstd 直接解进整块输出。估计 = 输出 + 整帧按最坏情况（不可压数据）读入的大小 + 解码器状态（`codec::solid_decoder_memory`）。LZMA2 约为帧的 3 倍，Zstd 约 2 倍。r1 §3 草稿写的"D → 字典"据此改为"D → 帧"。
- **压缩内存**沿用 `--jobs auto` 的算法（ADR-0009）：帧、校验用的解码缓冲和编码器状态，按帧上限算。
- **约束只作用于档位**：给 `--recipe`，或 append / consolidate 沿用上一代配方时，约束是用法错误。
- **改了什么都要说**：CLI 逐条输出"约束 X 把字段 Y 从 A 改成 B"，配方后标"constrained"。约束不能同时满足时报错并指出是哪一条，不悄悄放宽、不换档。
- **`--memory-budget` 的承诺不变**：它只影响速度，从不改变字节。会改字节的是新的 `--max-pack-memory`。
- 约束后的配方若不是五档之一，trailer 级别按映射用默认的 19（ADR-0015 决定 6），与种子一一对应，不受档名影响。
- 规则修订号随规则任何改动递增；它不进归档（归档只记配方），只用于记录和复现"某档加某组约束得到哪个配方"。

### 实现

`core/solid/constraints.cpp`（`constrain_tier`、`recipe_decode_memory`、`recipe_pack_memory`），公开接口在 `seedarc/solid_archive.hpp`；解码内存估计在 `codec/solid.cpp`（`solid_decoder_memory`）。测试：`solid.archive` 的 `constraint_tests`，CLI 的 `cli.usage` 与 `cli.constraints`。

### T4 结果（2026-12-06）

[T4 记录](../../research/experiments/20261206-t4-constraint-rules-main-001/record.md)：24 个"情形 × 树"中 20 个与只改一个字段的最好邻居相差不到 1%，规则选出的配方全部 verify 通过；超过 1% 的两类都保留规则，原因如下。

- **快解压保留 zstd-19 + 128 MiB 帧（用户 2026-12-06："保留 128 MiB"）**。256 MiB 帧更小（all 树 73.27 MB 对 76.56 MB，−4.5%；rustup −6.0%），但打包慢约 1.7 倍（印度 143 s 对 84 s），单文件提取最多要解 256 MiB，解压内存约翻倍（约 512 MiB 对 256 MiB）。快解压本来图的就是解得快、内存少、提取的粒度细，所以保留 128 MiB；要体积的用户可以不加 `--fast-decode`，改用常规档或更小的档。规则修订号仍为 1。
- **提取上限取最大帧**：64 MiB 帧在 all 树上比 32 MiB 大约 2%（T2，帧边界拆开了相关文件，与数据有关），按用户选的"Largest frame ≤ Z"保留。

### 尚未验证

- 估计只是估计：实际峰值内存没有逐项实测；规则用的是上限，所以对小树偏保守。

## 修订 3（2026-12-08）：较快档改为 zstd-15，压缩内存估计改为规则修订 2

- 状态：**已接受（用户 2026-12-08："先修吧，然后放到服务器上测吧"），已实现（未提交），印度、us2、hk1 验证都已完成**。约束规则修订号 `constraint_rules_revision = 2`。
- 来由：holdout-r1 的 H3（较快档在难压数据上比常规档还慢）、H5（打包内存估计偏低约 9%），以及 hk1 在 600 MiB cgroup 里被 OOM 杀掉。实验见 [tier-fix-r1](../../research/experiments/20261208-tier-fix-main-001/record.md)。

### 决定

1. **较快档配方改为 `solid/zstd-15/g1-r0/frame-32MiB/dedup`**，由运行前写定的规则选出（每棵树：时间 ≤ 0.75 × 常规档，体积 ≤ 最快档，体积 ≥ 0.995 × 常规档；合格者里取 all 树上最小的）。印度两轮：all 树 89.4 MB / 27.7 s（zstd-17 84.5 MB / 43.1 s，常规 73.5 MB / 79.1 s）；难压池 519 MB 8.4 s（zstd-17 64.2 s，常规 37.8 s）。zstd-16、17 在难压池上超过 0.75 × 常规，9、12 比最快档还大。
   - 代价：all 树上比 zstd-17 大约 5.8%。
   - trailer 级别：映射表（`recipe.cpp` 的 `trailer_level`）**未改**，zstd-15 用默认 19；印度的 27.7 s 已包含这一项。改成 9 会改变映射修订 4 下 zstd-15 种子对应的字节，留给冻结前一并决定。**结果**：ADR-0017 按这个状态冻结，表没改，五档的 trailer 级别实际是 19 / 19 / 9 / 19 / 3（REV-002 核对补记）。
2. **压缩内存估计（规则修订 2）**：一个 worker = 拼接后的输入 F + max(编码阶段 = 编码器状态 + 输出上界, 校验阶段 = 解码输出 F + 压缩数据上界 + 解码器状态)，`--max-pack-memory` 再加 64 MiB 进程本身。修订 1 算的是 2F + 编码器，漏了校验阶段 LZMA2 解码器按整帧分配的字典；1 GiB 整帧上估计 3.93 GB、实测 4.30 GB。新式子在该例给出约 4.36 GB（含进程余量），其余实测点的比值 ≤ 约 1.13。`--jobs auto` 与约束规则共用同一函数（`solid::worker_pack_memory`）。
3. **可用内存取物理内存与 Linux cgroup v2 `memory.max`（沿路径向上取最小）中的小者**。`--jobs auto` 下若一个 worker 的估计已超过可用内存（减去常驻），直接以资源上限（退出码 5）拒绝，提示换更快的档或给 `--max-pack-memory`；显式 `--jobs N` 不做此检查（用户自负）。

### 验证情况（2026-12-08）

- **印度复核 H5**：任务 `20261208T052915Z-1427b604`，退出码 0，13 个情形，同一份合成数据，峰值下限约 21 MB。三条预先登记的判定都通过：
  - `--jobs 1` 的 10 行，估计都不低于实测；
  - 最小档整帧估计 / 实测 = 1.10，不超过 1.25；
  - 三个 `--max-pack-memory` 情形的进程峰值都在约束值内。
  - 最紧的一行是 `lzma2-9e-sdk` 整帧，比值 1.014，余量约 58 MB。
- **us2**：GCC、ASan + UBSan、TSan 只有一处已知的测试表失败，已修好；拆分树 fastest、medium 的哈希与 MSVC 一致。
- **新发现**：拆分树上，smallest 在 us2（1 949 MiB）上被第 3 条规则拒绝（估计 2 443 MiB）；tier-fix 之前，同一台机器、同一棵树能打包（112 s）。按印度的比值倒推，实际峰值约 1 930–2 220 MiB，与可用内存相当或更高。**用户 2026-12-08 决定维持第 3 条不放宽（"Keep it"）**：小内存机器上默认拒绝，提示可用 `--jobs 1` 硬跑。以后在 us2 上做拆分树哈希核对时，smallest 要显式加 `--jobs 1`。
- hk1 低内存重跑（2026-12-09 取回）：600 MiB cgroup 下，前三档往返逐字节相同（打包峰值 106 / 140 / 414 MB），较小档和最小档以退出码 5 拒绝，错误信息给出 1730 / 2466 MiB 对 600 MiB；读取端 fuzz `solid` 12 h、`path` 1 h，0 个产物。按预先登记的判定通过，见 [hk1 记录](../../research/experiments/20261208-hk1-lowmem-fuzz-main-001/record.md)。
- 独立数据上的评估：holdout-r2（2026-12-10）在 7 个池上 H1–H6 全部通过，见[实验记录](../../research/experiments/20261208-holdout-r2-main-001/record.md)。限制：一台机器，每个运行一次。

## 修订 4（2026-12-13）：五档都加 x86 过滤器

- 状态：**已接受（用户 2026-12-13："All five tiers"），已实现（未提交）**。依据和测量见 [ADR-0019](0019-mapping-revision-5-x86-bcj.md)。约束规则修订号不变（仍是 2）：规则本身没改，只是档位配方带上了 `/x86`。

| 档 | 配方 |
| --- | --- |
| smallest | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86` |
| smaller | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86` |
| medium | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86` |
| faster | `solid/zstd-15/g1-r0/frame-32MiB/dedup/x86` |
| fastest | `solid/zstd-3/g1-r0/frame-32MiB/dedup/x86` |

- `--fast-decode` 把 medium 换成 `solid/zstd-19/g1-r0/frame-128MiB/dedup/x86`，保留过滤器。约束只调整帧和字典，不碰过滤器。
- trailer 级别不变（19 / 19 / 9 / 19 / 3）；内存估计不变（过滤是原地进行的）。
- 档位写出的包现在是映射修订 5：旧程序解不开（ADR-0017 只承诺向后兼容）。没有 x86 映像的树，帧字节与不带过滤器的配方相同，只有 GEN 记录不同。

## 修订 5（2026-12-16）：四档启用 KindProbe 存储分流（映射修订 6），`smallest` 保持修订 5

- 状态：**已接受（用户 2026-12-16："都可以，开始吧"），已实现（未提交）**。依据与实测见 [ADR-0022](0022-mapping-revision-6-kindprobe-store.md) 与 [DEV-073](../../research/experiments/20261216-kindprobe-store-neon-001/record.md)。约束规则修订号不变（仍是 2）：约束只调整编码器族、帧和字典，保留 `filter` 与 `store` 字段。

| 档 | 配方 | 映射修订 |
| --- | --- | --- |
| smallest | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86` | 5 |
| smaller | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86/store` | 6 |
| medium | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86/store` | 6 |
| faster | `solid/zstd-15/g1-r0/frame-32MiB/dedup/x86/store` | 6 |
| fastest | `solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store` | 6 |

- `--fast-decode` 把 `medium` 换成 `solid/zstd-19/g1-r0/frame-128MiB/dedup/x86/store`，同时保留 `/x86` 与 `/store`。
- trailer 级别不变（19 / 19 / 9 / 19 / 3：`trailer_level` 剥离 `filter` 与 `store`）；存储帧工作内存与解码状态按 ADR-0022 D4 单独计费，不增加上界估计。
- `smaller` / `medium` / `faster` / `fastest` 写出的包升级为映射修订 6，旧版软件按既定规则以 `unsupported_feature` 拒绝；`smallest` 仍为修订 5，逐字节不变。
