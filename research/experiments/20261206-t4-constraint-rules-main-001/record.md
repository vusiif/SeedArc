# 20261206-t4-constraint-rules-main-001：约束规则会不会选出明显更差的配方（T4）

状态：**已完成：24 中 20 通过；4 个超过 1%，原因已查明，规则全部保留（快解压 128 MiB 帧由用户 2026-12-06 决定保留）**（用户 2026-12-06 "Approve, run it"、"Yes, upload and start"、取回"可以"）
负责人：主 Agent（Claude）；关联 STATUS 任务：约束规则与 T4（[偏好搜索 r1](../../ideas/preference-search-r1.md) §6 T4；规则见 [ADR-0013 修订 2](../../../docs/decisions/0013-preference-tiers.md)，规则修订 1）；起止时间：2026-12-06 起。

## 问题与假设

- **问题**：约束规则（规则修订 1）在每条约束下选出的配方，会不会比"同一约束下只改一个字段的邻居"明显大？
- **假设（可证伪）**：每个情形、每棵树，规则选出的配方的完整归档字节数不超过最好的邻居 1%。
- **运行前已经能预见的风险（猜想）**：
  - 提取上限取最大帧：在 dev 数据上 64 MiB 帧可能比 32 MiB 大约 2%（T2：帧边界拆开相关文件，与数据有关）。
  - 压缩内存上限先降字典、再降帧，可能不是同样内存下最小的组合。
- 不做文献检索；这是本项目规则的内部检验。

## 设计

### 情形（8 个，每个是一档加一条约束）

规则选出的配方由 core 的 CLI 给出（在一个单文件目录上打包读出），见 [plan.json](plan.json)：

| 情形 | 档 + 约束 | 规则选出 |
| --- | --- | --- |
| fd-medium | 常规 + `--fast-decode` | `zstd-19`，128 MiB 帧 |
| z64-smallest | 最小 + `--max-extract 64 MiB` | `lzma2-9e-sdk`，64 MiB 帧 |
| z128-smaller | 较小 + `--max-extract 128 MiB` | `lzma2-9e-dict128MiB-sdk`，128 MiB 帧 |
| d1g-smallest | 最小 + `--max-decode-memory 1 GiB` | `lzma2-9e-dict256MiB-sdk`，256 MiB 帧 |
| d512-smallest | 最小 + `--max-decode-memory 512 MiB` | `lzma2-9e-dict128MiB-sdk`，128 MiB 帧 |
| m4g-smallest | 最小 + `--max-pack-memory 4 GiB` | `lzma2-9e-sdk`，整帧 |
| m2g-smallest | 最小 + `--max-pack-memory 2 GiB` | `lzma2-9e-sdk`，256 MiB 帧 |
| m1g-smaller | 较小 + `--max-pack-memory 1 GiB` | `lzma2-9e-sdk`，64 MiB 帧 |

（配方都是 `g1-r0` 和 `dedup`，表里省略。）

### 邻居（运行前由 [t4_plan.py](t4_plan.py) 生成并固定在 plan.json）

- 每次只改一个字段：帧上 / 下一档；LZMA2 字典上 / 下一档；级别上 / 下一级；LZMA2 extreme 开 / 关。
- 帧降低时，字典按规则同样降到不超过帧；字典大于帧的配方与截断后字节相同，不算新邻居；映射里没有的配方去掉。
- 只保留**满足同一约束**的邻居，判断用规则自己的估计（研究工具新加的只读命令 `recipe-estimate`，调用 core 的 `recipe_decode_memory` / `recipe_pack_memory`）。被约束排除的邻居及其估计值也记在 plan.json 里。
- 共 22 个不同的配方；每个情形 3–4 个邻居。

### 数据与测量

- dev 数据集 [dup-local-dev-r1](../../datasets/dup-local-dev-r1.md) 的三棵树 all、cargo、rustup，用印度服务器上已有的副本（逐文件按清单核对 SHA256），**不上传新数据**。
- 每个配方在每棵树上打一次包（`seedarc compress 树 -o 包 --recipe 配方`，`--jobs` 自动；字节与 worker 数无关，所以一轮就够）。记完整归档字节数和 SHA256，规则选出的配方另跑 `verify`。时间、CPU、maxrss 也记，但不参与判定。
- 先在印度上用同样的档和约束重算规则选出的配方，必须与 plan.json（Windows 上算的）一致，否则停止。
- 代码：工作树（未提交）的 core、CLI、测试、研究工具，基于提交 `d5a171c`；源码 zip 用临时索引从工作树打成（不改动真实索引），路径与 E2 相同。
- 环境：印度独占任务，P6 的固定工具链，Release，构建要求 0 警告，跑短 CTest。预算：估计 4–6 h，任务上限 12 h。

### 判定（运行前固定）

- 差距 = 规则选出的字节数 ÷ 满足同一约束的最好邻居的字节数 − 1。
- **通过**：8 个情形 × 3 棵树都在 1% 以内。
- 超过 1% 的：要么写出明确原因（例如数据相关的帧边界），要么改规则（新规则修订）；不在本次实验里事后放宽判定。

## 复现命令

- 计划（本机）：`python -I -B t4_plan.py build/msvc-vs2026-release/cli/Release/seedarc.exe build/msvc-sdk/research/tools/Release/seedarc_append4_study.exe plan.json`
- 印度：`in_task.py prepare --script task.sh --input-dir <输入> --exclusive --hours 12`，然后 `start`；task.sh 只运行 `python3 -B t4_india.py`。
- 分析：`python -I -B t4_analyze.py plan.json raw-india.jsonl analysis.json`

