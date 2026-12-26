# 20261225-history-timing-neon-001：带历史的包（V2-F1）第 3 步耗时与内存测量

状态：**已完成（2026-12-26，印度服务器独占运行，主判定全部通过）**。
负责人：V2-F1 执行 Agent（Gemini Neon）；关联 STATUS 任务：`V2-F1`；起止时间（含时区）：2026-12-26T05:39:32Z – 2026-12-26T06:38:49Z（UTC，耗时 59m17s；北京时间 13:39–14:38）。

## 问题、假设与相关工作

承接第 2 步大小测量（[20261225-history-size-neon-001](../20261225-history-size-neon-001/record.md)），按 [archive-history-r0](../../ideas/archive-history-r0.md) 第 3 节，在不修改产品代码的前提下，回答第 3 个问题：

- 连续存入 21 次历史以后，从增量历史包 B 中取回最新快照（`s21`）会比直接解压完整包 `A_s21` 慢多少？峰值内存占多少？

同时顺带观测（不设门槛，仅作设计参考）：

- 跳过落盘重读（`--no-recheck`）后的纯解码/写盘耗时比例；
- 取回中间历史快照（`s11`）的耗时；
- 末次增量原地续写（`append --in-place --into s21`）相比重新打完整包 `A_s21` 的写入加速；
- `verify`、`list`、`describe` 在 21 代包 B 与单代包 `A_s21` 上的开销差异。

## 实验设计（开跑前锁定，之后不改）

1. **运行环境与独占要求**：在印度 Linux 服务器上以 `in-long-task` **独占模式**（`--exclusive`，无其他并发任务，4 逻辑处理器、`--jobs 4`、GCC 14 Release）运行，使用 `--disk-gib 6`（工作目录含编译与 S3 临时解压）。每次上传、下载前均须先征得用户同意。
2. **容器与选项**：与第 2 步完全一致——`--format sarc2 --front-tables off`，B 每次续写均用 `append --in-place --into s{k:02d}` 并显式指定 `--tier`（`fastest` 与 `medium` 两档）。
3. **数据集**：沿用第 2 步的 S1 / S2 / S3（各 21 快照，`f5c9cb4` 与 `S3_SEED=20261225`）。S3 为合成数据，单独报告，不参与主判定。
4. **轮次、预热与顺序**：
   - 先完整构建并 `verify` 四个静态测试包（`A_s11`、`A_s21`、`B_s20`、`B_s21`），不计入计时；
   - 每组（数据集 × 档位）先执行 **1 轮预热**（预热轮顺便核对 `extract_a_last`、`extract_b_latest_paths`、`extract_a_mid`、`extract_b_mid_paths` 解出文件的逐字节 SHA-256 完整性，校验不计入计时）；
   - 随后执行 **3 轮正式计时**，奇数轮先测 A 后测 B，偶数轮先测 B 后测 A（交替消除缓存与温度漂移）；
   - 每轮记录墙钟秒数（取 3 轮中位数）与峰值常驻内存 RSS（Linux `os.wait4` `ru_maxrss`，取 3 轮最大值）。
5. **取回最新快照的两种口径**：
   - **`extract_b_latest_paths`**（主口径）：将 `s21` 仍存活的文件在 B 中的归档路径（约 12,879 条，Linux 约 700 KB，远低于 `ARG_MAX`）传给 `seedarc extract B.sarc -o out --jobs 4 -- <paths...>`，模拟历史读取端只写出/重读最新版本文件、跳过已覆盖或删除文件；
   - **`extract_b_all`**（保守上界）：整包解压 B 的全部 21 代。

### 锁定判定标准（与 `archive-history-r0.md` §3 一致，开跑后不改）

| 观察项 | 标准 | 不过如何处理 |
| --- | --- | --- |
| **取回最新快照耗时**（S1、S2，`fastest` 与 `medium`，默认开启重读校验） | `extract_b_latest_paths` 中位耗时 `<= 2.0×` `extract_a_last` | 超过 `2.0×` 时在设计中提醒用户整理（`consolidate`）或调整读取/布局做法 |

S3 单独报告，不参与主判定。

## 代码、环境与输入

- 脚本（纯 Python 3.12+ 标准库）及 SHA-256：
  - `research/scripts/history_datasets.py`：`4cd6b517617955417b1e2ef233bc9144dfb5132224314a961aa2f8f755dab691`
  - `research/scripts/history_timing.py`：`450a3da2dd204512cd235235119e00a174131a99640194aae5098f1a085e1e19`
  - `research/scripts/history_timing_analyze.py`：`257892acda7fe2d0fd5948a62fb03cd82b3869993bdc9fb022242764fc5d2650`
