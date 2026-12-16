# 离线参数搜索补充调研：时间–体积前沿与配方空间外参数边界（offline-param-search-r1-params）

- 日期：2026-12-15
- 执行：搜索 Agent（Gemini 4 Neon），任务 DEV-071，分支 `param-search`
- 状态：**纯调研与方案草案，未修改 `core/`，未运行任何新实验，不修改第一轮 [ops-headroom](../experiments/20261215-ops-headroom-main-001/record.md) 的预登记规则**。
- 关联：[offline-param-search-r0](offline-param-search-r0.md) §2.2、§6、§7；[preference-search-r1](preference-search-r1.md)；[codec-capabilities-r0](codec-capabilities-r0.md)。

## 1. 用户方向明确（2026-12-15）

用户明确指出：早期曾设想类似模拟退火的搜索，但压缩算法的能力特征本身是确定的——哪个算法和极限参数能压出最小的包一开始就基本明确；因此**后续搜索与选种的重点不应是盲目追求“打出最小的包”，而是“用较短的时间打出较小的包”**（即改善或自适应选择 **时间–体积 Pareto 前沿**）。

对本条研究线的直接影响：
1. 第一轮 `ops-headroom` 保持原样不改：其中 **Part P 的 $H_{\text{size}}$（墙钟 $\le 1.05\times$ 时的体积余量）与 $H_{\text{time}}$（字节 $\le$ 现行档时的时间余量）** 直接度量现行空间内的时间–体积前沿余量。
2. 第二轮及后续探索中，**中段与次优档（`fastest` / `faster` / `medium` / `smaller` 的速度–体积折中）**优先于不计时间代价的 `smallest` 极致微调。

## 2. 现行 `core/codec/` 参数边界核查（源码实查）

核查文件：`core/codec/lzma_sdk.cpp`、`core/codec/solid.cpp`、`core/codec/solid.hpp`、`core/solid/recipe.hpp`、`core/solid/tiers.cpp`、`third_party/lzma-sdk/C/LzmaEnc.c`、`third_party/lzma-sdk/C/LzmaEnc.h`。

### 2.1 格式 v1 解码兼容性（关键结论）

| 编解码器 | 解码端依赖（`core/codec/solid.cpp`） | 调整编码端隐藏参数是否破坏格式 v1 解码？ | 若采纳进正式配方需要的变更级别 |
| --- | --- | --- | --- |
| **LZMA2 原始流** | `decompress_solid_codec` 仅传入 `dict_size = solid_lzma2_dictionary(output.size())`，不要求容器额外存 `lc/lp/pb/fb/mc/mf`；LZMA2 首块流头自带 `(lc, lp, pb)` 属性字节 | **不改格式 v1 容器，现有解码器可直接解码**（需在研究探针中逐帧用 `decompress_solid_codec` 实测确认） | 扩展种子映射需新开 **映射修订**（**C 级**），以维持严格逐字节复现承诺 |
| **Zstandard** | `decompress_solid` 仅校核当前 Zstd 帧魔数、`windowSize <= 2^27`、精确单帧、无字典、`contentSize == output.size()` | **不改格式 v1 容器，现有解码器可直接解码**（前提 `windowLog <= 27`） | 同上，需新开 **映射修订**（**C 级**） |

### 2.2 现行代码锁定了哪些空间外参数

