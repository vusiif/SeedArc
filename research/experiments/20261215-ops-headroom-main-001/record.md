# 离线参数搜索第一轮：现行档位规则离搜到的最好配方还差多少（ops-headroom）

- 想法稿：[offline-param-search-r0](../../ideas/offline-param-search-r0.md)，见 §5 第 1 条和 §6 第 6 条。
- 用户：2026-12-15 说"现在可以开始，因为这个过程是一个长时间的过程，我目前的额度可以撑得住"。
- 执行：主 Agent（Claude）启动，搜索 Agent（Gemini 4 Neon，分支 `param-search`）接手取回与分析。只用研究集 dev040，不碰任何留出集，也不用公司数据。
- 状态：**已完成（2026-12-15），已取回、核对并清理远端工作区**。印度 `20261215T044331Z-0978ab38`，2026-12-15 04:43:48 UTC 启动，09:17:47 UTC 结束（`exit_code: 0`，总耗时 16 439 s / 4 h 34 min）。判定规则保持预登记原样，未修改。

## 1. 问题

现行规则（五档查表）给出的配方，比在它附近搜到的最好配方大多少？哪类数据差得多？

## 2. 方法（脚本：[ops_task.py](ops_task.py)）

- 机器与程序：印度独占运行，固定工具链 GCC 14。用 `main` 的源码构建 CLI，要求 0 警告。每个候选都用 `seedarc compress --recipe <配方> --jobs 4` 打包，接着跑 `seedarc verify`，再删掉包。每次记录完整归档字节数、墙钟时间、CPU 时间和峰值 RSS。
- 树（全部取自 dev040，逐文件核对 SHA）：
  - 纯池 7 个：cargo（Rust 源码）、rustup（工具链二进制）、npm（JS）、linux-src（C 源码）、native-bin（本机二进制）、silesia、wiki-text；
  - 混合 3 个，每个 128 MiB，按字节比例混合：
    - mix-text：cargo 50% / wiki-text 25% / linux-src 25%；
    - mix-bin：rustup 50% / native-bin 30% / cargo 20%；
    - mix-all：cargo 25% / rustup 25% / silesia 20% / native-bin 15% / wiki-text 15%。
  - 每个池内的文件按 `sha256("ops-r0:" + 路径)` 排序，依次取用，直到装满该池的份额。
- S 部分（只看字节，围绕 smallest）：
  - 基线：smallest 的配方 `lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86`；
  - 单因素邻居共 19 个：字典改为预设值或 128 MiB；帧改为 256 MiB 或 64 MiB；去掉 dedup；去掉 x86；编码器改用 liblzma；分组 k ∈ {2, 4, 8} × 规则 r ∈ {dir1, dir2, ext, size}；
  - 然后把每个因素里"比基线小"的最好取值合在一起，再对组合里的每个因素各做一次"去掉它"的变体；
  - 不测 512 MiB 字典：树都不超过 256 MiB，而且它的编码器内存超过印度的物理内存。
- P 部分（字节和时间，覆盖其余几档）：
  - zstd 1/3/6/9/12/15/17/19，以及 LZMA2-SDK 1/3/5/7/9/9e，都用帧 32 MiB；
  - zstd-3、zstd-15、lzma2-9e 再各测帧 16 MiB 和 128 MiB；
  - smaller 的配方另测一次；
  - 每个点跑两次，墙钟时间取较小值。

## 3. 判定规则（预登记）

对每棵树：

1. **smallest 的余量** H_S =（基线字节 − S 部分最小字节）÷ 基线字节。
2. **其余各档的余量**：对 smaller、medium、faster、fastest 这四个现行配方 T，分别计算
   - 体积余量 H_size =（T 的字节 − "墙钟 ≤ 1.05 × T 的墙钟"的候选里的最小字节）÷ T 的字节；
   - 时间余量 H_time = 1 −（"字节 ≤ T 的字节"的候选里的最短墙钟 ÷ T 的墙钟）。
3. 一棵树只要满足下面任一条，就记为"**有可学的余量**"：
   - H_S ≥ 0.5%；
   - 任一档的 H_size ≥ 0.5%；
   - 任一档的 H_time ≥ 10%。
4. 结论按树分别报告。如果 10 棵树都没有可学的余量，学习式选种（想法稿 §6）这一轮就到此为止。哪类数据有余量，下一轮就围绕那几类加密搜索，并开始设计特征。
5. 本轮是研究集上的探索，只回答"值不值得继续"。结果不能直接改规则；要改规则，按想法稿 §5 第 2–3 条走。

## 4. 限制（事先已知）

