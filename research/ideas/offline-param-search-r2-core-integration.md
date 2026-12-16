# 学习式选种接入 `core/solid/` 最小架构与演进设计草案（offline-param-search-r2-core-integration）

- 日期：2026-12-15
- 起草：搜索 Agent（Gemini 4 Neon），任务 DEV-071，分支 `param-search`
- 状态：**纯设计预研草案（未修改任何 `core/` 产品代码）**。仅当 Route A 交叉验证、已退役本机漂移复核与全新独立留出集 [holdout-r4](holdout-r4.md) 全部达标，并经协调者与用户明确审批后，才进入产品集成阶段。
- 依据文档与代码：
  - `AGENTS.md` §2（最小必要复杂度）、§3（权限边界）、§6（种子可演进性边界）；
  - [core/solid/recipe.hpp](../../core/solid/recipe.hpp)、[core/solid/tiers.cpp](../../core/solid/tiers.cpp)、[core/solid/solid_archive.cpp](../../core/solid/solid_archive.cpp)、[core/solid/input_source.hpp](../../core/solid/input_source.hpp)、[core/codec/x86_filter.hpp](../../core/codec/x86_filter.hpp)；
  - 特征提取参考实现：[research/scripts/extract_tree_features.py](../scripts/extract_tree_features.py)。

## 1. 核心契约与权限界定（零破坏性前提）

结合 Route B 结案结论（[20261215-ops-codec-probe-neon-001](../experiments/20261215-ops-codec-probe-neon-001/record.md)），Route A 候选池完全位于**现行种子映射修订 5（ADR-0019）内部**。因此若最终规则表所有叶子配方均属于修订 4/5 合法配方：

1. **严守 Strict-Seed 契约**：
   - 用户显式传入 `--recipe <canonical>` 或 `--seed 0x...` 时，**完全绕过自适应选择器**，永远按给定 Seed 逐字节复现；
   - 自适应选择器仅作用于**档位名（tier preference）**（例如 `faster` / `medium` / `smaller`）；
   - 选出的具体配方仍以标准规范 Seed（修订 4 或 5）写入归档 `GEN` 记录；**解码端（`verify` / `extract` / `describe`）零改动**，格式 v1 100% 向后与向前兼容。
