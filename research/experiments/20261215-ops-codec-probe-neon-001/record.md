# 离线参数搜索第二轮（路线 B）：LZMA2 空间外参数快探（`ops-codec-probe-r0`）

- 想法稿：[offline-param-search-r0](../../ideas/offline-param-search-r0.md) §2.2、§7；[offline-param-search-r1-params](../../ideas/offline-param-search-r1-params.md) §3–§4。
- 上游依据：第一轮 [ops-headroom](../20261215-ops-headroom-main-001/record.md) 证实 `smallest`/`fastest` 在现行空间内余量为 0%，全部余量集中在时间–体积中段；且实测 `lzma2-9-sdk`（`fb=64, mc=48`）比 `lzma2-9e-sdk`（`fb=273, mc=512`）快 **13%–56%**。用户 2026-12-15 明确方向：优先研究“用较短时间打出较小包”（尤其 `medium` 附近），先做路线 B 空间外参数快探。
- 执行：搜索 Agent（Gemini 4 Neon，分支 `param-search`）。**不修改 `core/` 产品代码或格式 v1**；仅用研究集 `dev040`（及用户另行批准的公开中文语料，如启用），严禁碰任何留出集与公司数据。
- 状态：**运行中（2026-12-15）**。印度 `vps-in1` 独占任务 `20261215T104940Z-fc2ce4a1`，2026-12-15 10:49 UTC 起，时限 6 h，磁盘预算 6 GiB，预估约 1.9–2.2 h。以下 §3 判定规则在开跑前固定，开跑后不再修改。

## 1. 要回答的问题

1. **子实验 A（`(lc, lp, pb)` 零时间开销体积移位）**：打破全部预设写死的 `(3, 0, 2)`，在源码、二进制、文本与混合树上，能否在几乎不增耗时的前提下稳定省出 $\ge 0.5\%$ 的帧字节？
2. **子实验 B（`medium` 32 MiB 帧的 `fb × mc` 与 `hc5` 时间–体积前沿）**：在 `lzma2-9`（`fb=64, mc=48`）与 `lzma2-9e`（`fb=273, mc=512`）的 13%–56% 时间断崖之间，是否存在中间 `(fb, mc)` 拐点能明显改善时间–体积折中？LZMA SDK 原生快模式 `hc5` 是否优于现行 `hc4`？
3. **子实验 C（`smaller` 256 MiB 帧 / 128 MiB 字典的 `fb × mc` 前沿）**：在大帧大字典的 `smaller` 档上，同样的 `fb × mc` 拐点是否成立？
4. **格式 v1 解码兼容实证**：上述全部空间外编码参数产出的原始 LZMA2 帧，能否 100% 经现有产品 `codec::decompress_solid_codec` 无改动逐字节解回并通过逆 x86 过滤核对？

## 2. 方法（工具：[codec_probe.cpp](codec_probe.cpp)，运行器：[probe_task.py](probe_task.py)）

- **工具与自检**：
  - 独立研究程序 `ops_codec_probe` 放于本实验目录，链接 `libseedarc` 与 `seedarc_lzma_sdk_c`，**不修改任何 `core/` 源码**。
  - 帧切分、整文件去重与逐文件 x86 BCJ 过滤严格复刻 `core/solid/layout.cpp` 与 `core/solid/encode.cpp`（直接调用 `codec::x86_filter_applies` / `x86_filter_encode` / `x86_filter_decode`）。
  - **逐字节一致性自检（`--self-check`）**：正式测量前，在真实树帧上对比 `ops_codec_probe` 的默认基线参数与产品 `codec::compress_lzma2_sdk`（`9e` 32 MiB、`9` 32 MiB、`9e` dict128 256 MiB），要求**逐帧逐字节完全相等**，否则中止。
  - **逐帧往返核对**：每次测量都用产品 `codec::decompress_solid_codec` 解回每帧并与原始拼接缓冲逐字节比对，且对所有过滤文件做逆 x86 核对；任一帧失败即判运行失败。
