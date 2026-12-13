# 服务器批次 2026-12-13：us2 全量 + sanitizer，印度内存复测与切块前置测量，hk1 fuzz（servers-1213）

- 日期：2026-12-13（服务器时间 2026-12-12 17:21 UTC 起）；主 Agent（Claude）。用户："本机暂时不跑长测试了，可以构建"，三批方案选"All three"。
- 被测代码：`main` `c56790b`。上次服务器全量（`0739678`）之后的改动：编码器先释放（`9884579`）、进度回调（`4c11ccd`）、单文件与多输入（`b32a11f`）。
- 状态：**完成**。三台退出码 0，结果已取回（us2 14 831 B / 8.6 s，印度 130 592 B / 16 s，hk1 30 134 B / 3.1 s，SHA 核对通过）；三个任务已 clean（只删 work/tmp）。hk1 `~/seedarc-data/hk1-pkg-20261213/` 的分块还在。

## 输入

- 源码包按 HANDOFF §6.4（`git archive`，带 `.gitattributes`，关 autocrlf，加 `research/experiments/20261204-seed-r4-reference-main-001`）。核对：`.cpp` 无 CR；`third_party/lzma-sdk`、`unicode-ucd` 37 个文件与 `git cat-file blob` 相同。

  | 文件 | 提交 | 字节 | 条目 | SHA256 前缀 |
  | --- | --- | ---: | ---: | --- |
  | `source-new.zip`（us2 上叫 `source.zip`；另含 `lzma2_bench.cpp`） | `c56790b` | 2 322 838 | 1142 | `d7d86c71cf2f` |
  | `source-old.zip`（只给印度） | `0739678` | 2 308 963 | 1138 | `7f998af0a4b4`（与 rev002 批次的 new 包相同） |

## us2：`20261212T172116Z-d4d30b92`

- 脚本 [us2_task.sh](us2_task.sh)：步骤与 [rev002 批次](../20261212-rev002-servers-main-001/us2_task.sh)相同，只换了源码和头注释。
  1. GCC 14 Release，0 警告，全量 CTest；
  2. Clang 20 ASan + UBSan：全部产品测试、golden、`research.core_identity`；
  3. Clang 20 TSan：`solid.archive`（含进度回调和多输入的测试）、`solid.many_files`、`filesystem.safe_output`、4 个带 `--jobs` 的 CLI 用例（`cli.round_trip` 含多输入）。
- 独占，上限 6 h，磁盘 4 GiB。prepare 上传 2 327 738 B，26 s。预计约 1.5–2 h。
- **判定**：三套构建 0 警告；三套 CTest 全部通过；sanitizer 报告 0。

## 印度：`20261212T172142Z-d1a1c44c`

- 脚本 [task_india.sh](task_india.sh) → [india_task.py](india_task.py)；内存部分用 rev002 的驱动 [enc_run.py](enc_run.py)（未改动）。
  1. 固定工具链 GCC 14 Release：new 全量、0 警告、短 CTest；old 只编 CLI；`lzma2_bench`（SDK C 解码器）0 警告。
  2. 数据：dev 树逐文件核对；hard 池按 tier-fix-r1；cargo / rustup 数据块 SHA 须与 lzma2-mt 一致。
  3. **编码器释放修复的正式复测**：3 轮，old（`0739678`）/ new（`c56790b`）交替先后；cargo、rustup × medium、smaller、smallest。
  4. **切块前置测量**（[方案草稿](../../ideas/lzma2-block-split-r0.md)第 2 节第 1 项）：`mid` = cargo + rustup 数据块（约 474 MB），`big` = mid + hard 池的文件按名字顺序拼接（约 994 MB）。每条流用 liblzma 解码一次并与原文比较。

     | 输入 | 字典 MiB | 块 MiB（0 = 整段） | 块线程 |
     | --- | --- | --- | --- |
     | mid | 256 | 0、256 | 1、1 |
     | mid | 128 | 0、128、256 | 1、2、2 |
     | big | 256 | 0、512、256 | 1 |
     | big | 128 | 0、256、128 | 1 |

     字节与线程数无关，所以内存不够两个编码器的组合只用 1 线程，只看体积；时间的并行收益已有 lzma2-mt 的数据。