- 只搜了邻域，没有穷举配方空间：配方共 148 944 个，一个候选就是一次整包压缩。
- 时间只测两次，只在一台机器上测。H_time 用了 10% 这样较宽的门槛，就是为了避开测量噪声。
- dev040 只覆盖开发者机器上这几类数据，媒体、文档类偏少。

## 5. 运行

- 源码：`main` `3a6af08`，`source.zip` 3 236 747 B（SHA256 前缀 `d4af37d5f1d5`）；`ops_task.py` 前缀 `46568909e95c`。独占运行，时限 12 h，磁盘预算 6 GiB。上传 3 250 543 B，用时 10.4 s。
- 本机冒烟（WSL GCC 构建的 CLI，用很小的假数据池，`OPS_QUICK=1`）：退出码 0，110 次压缩加 verify 全部成功。
- 取回与核对（2026-12-15，用户明确授权下载与清理）：`in_task.py fetch` 取回 `34 988 B`（用时 `17.431 s`，SHA256 `346f7794a9791aa0…`，已记入本机 `research/local/transfer-log.jsonl`）。原始指标与汇总归档于 [raw.jsonl](results/india/raw.jsonl) 和 [summary.json](results/india/summary.json)，分析脚本为 [analyze.py](analyze.py)。
- 运行环境实录：`vps-in1` / `AMD EPYC 7K62 48-Core Processor`（4 vCPU），GCC 14 Release 构建 0 警告，CLI SHA256 `3fb0e6795da8…`。

## 6. 完整性核对与预登记判定（按 §3，不得修改）

### 6.1 完整性与重复噪声
- `python -I -B analyze.py results/india/raw.jsonl --json-out results/india/summary.json` 退出码 **0**。
- `build` 退出码 0、警告 0；`end.failures` 为空；全部 **625 / 625** 条 `eval` 行 `compress.exit == 0`、`verify_exit == 0` 且字节有效；Part P 全部 **210 / 210** 对重复运行的归档长度一致（2026-12-26 更正：原写“逐字节一致”，但脚本只比较了长度，没有比较内容）。
- Part P 重复测量噪声（`max/min`，210 对）：中位 **1.0257×**，最大 **1.3249×**，超 5% 计 57 对，超 10% 计 18 对（所有达标的时间余量均在 11.97%–71.79%）。

### 6.2 每棵树预登记判定总表

| 树 | 原始大小 | smallest $H_S$ | smaller ($H_{\text{size}}$ / $H_{\text{time}}$) | medium ($H_{\text{size}}$ / $H_{\text{time}}$) | faster ($H_{\text{size}}$ / $H_{\text{time}}$) | fastest ($H_{\text{size}}$ / $H_{\text{time}}$) | 判定 | 触发项 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `cargo` | 256.00 MiB | 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 无余量 | - |
| `rustup` | 245.42 MiB | 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | **2.20%** / **36.77%** | 0.00% / 0.00% | **有余量** | `faster:H_size`, `faster:H_time` |
| `npm` | 18.09 MiB | 0.00% | 0.00% / 3.83% | 0.05% / 0.00% | 0.00% / 1.07% | 0.00% / 0.00% | 无余量 | - |
| `linux-src` | 48.00 MiB | 0.00% | 0.00% / 6.59% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 无余量 | - |
| `native-bin` | 63.97 MiB | 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 无余量 | - |
| `silesia` | 70.94 MiB | 0.00% | 0.01% / **49.83%** | 0.00% / 0.00% | **8.25%** / 0.00% | 0.00% / 0.00% | **有余量** | `smaller:H_time`, `faster:H_size` |
| `wiki-text` | 47.68 MiB | 0.00% | 0.00% / 2.03% | 0.00% / 0.00% | **8.31%** / **29.58%** | 0.00% / 0.00% | **有余量** | `faster:H_size`, `faster:H_time` |
| `mix-text` | 127.47 MiB | 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 无余量 | - |
| `mix-bin` | 127.99 MiB | 0.00% | 0.00% / 0.00% | **3.57%** / **11.97%** | **6.48%** / **71.79%** | 0.00% / 0.00% | **有余量** | `medium:H_size`, `medium:H_time`, `faster:H_size`, `faster:H_time` |
| `mix-all` | 120.54 MiB | 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 0.00% / 0.00% | 无余量 | - |

### 6.3 达标项的胜出配方明细