- **机器与计时**：印度 `vps-in1` 独占运行，固定 GCC 14 + vcpkg 工具链（0 警告），所有测量使用 `--jobs 4`；子实验 B / C 每点跑 2 次，墙钟取较小值。
- **数据树**（全部为研究集，严禁碰留出集）：
  - 印度 `dev040` 6 棵主树（逐文件核对 SHA256，与第一轮同源）：`cargo`（256 MiB）、`rustup`（245 MiB）、`native-bin`（64 MiB）、`silesia`（71 MiB）、`wiki-text`（48 MiB）、`mix-bin`（128 MiB，同第一轮 `ops-r0:` 规则）；
  - 经用户 2026-12-15 同意在印度直拉的两份公开许可中文文本树（固定提交，任务内记录 tarball 与文件清单 SHA256，纳入子实验 A 与 B）：
    - `zh-docs`：`python/python-docs-zh-cn` 固定提交 `f2c15589cd7a`（CC0-1.0，全量 `.po` 约 28.7 MB，中英双语技术文档）；
    - `zh-json`：`chinese-poetry/chinese-poetry` 固定提交 `b8594f81a897`（MIT，按 `sha256("ops-zh-r0:" + relpath)` 排序截取 48 MiB 纯 UTF-8 中文 `.json`，与 `wiki-text` 48 MiB 同体量对照）。
- **测试网格**：
  - **子实验 A（`(lc, lp, pb)`，`medium` 32 MiB 帧，`fb=273, mc=512`，每点 1 次，基线 `(3,0,2)` 同时有 B 的 2 次）**：
    9 组经典三元组（均满足 `lc + lp <= 4`）：`(3,0,2)` [基线]、`(3,0,0)`、`(4,0,0)`、`(4,0,2)`、`(3,0,1)`、`(2,1,2)`、`(2,2,2)`、`(1,2,2)`、`(0,4,2)`。
  - **子实验 B（`fb × mc` + `hc4/hc5`，`medium` 32 MiB 帧，`lc=3, lp=0, pb=2`，每点 2 次）**：
    - `bt4`（`algo=1, bt=1, hb=4`）12 点：`(32,32)`、`(64,32)`、`(64,48)` [=`lzma2-9`]、`(64,128)`、`(128,48)`、`(128,64)`、`(128,128)`、`(128,256)`、`(273,64)`、`(273,128)`、`(273,256)`、`(273,512)` [=`lzma2-9e` `medium`]；
    - 快模式 2 点：`hc4`（`algo=0, bt=0, hb=4, fb=64, mc=32`）与 `hc5`（`algo=0, bt=0, hb=5, fb=64, mc=32`）。
  - **子实验 C（`fb × mc`，`smaller` 256 MiB 帧 / 128 MiB 字典，3 棵 $\ge 128$ MiB 树：`cargo`、`rustup`、`mix-bin`，每点 2 次）**：
    7 点：`(64,48)` [=`9`]、`(64,128)`、`(128,64)`、`(128,128)`、`(128,256)`、`(273,128)`、`(273,512)` [=`9e` `smaller`]。

## 3. 预登记判定规则（开跑前固定，不得修改）

以**压缩后总帧字节数**（`compressed_frame_bytes`）与**编码墙钟时间**（`encode_wall_s`，2 次取较小值）度量：

1. **子实验 A（`(lc, lp, pb)` 门槛）**：
   - 对每棵树计算 $G_{\text{lcpb}} = (\text{基线 }(3,0,2)\text{ 字节} - \text{候选字节}) / \text{基线字节}$。
   - 存在至少一棵树上某组 `(lc, lp, pb)` 满足 **$G_{\text{lcpb}} \ge 0.5\%$**（精确整数判断 `diff * 200 >= base`）且编码墙钟不慢于基线 5%（或归为纯体积候选留待复测计时），则判定 **`lc/lp/pb` 值得纳入后续映射候选**；否则判定为无足够收益、不扩映射。