- 独占，上限 6 h，磁盘 8 GiB。prepare 上传 5 175 737 B，8.8 s。预计约 2.5 h。
- **预先定的判定**：
  - 正确性（硬条件）：所有进程退出码 0；每个"轮 × 树 × 档" old / new 逐字节相同；每条块流解码与原文相同。
  - 内存：smaller、smallest 两档 new 的峰值 RSS 中位数比 old 低，降幅至少为归档大小的一半（预期约一个归档大小：cargo 约 17.6 MiB、rustup 约 42 MiB）；medium 的 new/old ≤ 1.02。时间 new/old > 1.05 的列为回归待查。
  - 切块：只报告每个组合相对同字典整段的流字节比和时间，不设门槛（交给用户定档位方案）。

## hk1：`20261212T172151Z-10d88a0d`

- 程序在 WSL 从干净的 `git archive c56790b`（`~/seedarc-c56790b`，不动原来的 WSL 克隆）编译：Clang 21.1.8，RelWithDebInfo，libFuzzer + ASan + UBSan，`-static-libstdc++ -static-libgcc`，0 警告，所需 glibc 最高 2.38（hk1 2.39）。

  | 程序 | 字节 | SHA256 前缀 |
  | --- | ---: | --- |
  | `seedarc_fuzz_solid` | 18 163 840 | `fb1db72a0a96` |
  | `seedarc_fuzz_frame` | 5 372 768 | `50ded3f125bb` |

- 种子：solid 88 个（`fuzz/corpus/solid` + `tests/golden/v1-bad/*.sarc`），frame 9 个。包 `hk1-pkg.tgz` 8 231 680 B，SHA256 `34e917a8…caa44`，切成 4 块，rclone 8 路传到 hk1 `~/seedarc-data/hk1-pkg-20261213/`，38.3 s，哈希核对通过。prepare 另传 2 372 B，1.3 s。
- 脚本 [hk1_task.sh](hk1_task.sh)：fuzz solid 14 400 s，然后 frame 14 400 s，各自合并语料。安全限额与以前相同（每个输入 30 s、RSS 800 MB、单次分配 600 MB、输入 16 KiB，都是硬限制）。这次不跑 TSan（us2 跑）。
- 独占，上限 10 h。预计约 8 h，01:30 UTC 左右结束，在 06:00 UTC 自动升级窗口之前。
- 本机冒烟：同一脚本把时间改成 5 s、假 HOME，退出码 0，无产物。另外：frame 目标开头几秒很慢（10 s 内只跑了 15 次），换种子也一样，`-report_slow_units` 没有报出慢于 1 s 的单个输入；固定跑 2000 次用 13.9 s（153 次/s），之后速度正常。原因未查，对 4 h 的运行没有影响。2026-12-13 补查（限时，**原因仍未找到**）：单个输入单独运行都约 27 ms；慢只出现在进程内循环的前几千次（RSS 涨到约 350 MB 后变成每秒几千次）；同样设置在 WSL 上 1000 次要 6–73 s，波动很大；关掉比较追踪（`-use_cmp=0` 等）或 ASan 隔离区（`quarantine_size_mb=0`）都没有消除。hk1 长跑平均 12 210 次/s，不影响结论。
- **判定**：两个目标正常结束，崩溃、超时、内存超限产物共 0 个。

## 结果

### us2（17:22–19:06 UTC，1 h 44 min）——通过

- GCC 14 Release：0 警告，全量 CTest 48/48，1958 s。
- Clang 20 ASan + UBSan：0 警告，35/35，3540 s，sanitizer 报告 0。
- Clang 20 TSan：0 警告，7/7（`solid.archive` 319 s），TSan 报告 0。
- 日志：[results/us2](results/us2/)。

### 印度（17:22–19:19 UTC，1 h 57 min）——通过

new 短 CTest 25/25；old / new / bench 构建 0 警告。

**编码器释放修复**（3 轮，中位数；[enc-analysis.json](results/india/enc-analysis.json)）：

| 树 | 档 | 归档 B | 峰值 RSS old / new MiB | new/old | 降幅 MiB / 归档 MiB | 墙钟 old / new s | new/old |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| cargo | medium | 20 951 870 | 1033 / 1046 | 1.012 | — | 40.13 / 39.45 | 0.983 |
| cargo | smaller | 18 491 383 | 1641 / 1624 | 0.989 | 17 / 17.6 | 123.94 / 123.68 | 0.998 |
| cargo | smallest | 18 481 257 | 2524 / 2507 | 0.993 | 17 / 17.6 | 125.52 / 128.32 | 1.022 |
| rustup | medium | 50 920 986 | 1055 / 1063 | 1.007 | — | 31.90 / 32.26 | 1.011 |
| rustup | smaller | 44 642 842 | 1672 / 1627 | 0.973 | 45 / 42.6 | 109.46 / 109.66 | 1.002 |
| rustup | smallest | 44 053 671 | 2613 / 2574 | 0.985 | 39 / 42.0 | 112.56 / 115.11 | 1.023 |

