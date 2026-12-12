# ADR-0015：Seed 映射修订 4，每个 32 位值都能用

- 状态：**已接受，已实现（2026-12-04，未提交）**。方向和各项选择都由用户 2026-12-04 确认（存规范 Seed、删去修订 3）；用户 "Yes, start it" 后实现，见文末"实现"一节。
- 日期：2026-12-04
- 起草：主 Agent（Claude）
- 决定人：用户

## 背景

映射修订 3（[ADR-0006](0006-seed-solid-recipe.md) 及修订 1、2）把配方按位段放进 32 位 Seed：bit 0–21 存各字段，bit 22–31 必须为 0，而且很多字段组合不合法（Zstd 配 extreme 或字典、k = 1 时规则不为 0、SDK 编码器不支持的预设等）。按 `valid_recipe` 的规则手算，修订 3 共有 **74 472** 个合法配方（推导见第 1 条；实现时用穷举测试确认）。也就是说，2³² 个值里只有约 0.0017 % 能用，随机抽一个 Seed 几乎总是被拒绝。

用户 2026-12-04 的意见（原话摘要）：

- "我的想法是随机抽到的编号一定能用"；
- "配方数应该尽量小于种子数，因为种子数很难再增加（位数不变的情况下），配方数则有可能增加。我倒是觉得可以让多个种子对应一个配方"；
- "用户手动选择选项，生成种子时，尽量生成最小的那个种子"。

## 决定

1. **配方稠密编号**。修订 4 把全部合法配方编成 0 到 N − 1，配方和编号一一对应。编号由混合进制给出，字段从高到低：
   - 编解码设置 c（0 到 C − 1，C = 214），按固定顺序列出：
     - Zstd 级别 1–19（19 个）；
     - LZMA2 liblzma：预设 0–9 × extreme 否 / 是 × 字典 5 档（100 个）；
     - LZMA2 SDK：`lzma2_sdk_supports` 为真的（预设，extreme），即非 extreme 1–9、extreme 0–9（19 个），× 字典 5 档（95 个）；
   - 帧档 f（6 个）；
   - 去重 d（2 个）；
   - 分组 p（29 个）：0 表示 k = 1；1–28 表示 k = 2…8 × 规则 0–3，p = (k − 2) × 4 + 规则 + 1。

   编号 = ((c × 6 + f) × 2 + d) × 29 + p，N = 214 × 6 × 2 × 29 = 74 472。编码顺序表是修订 4 的一部分，写成代码里的固定循环，并配固定向量测试。SDK 支持的组合是按 liblzma 预设的匹配查找器推出的，实现时要以 `lzma2_sdk_supports` 的穷举结果为准；若数目不同，按实测更正本 ADR 中的 C 和 N。
2. **任意 32 位值都能用**：配方编号 = s mod N。每个配方大约有 2³² / N ≈ 57 672 个 Seed；前 2³² mod N 个配方各多 1 个，偏差约 0.0017 %，随机搜索时可以忽略。
3. **规范 Seed 是最小的那个**，也就是编号本身（小于 N）。用户手动选选项、用档名或配方文本时，一律生成规范 Seed（用户原话："尽量生成最小的那个种子"）。
4. **Seed 宽度不变**，GEN 里仍是 4 字节，映射修订号写 4。
5. **配方变了就开新修订**。每个值都已有含义，同一修订里加不进新配方，否则就要改动旧 Seed 的含义，违反严格种子规则。确定配方的是"修订号 + Seed"，修订号写在 GEN 里，所以改修订不会误读旧包。配方数要接近 2³² 才会挤占 32 位，目前离得很远。
6. **trailer 级别表跟着配方走**（ADR-0006 修订 2）：五档配方 19 / 19 / 9 / 9 / 3，其他 19，数值不变，只是在修订 4 下重新声明一次。（REV-002 核对补记：这是写本 ADR 时的五档。后来 `faster` 改为 `zstd-15`，表没跟着改，`zstd-15` 不在表里，取默认 19；所以 ADR-0017 冻结时五档实际是 **19 / 19 / 9 / 19 / 3**。表里 `solid/zstd-17/g1-r0/frame-32MiB/dedup` 一行仍是修订 4 的一部分，值 9 不变。）
7. **可读性**：十六进制 Seed 不再能看出字段，靠 `describe` 和配方文本显示。CLI 的 `--recipe 0x…` 照旧接受任何 32 位值。

8. **归档存规范 Seed**（用户 2026-12-04 选 "Store canonical"）：用户给 5 或 5 + N，GEN 里都写 5；打包的摘要同时显示用户给的值和规范值。同配方同字节，严格种子规则自然成立。（被放弃的方案：照原值存。它能保留来历，但同一配方会写出只差 GEN 一个数的不同包。）

9. **删去修订 3**（用户 2026-12-04 选 "Yes, drop it"）。现在没有真实的包（alpha，无用户），所以 core 和研究工具都改写修订 4，删去修订 3 的读写和以修订 3 写成的固定样例（含 fuzz 种子包）。研究工具要和 core 一起改，因为两边要求 GEN 和帧逐字节相同。研究记录里已有的修订 3 实验结果照旧保留，作为历史数据，不改写。

## 后果

