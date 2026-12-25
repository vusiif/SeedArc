# 20261225-mixed-by-share-neon-001：按比例混用两种配方加密双轴的前置评估

- 状态：**计划（脚本与实包读取自测已完成；等待按类型混用 `20261225-mixed-recipes-neon-001` 完成第 2–4 步及用户批准数据范围与上传后再执行）**
- 负责人：V2-F2 Agent（Gemini Neon）；关联 STATUS 任务：`V2-F2`（独立判定线，与按类型混用互不牵连）；分支：`try/mixed-recipes`
- 计划来源：[mixed-by-share-r0.md](../../ideas/mixed-by-share-r0.md)
- 起止时间（含时区）：尚未在印度运行补测。

## 1. 问题与背景

在 [AXIS-001](../20261223-tier-axis-main-001/record.md) 的 11 点双轴上，存在两处明显空当：
1. **空当 1**：`zstd-12` → `faster`（`zstd-15`）：时间跳 **2.95 倍**，体积小 1.6%；
2. **空当 2**：`faster`（`zstd-15`）→ `lzma2-5`：时间 1.33 倍，体积跳 **8.3%**。

五个官方标准档位保持不变；为让双轴更平滑、[默认位置](../../ideas/default-offset-r0.md)停得更准，本实验按严格顺序检验：
1. **先看单一配方够不够**：补测 `zstd-12`、`zstd-13`、`zstd-14`（填空当 1）以及复用/核对 `lzma2-1`、`lzma2-3`（填空当 2），能否直接填平空当而无需改格式；
2. **再看按比例混用划不划算**：若单一配方填不平，在同一套 32 MiB 分帧上按 `floor((i+1)·p) > floor(i·p)`（`p ∈ {1/4, 1/2, 3/4}`）混用 `zstd-9`/`zstd-15` 与 `zstd-15`/`lzma2-5`，是否“不吃亏且不被单配方支配”。

**与按类型混用（`mixed-recipes-r0`）完全分开判定、分开写结论**：一条停下不影响另一条；若两条均通过，合写一份 ADR-0036。

## 2. 预登记实验设计与判定标准（开跑前锁定，运行后不改）

### 2.1 格式与配方口径
- **格式**：统一 `--format sarc2 --front-tables off`，`--jobs auto`，2 次重复，记录 `schema = 1` JSONL（含 `encode_s`、`decode_s`、`encode_cpu_s`、`decode_cpu_s`、`jobs`、`jobs_limited_by`、`jobs_reduced_by_memory`）。
- **`/store` 对齐口径（开跑前由用户确认其一，整轮统一）**：
  - 选项 A（推荐，与双轴 AXIS-001 真实形态一致）：全部待测配方统一带 `/store`（`solid/<codec>/g1-r0/frame-32MiB/dedup/x86/store`）。
  - 选项 B（直接复用按类型混用第 2 步的 `zstd-9`、`zstd-15`、`lzma2-1`、`lzma2-3`、`lzma2-5` 整树记录）：全部不带 `/store`。
  - 无论选 A 或 B，每对混用配方两端均保持**完全相同的帧大小、分组、去重、过滤器与 `/store` 规则**；模拟前逐帧断言两包帧数与每帧 `(raw, group)` 完全一致，不一致即停止并报错。

### 2.2 数据集与 `≥ 8` 帧判定条件
- 按计划规定：**少于 8 帧的树只报告，不参与判定**（32 MiB 帧下约需 ≥ 256 MiB 去重后数据）。
- 正在跑的 M1–M14 中仅 `cargo`（256 MiB）和 `rustup`（245 MiB）接近 8 帧，其余 12 棵均 ≤ 128 MiB（≤ 4 帧）。
- **拟增补的 `≥ 8` 帧大树（零新下载，完全由印度现有 `dev040` + 已批 P1–P3 拼出，绝不碰 `holdout-*` / `g5-holdout-*`）**：
  - `S1`（`dup-all`，~519 MiB）：`cargo + rustup + npm`（同 AXIS-001）；
  - `S2`（`dev-all-large`，~500+ MiB）：`dev040` 全部 7 池汇总；
  - `S3`（`big-docs-db`，~320 MiB）：`linux-src + cargo(部分) + P1 HTML 文档 + P2/P3 SQLite/CSV/TSV + P1 EPUB/ZIP`；
  - `S4`（`big-bin-mixed`，~320 MiB）：`rustup + native-bin + P1 HTML + P2/P3 DB + P1 压缩包`；
  - 连同 `cargo` / `rustup` 一起构成至少 4–6 棵 `≥ 8` 帧的正式判定树，另附小树（`< 8` 帧）的只读报告。

### 2.3 三条预登记判定标准（全过才改格式）

1. **判定 1（单一配方够不够）**：
   - 在空当 1（`zstd-12` → `zstd-13` → `zstd-14` → `zstd-15`）和空当 2（`zstd-15` → `lzma2-1` → `lzma2-3` → `lzma2-5`）的 Pareto 单调链上，若**每一对相邻两点**跨树平均都已满足：
     - 时间比 `≤ 1.50×`，且
     - 体积差 `≤ 3.0%`，
   - 则结论为**只需向双轴添加单一配方点，不做按比例混用**。
2. **判定 2（不吃亏，仅对 `≥ 8` 帧的树判定）**：
   - 混合包模拟大小（精确读取 `SARCIDX2` 每帧压后字节按规则挑出后加容器头/索引/尾）相对两端按 `p` 线性插值的大小，**全部不超过 `+1.0%`**；
   - 混合包按分到原始字节比例推算的 CPU 时间 + 模拟大小，在所有参与判定的 `(树, 配方对, p)` 情形中，**至少 80% 不被任何单一配方严格支配**（即没有单一配方同时更小且更快）。
3. **判定 3（真的能用）**：
   - 仅当判定 1 指向“单一配方填不平”且判定 2 通过后，才编写最小研究程序逐帧真实压缩；实测墙钟时间不超过推算的 **+15%**，才进入 ADR-0036 写作。

## 3. 已准备好的工具与脚本（不改产品代码）

- [mixed_by_share_frames.py](../../scripts/mixed_by_share_frames.py)：纯 Python 标准库读取 `sarc2`（`SEEDARC1` + `SARCEND2` + `SARCAUX2` + `SARCIDX2`）每帧 `(raw, stored, group, codec, filter, dictionary)`，带 CRC32C 与总字节守恒校核；内置整数运算版 `floor((i+1)·p) > floor(i·p)` 模拟器与逐帧一致断言。
- [mixed_by_share_analyze.py](../../scripts/mixed_by_share_analyze.py)：自动计算判定 1、判定 2 与 `< 8` 帧隔离报告。
- [test_mixed_by_share.py](../../scripts/test_mixed_by_share.py)：单元测试 + 本机真实多帧 `sarc2` 归档解析与模拟验证。

## 4. 执行与原始结果

尚未运行印度补测。等待按类型混用（`20261225T121807Z-1c06c837`）完成第 2–4 步，并经用户确认 `/store` 口径、大树清单与上传许可后再启动。

## 5. 结论

尚无结论。