- 正确性：18 组 old / new 逐字节相同，pack / verify 失败 0。
- 内存：smaller、smallest 的降幅都约等于一个归档大小（预登记门槛是半个），medium ≤ 1.02，**按规则通过**。占峰值的比例只有 1–3%，因为峰值主要是编码器本身。
- 时间：全部 ≤ 1.05，无回归。

**切块前置测量**（单次；`mid` 474 399 778 B，`big` 994 634 186 B，其中 hard 池 520 234 408 B 基本不可压；[blocks.jsonl](results/india/blocks.jsonl)）：

| 输入 | 字典 MiB | 块 MiB | 线程 | 流字节 | 相对同字典整段 | 编码 s | 编码 RSS MiB | liblzma 解码 s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mid | 256 | 整段 | 1 | 62 222 519 | 1 | 242.2 | 3218 | 4.2 |
| mid | 256 | 256 | 1 | 64 340 830 | 1.0340 | 225.4 | 3218 | 4.5 |
| mid | 128 | 整段 | 1 | 62 862 640 | 1（对 d256 整段 1.0103） | 240.4 | 2066 | 4.5 |
| mid | 128 | 128 | 2 | 68 783 590 | 1.0942 | 112.4 | 3275 | 4.3 |
| mid | 128 | 256 | 2 | 64 510 885 | 1.0262 | 131.7 | 3285 | 4.3 |
| big | 256 | 整段 | 1 | 580 259 186 | 1 | 512.0 | 4210 | 7.9 |
| big | 256 | 512 | 1 | 581 451 446 | 1.0021 | 477.9 | 4210 | 6.6 |
| big | 256 | 256 | 1 | 583 616 813 | 1.0058 | 365.8 | 4210 | 7.0 |
| big | 128 | 整段 | 1 | 582 136 939 | 1 | 492.2 | 3058 | 6.5 |
| big | 128 | 256 | 1 | 583 953 657 | 1.0031 | 412.2 | 3058 | 6.8 |
| big | 128 | 128 | 1 | 588 225 561 | 1.0105 | 326.1 | 3058 | 7.1 |

- 每条流都由 liblzma 解回原文（11/11）。
- **体积代价取决于数据**：可压的 `mid` 上，256 MiB 块比整段大 3.4%，128 MiB 块大 9.4%；一半不可压的 `big` 上只有 0.2–1.1%。草稿里"代价小"的判断只对后一类数据成立，对 cargo / rustup 这类源码与二进制混合的数据，代价在几个百分点。
- 用 2 线程时 `mid` d128 的编码时间 240 → 112–132 s（约 1.8–2.1 倍）。`big` 单线程下切块也变快了（512 → 366 s），原因未查（可能是块边界重置匹配查找器后，在不可压数据上省了时间）；单次测量，不作结论。
- 解码 RSS 大是因为 bench 把整段输出放在内存里，与产品无关。

### hk1（17:22–01:22 UTC，8 h 0 min）——通过

| 目标 | 时长 | 执行次数 | exec/s | cov / ft | 峰值 RSS | 语料（合并后） |
| --- | ---: | ---: | ---: | --- | ---: | --- |
| solid | 14 400 s | 1 581 034 | 109 | 1377 / 3202 | 398 MB | 88 种子 → 124 → 82 |
| frame | 14 400 s | 175 847 601 | 12 210 | 154 / 197 | 405 MB | 9 种子 → 35 → 22 |

- 崩溃、超时、内存超限产物 0。本机冒烟时 frame 开头慢的现象在长跑里没有影响（平均 1.2 万次/s）。
- 合并后的语料在 [results/hk1](results/hk1/)，尚未并入 `fuzz/corpus/`（是否并入另定）。

## 结论与限制

- `c56790b`（含多输入、进度回调、编码器先释放）在 GCC、ASan+UBSan、TSan、8 h fuzz 下都没有发现问题。
- 编码器先释放修复按预登记规则通过：峰值降了约一个归档大小，时间无变化。
- 切块：bench 的独立 LZMA2 流，不是 SeedArc 归档；块大小与字典、数据类型的取舍留给用户在 ADR 里定。每个组合只测一次，时间只作参考。