- 本机试跑验证（2026-12-25，`--smoke --jobs 2 --rounds 2 --warmup 1 --low-priority`，不作正式计时）：S1/S2/S3 × `fastest`/`medium` 全路径跑通，退出码 `0`，0 失败（全部解压重建逐字节 SHA-256 校验通过）。
- 产品源码：未修改；从 `f5c9cb4` 精简打包的 `source.zip`（与 `b29bbf7` 产品源码一致，SHA-256 `cbfc5b4d…`）配合 `libsodium 1.0.22` 在印度服务器以 GCC 14.2.0 Release（LTO，0 条源码编译警告）现场编译 `seedarc` CLI，编译产物 ELF SHA-256 为 `8e6cb1824455f1b98ffb8f7c7057bf2d96a0bef4a2f52c40349788ba759248c4`（`SeedArc 1.1.2`）。
- 远端环境与任务：印度 Linux 服务器（AMD EPYC 7K62，4 逻辑处理器，5.8 GiB 内存，Linux 6.8.0-163-generic，Python 3.12.3，Git 2.43.0），独占任务 `20261226T053902Z-c92b11e1`（`--exclusive --disk-gib 6`，退出码 `0`，日志 4,791 字节未截断；计时起止负载均值 `1.29 / 0.86 / 0.36` → `1.33 / 1.39 / 1.38`）。
- 上传与清理：经用户 2026-12-26 批准上传 `input-dir`（5.44 MiB）及公开仓库历史 8 片 bundle（24.54 MiB，`rclone` 0.57 MB/s，哈希校验通过，不含任何本机私人或 `L1` 数据）；结果包取回校验通过（SHA-256 `591195b7…`），远端 `work/tmp` 已按流程 `clean`。

## 复现命令

```sh
# 1. 本机小数据试跑（验证脚本逻辑，不作正式计时）
python -X utf8 research/scripts/history_timing.py \
  --seedarc <seedarc_exe> --repo . \
  --work research/local/history-timing-smoke \
  --out research/local/history-timing-smoke/raw_timing.jsonl \
  --jobs 2 --rounds 2 --warmup 1 --machine local-smoke --smoke --low-priority

python -X utf8 research/scripts/history_timing_analyze.py \
  research/local/history-timing-smoke/raw_timing.jsonl

# 2. 印度服务器正式独占运行（待服务器空闲并获批后执行）
python3 -I history_timing.py \
  --seedarc release/cli/seedarc --repo repo.git \
  --work "$TASK_WORK/timing" \
  --out "$TASK_RESULTS/raw_timing.jsonl" \
  --jobs 4 --rounds 3 --warmup 1 --machine india-linux

python3 -I history_timing_analyze.py \
  "$TASK_RESULTS/raw_timing.jsonl" \
  --out-md "$TASK_RESULTS/summary.md"
```

## 执行与原始结果

- **原始数据与汇总**：
  - [raw_timing.jsonl](raw_timing.jsonl)（28,477 字节，SHA-256 `6fb75268353a5015e01a2cdc0868b8630de66dabc3144dbffe797e59a8f9ec70`）
  - [summary.md](summary.md)（由 `history_timing_analyze.py` 自动生成并经本机独立复算一致）
- **完整性校验**：**0 失败**。全部静态包 `verify` 通过；全部预热轮 `extract_a_last`、`extract_b_latest_paths`、`extract_a_mid`、`extract_b_mid_paths` 解出文件逐字节 SHA-256 核对 100% 一致（S1/S2 末快照各 12,879 文件、S3 118 文件）。

### 主判定：取回最新快照耗时（默认重读校验开启，3 轮中位数，门槛 `<= 2.0×`）

| 数据集 | 档位 | `A_last` 解压 | `B_latest`（按路径取最新） | `B_latest / A` | `B_all`（整包上界） | `B_all / A` | 峰值 RSS（A / B_latest / B_all） |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| **S1** | `fastest` | 0.932 s | 1.083 s | **1.16×** | 1.094 s | 1.17× | 185 / 185 / 185 MiB |
| **S1** | `medium` | 1.347 s | 1.435 s | **1.07×** | 1.446 s | 1.07× | 209 / 186 / 186 MiB |
| **S2** | `fastest` | 0.894 s | 0.984 s | **1.10×** | 1.013 s | 1.13× | 271 / 271 / 271 MiB |
| **S2** | `medium` | 1.406 s | 1.426 s | **1.01×** | 1.411 s | 1.00× | 271 / 271 / 271 MiB |
| **S3** *(合成，单列)* | `fastest` | 0.246 s | 0.541 s | **2.20×** | 2.103 s | 8.54× | 364 / 364 / 459 MiB |
| **S3** *(合成，单列)* | `medium` | 0.317 s | 0.812 s | **2.56×** | 2.789 s | 8.79× | 364 / 467 / 564 MiB |

### 跳过落盘重读（`--no-recheck`）对比

| 数据集 | 档位 | `A_last` | `B_latest` | `B_latest / A` | `B_all` | `B_all / A` |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| S1 | `fastest` | 0.909 s | 1.078 s | 1.19× | 1.043 s | 1.15× |
| S1 | `medium` | 1.337 s | 1.369 s | 1.02× | 1.420 s | 1.06× |
| S2 | `fastest` | 0.874 s | 0.964 s | 1.10× | 0.968 s | 1.11× |
| S2 | `medium` | 1.298 s | 1.348 s | 1.04× | 1.358 s | 1.05× |
| S3 *(合成)* | `fastest` | 0.237 s | 0.541 s | 2.28× | 2.011 s | 8.48× |
| S3 *(合成)* | `medium` | 0.308 s | 0.766 s | 2.49× | 2.376 s | 7.71× |