## 冒烟测试（本机，不进入结果）

只用 3 个 zstd-19 配方、rustup 和 cargo 两棵树：t4_run.py 全部退出码 0；分析脚本在缺邻居时如期报错（冒烟计划故意删了 zstd-18）。

## 执行与原始结果

- 任务 12:57–15:04 UTC（2 h 6 min，估计 4–6 h；测量本身 7 411 s），退出码 0，日志 2 505 B 未截断。GCC Release 0 警告，短 CTest 37/37 通过。
- 印度上重算的 8 个规则选择与 plan.json 完全一致（[picks-india.json](picks-india.json)）：规则在 Windows 和 Linux 上选出同一配方。
- 66 次打包全部退出码 0，规则选出的 24 次 `verify` 全部通过。原始数据 [raw-india.jsonl](raw-india.jsonl)（`2eedc59a…`），环境 [environment-india.json](environment-india.json)，分析 [analysis.json](analysis.json)（`049a53f5…`）。
- 结果包 1 444 876 B，SHA256 `dd4a3839…`，经用户"可以"后取回，用 24.2 s（已记传输日志）。印度任务的 work / tmp 已清理。

启动记录：印度任务 `20261206T125653Z-679403a6`（独占，上限 12 h，磁盘预算 2 GiB），2026-12-06 12:57 UTC 启动。上传 5 个文件、1 570 296 B，用 45.3 s（含 RPC）。输入 SHA256：source.zip `d3dc3473…`，plan.json `2ee265a7…`，t4_india.py `7f0ed70c…`，t4_run.py `ee68ddb8…`，task.sh `83c780c4…`。

## 分析与结论

`python -I -B t4_analyze.py plan.json raw-india.jsonl analysis.json`：**24 个"情形 × 树"中 20 个通过，4 个超过 1%。**

| 情形 | all | cargo | rustup | 最好的邻居 |
| --- | ---: | ---: | ---: | --- |
| fd-medium | **+4.49%** | +0.38% | **+6.02%** | 帧 128 → 256 MiB |
| z64-smallest | **+2.01%** | −0.20% | −0.47% | all：帧 64 → 32 MiB |
| z128-smaller | 0.00% | 0.00% | 0.00% | 级别 9 → 8（字节相同） |
| d1g-smallest | 0.00% | 0.00% | 0.00% | 级别 9 → 8（差几个字节） |
| d512-smallest | 0.00% | 0.00% | 0.00% | 级别 9 → 8（字节相同） |
| m4g-smallest | −0.69% | 0.00% | 0.00% | 规则选的最小 |
| m2g-smallest | −0.86% | −0.51% | −0.53% | 规则选的最小 |
| m1g-smaller | **+2.01%** | −0.20% | −0.47% | all：帧 64 → 32 MiB |

（差距为负：规则选出的就是最小的。级别 8 和 9 在显式字典或帧已截断时只差字典大小，所以字节相同或几乎相同。）

**超过 1% 的两类，原因：**

1. **快解压换成的 Zstd 帧太小（规则表的问题）**。zstd-19 在三种帧下（印度，字节 / 打包时间）：

   | 树 | 64 MiB | 128 MiB（规则） | 256 MiB |
   | --- | --- | --- | --- |
   | all | 83 266 381 / 80 s | 76 555 988 / 84 s | 73 267 959 / 143 s |
   | cargo | 21 669 117 / 48 s | 19 607 950 / 81 s | 19 533 194 / 138 s |
   | rustup | 56 687 121 / 34 s | 54 697 074 / 78 s | 51 591 193 / 143 s |

   256 MiB 帧在 all 上 73.27 MB，与常规档本身（LZMA2，73.5 MB）几乎一样大，代价是打包慢约 1.7 倍、单文件提取最多要解 256 MiB、解压内存约翻倍。DEV-068 只测过 zstd-19 的 128 MiB，没有测 256 MiB，所以规则表选了 128。这是规则表的取值问题，不是数据偶然。**用户 2026-12-06 决定保留 128 MiB**（"保留 128 MiB"）：快解压求的是解得快、内存少、单文件提取粒度细，256 MiB 在这三项和打包时间上都更差；要体积的用户可以不加 `--fast-decode`，用常规档或更小的档。规则修订号仍为 1，不改代码。

2. **64 MiB 帧比 32 MiB 大约 2%，只在 all 树**（z64-smallest、m1g-smaller 选的是同一个配方）。这就是 T2（DEV-070）查明的现象：64 MiB 的帧边界拆开了 rustup 两套几乎相同的工具链。cargo、rustup 单独打包时 64 MiB 照常更小。运行前已预见；原因与数据有关，换一份数据会出现在别的帧大小上。按用户选定的"取不超过 Z 的最大帧"，**保留规则**，把原因写在这里。

**其余结论**：
- 解压内存、压缩内存两条规则在三棵树上都是最小或与最好邻居相差不到 0.01%；"先降字典再降帧"在 2 GiB、4 GiB 下没有吃亏（被估计排除的"字典大一档"本来就放不下）。
- 提取上限 128 MiB 的较小档没有问题。

**限制**：只有 dev 数据三棵树（all 包含另两棵），每个情形只测了一组约束值；邻居只改一个字段，不排除两个字段同时改更好；时间只测一次，仅作参考。