1. **LZMA2 SDK（`core/codec/lzma_sdk.cpp:45, 86-100`）**：
   - SeedArc 调用 liblzma 的 `lzma_lzma_preset(&options, level | (extreme ? LZMA_PRESET_EXTREME : 0U))`，再把结果抄入 `CLzma2EncProps`：
     - `lc` / `lp` / `pb`：全部预设均固定为 **`lc=3, lp=0, pb=2`**，从未随数据类型变化。
     - `algo` / `btMode` / `numHashBytes`：按 liblzma 预设粗粒度绑定（且 `has_sdk_match_finder` 仅允许 `HC4 / BT2 / BT3 / BT4`，未暴露 LZMA SDK 默认快模式的 `HC5`：`third_party/lzma-sdk/C/LzmaEnc.c:100`）。
     - **`fb`（`nice_len`）与 `mc`（匹配查找深度）存在巨大断层**：
       - 现行 `medium`（`lzma2-9e-sdk/frame-32MiB`）、`smaller`（`lzma2-9e-dict128MiB-sdk/frame-256MiB`）与 `smallest` 全部开了 `LZMA_PRESET_EXTREME`。
       - 在 `core/codec/lzma_sdk.cpp:97-99` 中，非 extreme 预设的 `depth == 0` 走 `mc = 16 + nice_len / 2`（例如 `fb=64` 时 `mc=48`，与 LZMA SDK `LzmaEncProps_Normalize` 一致）；而 `9e` 直接跳到 extreme 的高 `nice_len` 与深 `depth`（liblzma `9e` 为 `nice_len=273, depth=512`），中间的 `fb ∈ {64, 128, 273}` × `mc ∈ {32, 48, 64, 128, 256}` 完全未被探索。
2. **Zstandard（`core/codec/solid.cpp:52-60`）**：
   - 仅暴露 `ZSTD_c_compressionLevel`（1–19），同时强制把 `ZSTD_c_windowLog` 设为 `min(27, ceil(log2(frame_size)))`。
   - 对低级别（如 `fastest` 的 `zstd-3` / `frame-32MiB`），强制把窗口抬到 `25`（32 MiB）高于 level 3 默认窗口；对 `faster`（`zstd-15` / `frame-32MiB`），`strategy` / `searchLog` / `targetLength` / `chainLog` 均随单整数级别捆绑切换（`tiers.cpp:16-19` 已记录 `zstd-17` 切到更高策略后在不可压数据上耗时从 8.4 s 暴涨至 64.2 s）。

### 2.3 已证伪或用户已排除的方向（不再重复测试）

根据 [codec-capabilities-r0](codec-capabilities-r0.md)（DEV-033）、[preference-search-r1](preference-search-r1.md)（DEV-066 / 068 / 069 / 070）及 `STATUS.md` 记录：
- **不再测**：Zstd 20–22（被 LZMA2-9 支配）、强制开启 Zstd LDM（收益仅 0.04–0.26%）、新算法族（LZ4 / Brotli / bzip3 / PPMd / zpaq）、>256 MiB 大字典（用户 2026-12-13 明确不测）、按扩展名/文件名排序进帧（已判否）、整帧 BCJ（已判否，逐文件 x86 BCJ 已进入修订 5）、单凭抽样预测整包（E1 失败）、打包剩余时间预测（E2 放弃）。
- **低优先级提醒**：T3（DEV-069）已测得 `fastest`（`zstd-3`）编码本身只占整包墙钟的 14.5%（其余是 verify 31%、列目录 19%、CRC/dedup 17%、索引 11%）。因此调整极快档编码参数对端到端时间的杠杆极小，**时间–体积优化的主战场在 `faster` ↔ `medium` ↔ `smaller` 区间**。

## 3. 围绕“短时间、较小包”的空间外参数杠杆评估（待实测假设）

以下均为**待测量假设**，不作为已证实结论：