### 中间快照取回、末次增量续写与其他操作耗时（3 轮中位数）

| 数据集 | 档位 | `A_mid` / `B_mid` | `A_last` 全压 / `B` 末步续写 | `verify` A / B | `list` A / B | `describe` A / B |
| --- | --- | --- | --- | --- | --- | --- |
| S1 | `fastest` | 0.814 / 0.899 s（1.10×） | 0.764 / 0.218 s（**0.29×**） | 0.172 / 0.218 s | 0.070 / 0.070 s | 0.055 / 0.059 s |
| S1 | `medium` | 1.229 / 1.141 s（0.93×） | 31.018 / 0.717 s（**0.02×**） | 0.590 / 0.606 s | 0.067 / 0.071 s | 0.055 / 0.060 s |
| S2 | `fastest` | 0.930 / 0.997 s（1.07×） | 0.794 / 0.197 s（**0.25×**） | 0.175 / 0.178 s | 0.066 / 0.067 s | 0.058 / 0.058 s |
| S2 | `medium` | 1.319 / 1.409 s（1.07×） | 31.591 / 0.271 s（**0.01×**） | 0.616 / 0.624 s | 0.066 / 0.067 s | 0.056 / 0.059 s |
| S3 *(合成)* | `fastest` | 0.247 / 0.431 s（1.74×） | 0.355 / 0.456 s（1.28×） | 0.107 / 0.811 s | 0.003 / 0.003 s | 0.002 / 0.002 s |
| S3 *(合成)* | `medium` | 0.330 / 0.623 s（1.89×） | 76.094 / 80.991 s（1.06×） | 0.212 / 1.328 s | 0.003 / 0.003 s | 0.002 / 0.002 s |

## 分析与结论

1. **主判定（S1 / S2，门槛 `<= 2.0×`）→ 全部大幅通过**：
   - `S1`：`fastest` **1.16×**、`medium` **1.07×**；`S2`：`fastest` **1.10×**、`medium` **1.01×**；即便按整包解压上界 `B_all` 算也只有 **1.00×–1.17×**，峰值 RSS 持平甚至更低（S1 `medium` 209 → 186 MiB）。
   - `--no-recheck` 口径下比例一致（**1.02×–1.19×**）；取回中间快照 `s11` 为 **0.93×–1.10×**；`verify` / `list` / `describe` 几乎与单代包持平。
2. **增量写入速度对比（仅含打包/续写本身，不含扫描目录找变动）**：
   - 计时使用的是事先备好的变动目录，**不含**扫描整个文件夹、比对时间戳/大小或计算哈希找出变动的时间。
   - 在 `medium` 档下，末次原地增量续写耗时为 **0.717 s（S1）** 和 **0.271 s（S2）**，相比重新打完整包（31.018 s / 31.591 s）分别快 **43 倍** 和 **117 倍**；`fastest` 档下快 **3.5–4.0 倍**（0.218 vs 0.764 s、0.197 vs 0.794 s）。
   - **S3 没有加快**：`fastest` 下末次续写耗时为全量重压的 **1.28 倍**（0.456 vs 0.355 s），`medium` 下为 **1.06 倍**（80.991 vs 76.094 s），因为 S3 每步几乎修改全部可压大文件。
3. **S3（合成大文件办公目录，单列、不参与主判定）暴露的边界**：
   - 20 次全覆盖修改大文件导致历史包里沉淀了大量已被替换的旧大文件，取回最新快照需要穿过 `s01` 固实帧取出静态文档再读取 `s21` 帧，因此 `B_latest / A_last` 达到 **2.20×（fastest）/ 2.56×（medium）**（整包上界 8.54×–8.79×），`verify` 慢 6–8×；且当次写入没有加快（1.06×–1.28× 耗时）。这也印证了此类场景需要整理（`consolidate`）并在产品提示中说明。
4. **限制**：
   - 末次增量续写计时基于事先备好的变动目录，**不含**扫描文件夹、找出变动的时间；
   - 未测“内容没变、只有修改时间变了”的情形；
   - 仅在单台 Linux 虚拟机热缓存下测量（4 线程，文件系统页缓存命中），未测机械硬盘冷缓存与 Windows 正式计时；
   - 本轮未测 `100+` 次以上超长历史（21 次添加），当覆盖次数极多、死数据占比显著高于活数据时，取回耗时和 `verify` 耗时将线性上升，产品设计应明确提示用户适时整理。

## 独立验证与更正

已由本机运行 `history_timing_analyze.py` 对取回的 `raw_timing.jsonl` 复算，汇总表与远端 `summary.md` 完全一致；尚无其他 Agent 独立复现。