| 树 | 档位 | 现行字节 / 墙钟 | 胜出配方（$H_{\text{size}}$ / $H_{\text{time}}$） | 胜出字节 / 墙钟 | 余量 |
| --- | --- | --- | --- | --- | --- |
| `rustup` | `faster` | 62,684,955 B / 10.280 s | `lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86` | 61,305,747 B / 6.500 s | **−2.20% 体积，−36.77% 墙钟**（严格支配） |
| `silesia` | `smaller` | 11,343,989 B / 38.205 s | `lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86` | 11,343,273 B / 19.168 s | **−0.01% 体积，−49.83% 墙钟**（树 < 256 MiB 时单帧失去并行） |
| `silesia` | `faster` | 13,219,610 B / 9.146 s | `lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86` | 12,128,891 B / 9.354 s | **−8.25% 体积**（墙钟 +2.27%，在 1.05× 内） |
| `wiki-text` | `faster` | 14,594,673 B / 20.623 s | `lzma2-9e-sdk/g1-r0/frame-16MiB/dedup/x86` | 13,381,813 B / 14.523 s | **−8.31% 体积，−29.58% 墙钟**（严格支配） |
| `mix-bin` | `medium` | 21,418,552 B / 20.198 s | `lzma2-9e-sdk/g1-r0/frame-16MiB/dedup/x86` | 20,653,897 B / 17.781 s | **−3.57% 体积，−11.97% 墙钟**（严格支配） |
| `mix-bin` | `faster` | 25,999,588 B / 10.187 s | $H_{\text{size}}$: `lzma2-3-sdk/frame-32MiB`; $H_{\text{time}}$: `lzma2-1-sdk/frame-32MiB` | 24,315,720 B / 6.542 s; 25,794,705 B / 2.874 s | **−6.48% 体积（且快 35.8%）/ −71.79% 墙钟**（双严格支配） |

### 6.4 结论
按 §3 预登记判定：**4 / 10 棵树（`rustup`、`silesia`、`wiki-text`、`mix-bin`）达到可学余量门槛**，判定为**存在可学余量**，值得进入第二轮设计与特征学习。

## 7. 探索性诊断（不改判定，仅供第二轮设计参考）

1. **`smallest` 与 `fastest` 均无余量（10/10 树为 0.00%）**：
   - Part S 中所有 19 个单因素邻居（含分组 `g2/g4/g8 × dir1/dir2/ext/size`、去掉 dedup/x86、换 liblzma、改帧或字典）最大仅比 `smallest` 省 404 B（`mix-text`），印证“极致最小配方已知、无须在现行空间内搜索”。
   - 全部余量均集中在**中段的时间–体积折中档（主要是 `faster`，以及 `mix-bin` 的 `medium` 与小树上的 `smaller`）**。
2. **现行 `faster`（`zstd-15/frame-32MiB`）在二进制与综合树上被低级 LZMA2-SDK 大幅支配**：
   - `rustup` 与 `mix-bin` 上，`lzma2-1-sdk` / `lzma2-3-sdk` 比 `zstd-15` 同时更小且快 36%–72%；`silesia` 上 `lzma2-5-sdk` 同时间小 8.25%。
   - **重要警惕**：本轮 10 棵树均来自可压数据 `dev040`，尚未包含不可压数据（`hard` / 媒体）。第二轮必须补入不可压占比梯度，检查低级 LZMA2-SDK 与 `zstd-15` 在高不可压树上的速度是否反转。
3. **帧大小与并行度耦合**：
   - 当输入树总大小接近或小于帧上限（如 `silesia` 71 MiB 对 `smaller` 256 MiB 帧、`wiki-text` 48 MiB 对 32 MiB 帧）时，较小的帧（32 MiB / 16 MiB）在 `--jobs 4` 下能解锁更多并发帧而显著提速；同时 `mix-bin` 上 16 MiB 帧还反常比 32 MiB 小 3.57%（疑似延续 T2 的帧边界效应，需在第二轮多树统计确认是否稳定）。
4. **`medium` 附近 `lzma2-9` vs `lzma2-9e` 的时间断崖实测**：
   - 同为 `frame-32MiB` 时，`lzma2-9-sdk`（`fb=64, mc=48`）相对 `lzma2-9e-sdk`（`fb=273, mc=512`）在 10 棵树上普遍快 **13%–56%**（`native-bin` 快 56.0% / +2.20% 体积，`silesia` 快 38.6% / +3.04%，`cargo` 快 34.0% / +1.92%，`mix-bin` 快 20.4% / +0.95%，`rustup` 快 20.2% / +0.50%，`mix-all` 快 13.2% / +0.49%），支撑 [offline-param-search-r1-params.md](../../ideas/offline-param-search-r1-params.md) 中对 `fb × mc` 中间梯度的试探假设。