2. **不触碰 `trailer_level` 表**：
   - 如 [core/solid/recipe.hpp](../../core/solid/recipe.hpp#L113-L120) 所示，`trailer_level(const Recipe &)` 是种子映射的组成部分（五档映射 `19/19/9/9/3`，其余配方统一 `19`），改它需要新开映射修订。
   - 若规则把 `faster` 切到 `lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86`，保持其现有 `default_trailer_level = 19` 即可（索引体积仅数十 KB，耗时可忽略，且零映射修订成本）。
3. **权限级别**：
   - 仅改档位默认配方映射逻辑、且不改归档格式/种子编号/公共解包契约：属 **B 级（评估影响）**，但因改变档位默认行为与公共 API，实施前必须与主会话协调并取得用户明确同意。
   - 若未来某版本确需引入空间外参数（如 Route B 留作后续观察的 `hc5`）：属 **C 级**，须新开映射修订并获用户单独授权。

## 2. 最小接入点：管线时序与零冗余架构

检查 [core/solid/solid_archive.cpp](../../core/solid/solid_archive.cpp#L323-L389) 实际执行顺序：

```text
当前：
  CLI find_tier(tier) -> options.recipe (静态固定字符串)
  pack_tree_with:
    1. parse_recipe(options.recipe)
    2. begin_output(output)
    3. list_input(inputs, ...)           <-- 此时已拿到全部 InputEntry（path, size, mtime）
    4. empty_directories(...)
    5. index.trailer_level / gen.recipe / grouping_of(*recipe, files)
    6. TreeFiles source{listing->trees, files, listing->owner}
    7. write_generation -> plan_frames (含 CRC32C 与同大小去重) -> encode_frames
```

**最小侵入调整方案**：

1. 在 `PackOptions` 中保留 `recipe`（优先，精确复现）并增加可选 `std::optional<std::string> tier`（或新增内部/公共辅助 `select_tier_recipe(...)`，由 `pack_tree_with` 在 `list_input` 与 `TreeFiles source` 构造完成后、`gen.recipe` 赋值前调用）：
   - 当 `options.recipe` 非空时：行为与今天 100% 相同；
   - 当按档位打包时：在 `preparing` 阶段（步骤 4 之后、步骤 5 之前）提取所需层级的廉价特征，再经纯函数 `select_recipe_for_tier(tier_name, features)` 产出具体 `solid::Recipe`（以及是否保留档位默认内存百分比）。
2. **模块解耦（遵循 `AGENTS.md` §6）**：
   - `core/solid/tree_features.{hpp,cpp}`：仅负责从 `std::span<const InputEntry>`（Tier 0）和 `TreeFiles`（Tier 1b）确定性地计算轻量特征快照 `TreeFeatures`；不认识任何压缩器或档位名称。
   - `core/solid/tier_selector.{hpp,cpp}`：仅包含纯计算、版本化的浅层决策表（如 `selector_revision = 1`），输入 `(tier_name, TreeFeatures)`，输出 `SelectedTier{Recipe, selector_revision, rule_branch_id}`；不含任何 I/O。
   - `core/codec/`、`encode.cpp`、`decode.cpp`、`cli/`、`gui/` **不散布任何特征阈值或位段逻辑**；`PackSummary` 可选暴露已选 `recipe` / `recipe_seed`（已有字段！）及可选 `selector_revision`，用户一眼可见本次打包选了什么配方与 Seed。
3. **关于 `append_tree`**：
   - `append_tree` 若按档位追加新 generation，可直接复用同一 `select_recipe_for_tier`，仅对**本次新增输入**计算特征（绝不重读旧 generation 帧）。

## 3. C++23 跨平台确定性特征实现要点

为了确保 MSVC（Windows）、GCC（Linux `in1`/`us2`）与 Clang 在同一输入树上 100% 算出相同特征与相同选种结果（进而逐字节产出同一归档）：

### 3.1 严格整数定点化（彻底消灭浮点平台漂移）

- 决策树所有比例特征在 C++ 中以 **`std::uint32_t` 百万分比（ppm，`0 .. 1'000'000`）** 表示，统一使用 `uint64_t` 或 checked 运算计算 `num * 1'000'000ULL / denom`（空树 `denom = 1`）。
- 拟合自 Python 的定点阈值（保留 4 位小数，如 `0.3250`）精确转为整数 `325'000 ppm`，比较仅用整数 `<=`，**零浮点舍入差异**。
- 一阶字节熵（4 KiB 头部，`N <= 4096`）：
  - 避免直接依赖各平台 `libm` 的 `std::log2` 末位差异；
  - 用静态 `constexpr` 查找表（4097 项 `std::uint32_t` 定点 `Q16.16` 的 `c * log2(c)`，仅占 16 KiB 只读 `.rodata`）精确计算定点数熵 `entropy_q16`（如 `7.5 bits` 对应精确整数 `491'520`），保证跨编译器、跨 CPU 架构逐位一致。

### 3.2 TOCTOU 安全、限额与单信源复用

- **Tier 0（0 字节磁盘读取）**：直接遍历 `listing->files`，所有累加用 checked arithmetic 防溢出；扩展名分类按 ASCII 小写（不依赖 `std::locale`）。
- **Tier 1a（若 Route A 消融证明必需）**：仅当 `tier0_1a` 显著优于 `tier0` 时才启用；做法是将 `layout.cpp` 中已有的“同大小文件 CRC32C + `same()` 精确判重”结果前移并缓存，**直接复用到后续 `plan_frames`**，保证对 `g1-r0` 零额外磁盘读取。若消融显示 Tier 0 + Tier 1b 已足够（无需 Tier 1a），则不改 `layout.cpp`，维持最小复杂度！
- **Tier 1b（有界头部探针，若消融证明必需）**：
  - 在 `TreeFiles`（[core/solid/input_source.hpp](../../core/solid/input_source.hpp#L36)）上增加受限方法 `read_head(std::size_t i, std::span<std::byte> buf)`，继续走 `tree_of(i).open_file(files_[i], cache.get())`，完整继承身份/大小/mtime 防篡改校验、禁符号链接与目录句柄缓存；
  - 选择策略与 [extract_tree_features.py](../scripts/extract_tree_features.py#L290-L292) 严格一致：仅看 `size >= 4096` 的文件，按 `(-size, path)` 字典序确定性排序，最多取前 `K = 512` 个，每文件仅读前 `4096 B`（**硬上限总读量 2 MiB**），每步检查 `stop.stop_requested()` 响应取消；
  - `x86` 判定**直接调用** [core/codec/x86_filter.hpp](../../core/codec/x86_filter.hpp) 中的同一函数（单一信源，杜绝规则漂移）；
  - UTF-8 合法性与 3 字节 CJK 占比采用纯状态机逐字节扫描（截断边界允许末尾 1–3 字节不完整 UTF-8 序列，与 Python 侧 `errors='strict'` 截尾容忍保持逐字节一致）。

## 4. 跨语言黄金向量验证与可演进测试方案

进入产品实现前（或同步提交测试）：

1. **Python ↔ C++ 黄金向量测试（`tests/tier_selector_golden_test.cpp`）**：
   - 在固定合成夹具上覆盖：空目录、纯小文件（`< 4 KiB`）、PE/ELF/Mach-O 边界头、压缩魔数（ZIP/GZIP/PNG/ZSTD/XZ/7z/JPG/FLAC）、UTF-8 英文/中文（含 4096 B 边界截断多字节汉字）、非法 UTF-8 二进制、高熵伪随机块、自然重复文件；
   - 断言 C++ `extract_tree_features` 与 `research/scripts/extract_tree_features.py` 的全部 ppm / 定点熵指标在规定误差（`<= 1 ppm` / `0` 决策分歧）内完全一致。
2. **负面与安全测试**：
   - 文件在 `list_input` 后被外部替换或截断 → `TreeFiles::read_head` 必须返回 `input_changed` 错误，绝不静默跳过；
   - `std::stop_token` 提前取消 → `extract_tree_features` 立即返回取消错误，不泄漏句柄；
   - 极大文件数/总字节接近 `UINT64_MAX` → checked arithmetic 无溢出、无 UB。
3. **版本演进纪律**：
   - 每次修改决策树结构或阈值，必须递增 `selector_revision` 并记录来源实验 ID 与 `holdout-rN` 验收报告；
   - 严禁静默修改旧 `selector_revision` 语义；所有归档依然以 `GEN` 记录中的规范 Seed 为唯一重建事实源。

## 5. 本机已退役留出集（20 个池）特征分布实测与产品设计警示

在 Route A 运行期间（未看任何 Route A 结果前），对本机已退役的 `holdout-r1/r2/r3` 与 `g5-holdout-r1` 共 20 个池（零上传、只读，原始聚合 JSON 存本地 git 忽略目录 `research/local/ops-route-a/retired-holdout-features.json`）跑了一遍 `extract_tree_features.py --tier 1b`，暴露出两条对后续产品落地极具价值的实测事实：

1. **仅靠文件前 4 KiB 字节熵会漏判真实媒体、ISO 与安装包**：
   - `holdout-r1/media`（FLAC 为主）：`ext_compressed_media_ratio = 0.97`、`probe_magic_compressed_ratio = 0.98`，但前 4 KiB `probe_weighted_entropy` 仅 `3.04`、`probe_high_entropy_75_ratio` 仅 `0.21`（FLAC/ID3v2 头部带大量零填充元数据块）；`holdout-r3/media` 同理（`magC = 1.00`，但 `ent = 2.88`、`he75 = 0.23`）。
   - `holdout-r2/large-file`（7.2 GiB `.iso`）与 `holdout-r1/large`（2 GiB `.vmem`）：前 4 KiB 几乎全零（`ent = 0.00 / 0.01`）。
   - `holdout-r3/image`（36 个 PE 安装包）：`x86 = 1.00`、`magC = 0.00`、`ent = 5.39`、`he75 = 0.00`（前 4 KiB 为 PE 头与自解压桩代码，压缩负载位于文件后段）。
   - **设计对策**：产品侧判别不可压占比不能只看前 4 KiB 熵，必须优先对接 **KindProbe `seedarc-r2` 交付物**（已核实远端 `vusiif/KindProbe` 的 `seedarc` 分支已交付完整 `seedarc-r2`，但尚未导入 `SeedArc/third_party/`）。

## 6. 与已合入主线的 `KindProbe`（DEV-072，`seedarc-r2`）直接协同

主线（`main` 提交 `0016c81`，DEV-072）已完成 `vusiif/KindProbe` `seedarc-r2`（`5870973`）导入与只读 C++23 匹配器落地，且**尚未接入打包路径**（`tiers.cpp` 与 `pack_tree` 保持不变，与本线 Route A 实验基线完全一致）：

- **落盘位置与验证**：`third_party/kindprobe/`（7 文件逐字节校验）、`core/include/seedarc/kind_probe.hpp`、`core/kind/{builtin_rules.cpp,json_reader.{hpp,cpp},kind_probe.cpp}`；1,386 条 `vectors.jsonl` 在 MSVC Release、GCC 15.2 Release 与 Clang ASan+UBSan 均 **1,386/1,386 通过、0 警告**。
- **可直接复用的现成 API（`seedarc::experimental::kind`）**：
  - `builtin_ruleset()`：内置 `rules.json`（CMake 配置期校验 SHA256，首次调用解析一次），`builtin_ruleset_id = "sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c"`；
  - `Ruleset::probe(const Input &input)`：接收 `{head, tail, size, read_at}`，确定性返回 `Result{format, container, payload, limited, facts}`（`Payload::{compressed, none, mixed, unknown}`，外加 `zip_central_directory`、`pe_overlay`、`cfb_cab_streams` 等 20 项精确整数检查）。

**对 `core/solid/` 落地架构的直接影响**：

1. **禁止重复造轮子**：后续将本线 `param-search` 结论合回 `main` 后，`core/solid/tree_features` 直接调用 `kind::builtin_ruleset()->probe(...)`（由 `TreeFiles` 提供 `head / tail / read_at`），**一次彻底解决第 5 节暴露的 FLAC/ID3v2 零填充头、ISO 9660 前 32 KiB 零区、PE 自解压安装包 `overlay`、ZIP stored/compressed 混合以及 MSI CAB 流漏判问题**，无需再手写魔数表。
2. **与 Route A 的衔接分工**：
   - 正在运行的 Route A（`extract_tree_features.py`）继续在原基线跑完不可压反转边界 $p^*$ 与时间–体积决策树消融，无需中途变基或重跑；
   - 落地阶段直接用 `kind::Payload::compressed` 字节占比 + `pe_overlay`（`overlay_size`） / `zip`（`compressed_bytes`）聚合占比作为高可信不可压占比输入（仅对 `Payload::unknown` 的少数大文件按需回退有界熵探针），同时服务 DEV-056（存还是压）与 DEV-071（时间–体积自适应选种），一份 `TreeFiles` 读取双复用。
3. **本机冷缓存开销联动**：`builtin_ruleset()->budget()` 默认 `head = tail = 65536`；若整树文件数达数万个，整树选种阶段仍须遵守第 5.2 节策略——按 `(-size, path)` 仅探测 Top-K 大文件或累计覆盖字节达阈值（如 ≥80%）即止，逐文件全量识别仅在启用按类存储/分帧时执行。

2. **Windows + 杀软冷缓存下 512 次文件打开耗时不可忽略**：
   - 本机 NTFS 实测中，文件数达 2 万–4 万的池（`holdout-r2/text`、`holdout-r3/text`、`holdout-r2/large-folder`）执行 `K = 512` 次头部读取 `tier1b` 耗时 `2.5–3.9 s`（受冷缓存与杀毒软件打开扫描叠加影响），而少文件池（`25–180` 个文件）仅 `40–550 ms`（`large` 单文件 `< 3 ms`）。
   - **设计对策**：产品实现时可将 `K` 的默认上限收紧（如按文件覆盖率提前停止：当累计覆盖字节 `>= 80%` 或已探测 `K = 64 / 128` 个文件即止），或在 `holdout-r4` 检验 `H4` 开销护栏时在 Linux 与 Windows 双平台同时实测探针耗时。