| 优先级 | 参数组 | 预期作用机制（假设） | 编码时间影响 | 归类与研究价值 |
| --- | --- | --- | --- | --- |
| **P1** | **LZMA2 SDK `fb` × `mc`（含 `algo`/`btMode`）** | 在 `9`（`fb=64, mc=48`）与 `9e`（`fb=273, mc=512`）之间存在宽阔的连续前沿；`medium` / `smaller` 直接用 `9e` 可能为了最后 0.2–0.5% 字节付出了 40–100% 的多余匹配查找时间 | **显著降低**（目标核心） | 最契合“用较短时间打出较小包”；可能找出**全局支配现行 `medium`/`smaller`** 或按数据特征选择更优 `mc/fb` 的点 |
| **P2** | **LZMA2 `(lc, lp, pb)`** | 文本/源码多为 1 字节对齐（`pb=0`, `lc=3/4`），结构化二进制多为 2/4 字节对齐（`lp=1/2, pb=1/2`）；打破全局写死 `(3,0,2)` | **近似 0 开销**（解码也近似 0） | 若在某类数据上带来 $\ge 0.5\%$ 体积下降，则属于**零时间代价的纯 Pareto 外推**；直接回答 r0 §7 第 3 项 |
| **P3** | **Zstd `windowLog` 解耦与中间策略参数** | 解耦低/中级 Zstd 强绑帧大小的 `windowLog`，以及检验 `zstd-12..16` 的 `strategy`/`targetLength` 在可压与不可压混合树上的时间–体积稳定性 | 中等（主要影响 `faster` 档及不可压数据退化） | 仅在第一轮 Part P 显示 `faster` 档存在明显余量或退化时纳入 |

## 4. 极小试探实验草案（`ops-codec-probe-r0`，暂不立项，待第一轮结论后定）

触发条件：等印度第一轮 `ops-headroom`（`20261215T044331Z-0978ab38`）分析完成后，由用户决定是否启动。无论第一轮在**现行空间内**是否找到余量，本试探回答的是**现行空间之外**的独立问题。

1. **工具边界**：不改 `libseedarc` 公共 API 或格式 v1；在 `research/tools/` 新增独立只读研究探针（复用 `core/solid/` 切帧与 `x86_filter` / `dedup` 后的真实帧流，或封装内部测试钩子），**每个候选流都必须经产品 `codec::decompress_solid_codec` 逐字节校验通过**。
2. **数据**：仅用 `dev040` 中 3–4 棵代表性纯池与混合树（例如 `cargo` 源码、`rustup` 二进制、`wiki-text` 文本、`mix-all` 混合），**严禁碰任何留出集**。
3. **试探网格（控制总耗时约 1–2 h，印度独占计时）**：
   - **子实验 A（`lc/lp/pb` 纯体积试探）**：固定 `medium`（32 MiB 帧）与 `smaller`（256 MiB 帧 / 128 MiB 字典）的编码器配置，扫描 8 组经典三元组（均满足 `lc + lp <= 4`）：
     `(3,0,2)` [默认基线]、`(3,0,0)`、`(4,0,0)`、`(3,0,1)`、`(2,1,2)`、`(2,2,2)`、`(1,2,2)`、`(0,4,2)`。
   - **子实验 B（`fb × mc` 时间–体积前沿试探）**：固定 `frame-32MiB`（`medium` 基线）与 `frame-256MiB dict128`（`smaller` 基线），测试 `(fb, mc)` 梯度：
     `(32, 32)`、`(64, 32)`、`(64, 48)` [=标准 `9`]、`(64, 128)`、`(128, 64)`、`(128, 128)`、`(128, 256)`、`(273, 64)`、`(273, 128)`、`(273, 256)`、`(273, 512)` [=现行 `9e`]，每点跑 2 次取较小墙钟。
4. **预登记止损门槛（草案，开测前定稿）**：
   - 沿用 r0 §5 / `ops-headroom` §3 同一把尺子：在至少一类数据上，相对现行 `medium` 或 `smaller` 达到 **墙钟 $\le 1.05\times$ 下体积省 $\ge 0.5\%$**，或 **体积 $\le$ 现行档下墙钟省 $\ge 10\%$**（或以 $<0.3\%$ 体积代价换取 $\ge 25\%$ 墙钟缩短，具体数值开测前由用户拍板）。
   - 未达门槛则明确记为负面结果，不扩大映射空间、不开新映射修订。