- 档位表的 Seed 值会变（配方文本不变）；文档、测试和固定向量里的 0x 值要按修订 4 重算。
- 位段解释集中在 `solid/recipe.cpp` 一处，符合 AGENTS §6"不在 codec、I/O、CLI 散布位段解释"。
- 随机搜索从此在配方空间里近似均匀。但"配方均匀"不等于"好配方均匀"：分组组合占了 29 倍，以后搜索可能需要加权，届时另行研究。
- 这次改动会改变包的字节。格式版本 1 仍是 experimental、未冻结，又没有真实的包，所以不涉及兼容性破坏；实现前仍须用户确认本 ADR。

## 验收（实现时）

- 穷举 0 到 N − 1：编号 → 配方 → 编号完全往返，每个配方合法，N 与第 1 条一致。
- 抽样 32 位值，并覆盖边界 0、N − 1、N、2³² − 1：都能解出合法配方，且 s 与 s mod N 解出同一配方。
- 档名、配方文本、规范 Seed、非规范 Seed 四种写法：写出的包逐字节相同（第 8 条，存规范值）。
- 五档的 trailer 级别不变；core 与研究工具的 GEN 和帧仍逐字节相同；全量 CTest 和远端 Linux（GCC、Clang ASan/UBSan、TSan）通过。

## 实现（2026-12-04）

- **映射**（`core/solid/recipe.{hpp,cpp}`，唯一一处定义；研究工具通过 `research/tools/solid_plan.hpp` 用同一份）：
  - `recipe_mapping_revision = 4`；`codec_setting_count = 214`、`plan_count = 29`、`recipe_count = 74 472`，有编译期断言。
  - 编解码设置表在编译期按第 1 条的顺序生成。SDK 的预设清单固定写在代码里（`sdk_preset`：非 extreme 1–9、extreme 0–9），不去问 liblzma，以免编号随库变化。
  - `encode_seed` 返回规范 Seed；`decode_seed` 接受任意 32 位值，结果总是合法配方；`canonical_seed`、`parse_seed_text` 是新增的。
  - GEN 读取端（core `container.cpp` 和研究工具 `decode_recipe_seed`）只接受规范值，否则报"bad solid recipe record"。
- **规范存储与原值**：`PackSummary::given_seed` 记下用户给的 0x 值；CLI 打包时显示 `seed: 0x…`，给的不是规范值时加 `(canonical; given 0x…)`。
- **测试**：
  - `solid.archive`：
    - 0 到 N − 1 全部往返，且对应的配方文本互不相同；
    - 统计整个字段空间（codec 0–3、级别 0–31、extreme、字典码 0–7、编码器 0–3）里的合法设置，正好 214 个，从而证实了 SDK 清单与 `codec::lzma2_sdk_supports` 一致，手算的 N 也对；
    - 固定向量：zstd-9 整段 = 2784，常规档 = 72 877，zstd-1 g8-r3 整段 = 28；
    - 边界 N、N + 2784、0xffffffff、0x80000000、0x400000 都取模；
    - 非规范 Seed 写出的包与规范 Seed 逐字节相同；
    - 两份 GEN 都改成非规范值、各校验和都正确的包被拒绝。
  - `cli.tiers`：五档各用"规范值 + 3 × 74 472"打包，与按档名打的包逐字节相同，并显示 `(canonical; given …)`。
  - 研究工具的检查（`research.solid_recipe`、`research.lzma_sdk`）：把位段断言换成修订 4 的确切值（39 732、2871、6960、43 500）；"坏 Seed"用例改成非规范值；只剩格式不对的 0x 文本会被拒绝。`recipe_fixture.py retag` 改认修订 4。
- **固定样例**：
  - `fuzz/corpus/solid/` 的 4 个 `core-v1-*` 包：先用改动前的构建解出，再用修订 4 重新打包；文件内容、修改时间和空目录都与原来相同。
  - 研究工具语料（`research/tools/fuzz-corpus/append4/`，以及 `fuzz/corpus/solid/` 里的副本）中带修订 3 Seed 的 6 个样本，用 `bounded_fixture.py` 树和原来的配方重新生成。新样本用 zstd 形式的 trailer；raw 形式仍由显式表示的样本覆盖。
- **参考哈希**：`research.core_identity` 改用 [20261204-seed-r4-reference-main-001](../../research/experiments/20261204-seed-r4-reference-main-001/record.md) 的 MSVC 参考；修订 3 的旧参考作为历史保留。
- **远端 Linux（us2，2026-12-05，81 min）**：
  - GCC 14 Release 0 警告，23 项测试全部通过，其中 `research.core_identity` 与 MSVC 参考一致、`research.solid_recipe` 用了 1027 s；
  - ASan+UBSan 0 警告、0 报告，`research.core_identity` 通过（2301 s）；
  - TSan 0 警告、0 报告；
  - 三档拆分树哈希与 MSVC 相同。
  - 唯一失败的 `unicode.tables_current` 是打包造成的，不是代码问题：本机 `core.autocrlf=true`，源码 zip 漏带 `.gitattributes`，导出时把锁定的 UCD 数据从 LF 改成了 CRLF，表里记录的 SHA256 因此对不上。用同一份 zip 在本机检查能复现这个失败，用工作树检查则通过。以后打包要带上 `.gitattributes`，并加 `-c core.autocrlf=false`。