2. **子实验 B / C（`fb × mc` 拐点门槛，分别评估 `medium` 与 `smaller`）**：
   - 若存在某个空间外 `(fb, mc)` 点满足下面任一条，则判定 **`fb × mc` 值得纳入后续映射候选**：
     - **严格支配**：在至少 1 棵树上相对 `9` 或 `9e` 满足“墙钟 $\le 1.05\times$ 下省字节 $\ge 0.5\%$”或“字节 $\le$ 基线下省墙钟 $\ge 10\%$”；
     - **跨树拐点收益（短时间打较小包核心门槛）**：在至少 **3 棵树**（子实验 C 为至少 **2/3 棵树**）上，同一组 `(fb, mc)` 同时满足：**相对 `9e` 墙钟缩短 $\ge 25\%$** 且 **字节增幅 $\le +0.5\%$**。
   - **快模式 `hc5` vs `hc4`**：若 `hc5` 在至少 2 棵树上相对 `hc4` 满足“墙钟 $\le 1.05\times$ 下省字节 $\ge 0.5\%$”或“字节 $\le$ 下省墙钟 $\ge 10\%$”，记为值得关注。
3. **本轮性质与上限**：
   - 本轮是 `dev040` 上的空间外可行性快探；即便达标也**不直接改产品或映射**，任何正式采纳均需走第二轮完整特征/不可压评估、新建留出集一次性复验以及 C 级映射修订审批。
   - 所有失败、超时、无收益结果照实保留。

## 4. 限制（事先已知）

- `ops_codec_probe` 测的是去重、x86 过滤后的**帧字节总和与帧编码墙钟**，不含归档 trailer 压缩与磁盘写出（trailer 大小不随 `lc/lp/pb/fb/mc` 变化，固定差值由 `--self-check` 验证）。
- 仅在 `dev040` 6 棵树（加可选 `zh-text`）上探索，不含不可压媒体；不可压数据表现留待路线 A/后续统一评估。
- `fb × mc` 仅做 2 次重复，存在一定计时噪声（第一轮中位噪声 2.6%），故拐点门槛设在 25% 墙钟缩短以远高于噪声带。

## 5. 运行

- 源码与输入：`source.zip`（`git archive main` 最小构建集，`1 356 644 B`，SHA256 前缀 `02cbce2f780c`）、`codec_probe.cpp`（`21 998 B`，`5832daaf552a`）、`probe_task.py`（`18 442 B`，`8aa4f5474ce7`）、`probe_task.sh`（`217 B`，`fc9d3a2164fd`），合计上传 `1 397 301 B`，用时 `8.186 s`（已记入本机 `research/local/transfer-log.jsonl`）。
- 本地冒烟（WSL GCC 15 Release，`-Wall -Wextra -Wpedantic -Werror` 0 警告）：`--self-check` 3 组与产品 `codec::compress_lzma2_sdk` 逐字节一致；`OPS_QUICK=1` 全流程 90 次评测 + `analyze.py` 完整性校验全过。
- 首次提交失败记录：`20261215T104009Z-717011e4`（10:40 UTC）运行 28 s 后 `exit 1`，根因是 `probe_task.py` 用 `*libseedarc*.a` 通配时误匹配 `libseedarc_lzma_sdk_c.a` 漏传 `liblibseedarc.a`，导致链接报未定义引用；已取回日志（16.1 s）并 `clean`。
- 修正重跑：`probe_task.py`（SHA256 前缀 `a3ca35778997`）改为精确路径 `build/core/liblibseedarc.a` 与 `libseedarc_lzma_sdk_c.a`，上传 `1 397 301 B` 用时 `11.809 s`（记入 `transfer-log.jsonl`）；印度 `vps-in1` `20261215T104940Z-fc2ce4a1`（独占，6 h / 6 GiB，2026-12-15 10:49 UTC 启动，运行中）。

