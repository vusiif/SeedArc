# REV-002 服务器批次：us2 全量 + sanitizer，印度打包计时（rev002-servers）

- 日期：2026-12-12（服务器时间 11:02 UTC 起）；主 Agent（Claude），用户"服务器可以做"。
- 目的：
  1. REV-002 第 1–7 轮的改动此前只在本机 MSVC 和 WSL 上验过。在 us2（Intel、无 AVX2、GCC 14 / Clang 20）上跑一遍全量 CTest 和 sanitizer；上次 us2 上 ASan 的 `solid.archive` 被 900 s 时限截停，这次时限是 2700 s。
  2. REV-002 4.1 的内存改动只有本机 WSL 的非正式测量（[rev002-memory-local](../20261212-rev002-memory-local-001/record.md)）。在印度正式比较改动前后的打包时间、峰值内存，并核对字节相同。
- 开始前三台上一批的任务目录已 clean（印度 `20261211T170927Z-ce946faf`、us2 `20261211T170914Z-e9a80a75`、hk1 `20261211T170913Z-2a9f4377`，只删 work / tmp，结果和日志保留）。
- 状态：**已结束并取回**（2026-12-12）。us2 通过；印度正确性通过、内存下降按预期，单帧 LZMA2 档多出约一个归档大小（见结果）。

## 被测代码与输入

- new = `main` `0739678`（REV-002 第 1–7 轮）；old = `main` `81513d2`（4.1 改动之前的最后一个提交，第 1–5 轮在内）。
- 源码包按 HANDOFF §6.4 打（`git archive`，带 `.gitattributes`，关 autocrlf，加 `research/experiments/20261204-seed-r4-reference-main-001`）。核对：`.cpp` 无 CR；`third_party/lzma-sdk`、`unicode-ucd` 共 37 个文件与 `git cat-file blob` 逐字节相同。

  | 文件 | 字节 | 条目 | SHA256 前缀 |
  | --- | ---: | ---: | --- |
  | new（`source-new.zip`，us2 上叫 `source.zip`） | 2 308 963 | 1138 | `7f998af0a4b4` |
  | old（`source-old.zip`） | 2 022 310 | 1116 | `16a2409a402d` |

## us2：`20261212T110204Z-1381d014`

- 脚本 [us2_task.sh](us2_task.sh)：与 [DES-003 检查](../20261212-des003-servers-main-001/us2_task.sh) 的步骤相同，只换了源码和头注释：
  1. GCC 14 Release，0 警告，全量 CTest；
  2. Clang 20 ASan + UBSan：全部产品测试（新增的帧 fuzz 回放和 4 个金样本在内）、`research.core_identity`；
  3. Clang 20 TSan：`solid.archive`、`solid.many_files`、`filesystem.safe_output` 和 4 个带 `--jobs` 的 CLI 用例。
- 独占，上限 6 h，磁盘 4 GiB。prepare 上传 2 313 809 B，24.8 s。预计约 3 h（上一轮 2.5 h，这次 ASan `solid.archive` 不再在 900 s 处被截停）。
- 判定：三套构建 0 警告；三套 CTest 全部通过；sanitizer 报告 0。

## 印度：`20261212T110412Z-8abc599e`（第 2 次）

- 脚本 [task_india.sh](task_india.sh) → [enc_task.py](enc_task.py)（由 P5 的 `p5_task.py` 改来）→ 驱动 [enc_run.py](enc_run.py)。
  1. 固定工具链（任务 `20261123T123105Z-d5596074`）GCC 14 Release：new 全量编译、0 警告、短 CTest；old 只编 CLI、0 警告。
  2. 数据：与 P5 相同的 dev 树 `cargo`、`rustup`（逐文件核对清单），以及按 P5 规则生成的 `many-10000`、`many-100000`。
  3. 5 轮，每轮 old / new 交替先后：cargo、rustup 五档；两棵 many 树 fastest、medium。每次打包用默认选项（`--jobs auto`），记墙钟、CPU、峰值 RSS（`wait4`），归档算 SHA256 后删除；第 1 轮对 new 的每个归档再跑 `verify`。
- **第 1 次 `20261212T110155Z-7ed25c1b` 立即失败（退出码 1）**：`task_india.sh` 第一行 `cp task.sh` 找不到文件——任务客户端不把脚本本身放进工作目录（它另存一份）。没有编译也没有测量。已取回日志（`cp: cannot stat 'task.sh'`）、clean，删掉这一行后用同样的输入重提为 `20261212T110412Z-8abc599e`。
- 独占，上限 8 h，磁盘 6 GiB。prepare 上传 4 347 551 B，8.9 s（第 2 次 8.5 s）。按 P5 的打包时间估计约 2–2.5 h。
- 本机 WSL 冒烟（同一程序当 old / new，40 个文件的小树，2 轮）：16 行，4 次字节相同，verify 退出码 0，无残留。
- **预先定的判定**：
  - 正确性：所有打包退出码 0、所有 verify 退出码 0；每个"轮 × 树 × 档"old / new 字节相同（这是硬条件）。
  - 内存：每个"树 × 档"取 5 轮峰值 RSS 的中位数，报告 new / old 比值。本机 fastest 降约 26%，这里只报告实测，不预设阈值；比值 > 1.02 的情形逐个列出。
  - 时间：同样取中位数报告 new / old；比值 > 1.05 的情形列为回归待查。

## 结果

### us2：退出码 0，**通过**

11:02–12:37 UTC（1 h 35 min，比预计的 3 h 短）。取回 14 729 B，9.2 s，SHA256 由任务客户端核对；任务目录已 clean。复制进 [results/us2/](results/us2/) 的日志已把服务器路径换成 `<task>`。

| 步骤 | 构建警告 | 测试 | 用时 | 报告 |
| --- | ---: | --- | ---: | ---: |
| GCC 14 Release 全量 | 0 | 48/48 | 1 762 s | — |
| Clang 20 ASan + UBSan | 0 | 35/35 | 3 243 s | 0 |
| Clang 20 TSan | 0 | 7/7 | 约 340 s | 0 |

- ASan 下 `solid.archive` **919 s 通过**——只比上次的 900 s 时限多 19 s，上次被截停正是因为时限太紧，不是挂住；现在的 2700 s 时限够用。`research.core_identity` 2 150 s，`solid.many_files` 62 s。
- 新增的 `fuzz.replay.frame` 和 4 个新金样本（`golden.v1.decode` / `reproduce`）在 ASan 下通过；金样本在 us2 上逐字节复现。
- TSan：`solid.archive` 277 s、`solid.many_files` 57 s，其余 5 项都在 4 s 以内。

### 印度：退出码 0，**正确性通过；内存按预期下降，但单帧档多出一个归档大小**

11:04–12:54 UTC（1 h 50 min）。取回 22 004 B，15.9 s；任务目录已 clean。分析脚本 [enc_analyze.py](enc_analyze.py)（规则即上面预先定的判定），原始数据与输出在 [results/india/](results/india/)（服务器路径已换成占位符）。

- 构建：new、old 都 0 警告；new 短 CTest 44/44（48 s）。
- **正确性（硬条件）**：140 次打包、28 次 verify 全部退出码 0；70 组"轮 × 树 × 档"old / new **逐字节相同**。

| 树 | 档 | 归档字节 | 峰值 RSS old / new MiB | new/old | 墙钟 old / new s | new/old |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| cargo | fastest | 30 517 038 | 331 / 257 | **0.777** | 1.16 / 1.08 | 0.939 |
| cargo | faster | 24 303 675 | 555 / 504 | **0.909** | 16.31 / 16.01 | 0.982 |
| cargo | medium | 20 951 870 | 1048 / 1049 | 1.001 | 41.93 / 41.53 | 0.990 |
| cargo | smaller | 18 491 383 | 1625 / 1641 | 1.010 | 122.53 / 123.89 | 1.011 |
| cargo | smallest | 18 481 257 | 2508 / 2524 | 1.006 | 124.57 / 125.29 | 1.006 |
| rustup | fastest | 73 452 096 | 353 / 288 | **0.816** | 1.09 / 0.97 | 0.892 |
| rustup | faster | 63 237 536 | 566 / 553 | 0.976 | 11.53 / 11.68 | 1.012 |
| rustup | medium | 50 920 986 | 1061 / 1063 | 1.002 | 35.47 / 34.77 | 0.980 |
| rustup | smaller | 44 642 842 | 1628 / 1671 | **1.026** | 108.40 / 111.65 | 1.030 |
| rustup | smallest | 44 053 671 | 2572 / 2615 | 1.017 | 111.96 / 112.14 | 1.002 |
| many-10000 | fastest | 2 302 845 | 83 / 83 | 1.000 | 0.60 / 0.60 | 0.997 |
| many-10000 | medium | 1 610 826 | 154 / 154 | 1.000 | 9.46 / 9.09 | 0.961 |
| many-100000 | fastest | 23 096 279 | 386 / 298 | **0.772** | 3.59 / 3.47 | 0.965 |
| many-100000 | medium | 15 840 283 | 1233 / 1232 | 0.999 | 48.40 / 47.95 | 0.991 |

- **第 1 项（压缩输出只留自己的大小）在印度复现**：多帧的 zstd 档峰值降 9–23%（本机 fastest 是 −26%）；LZMA2 多帧的 medium 不变。
- **时间**：没有比值超过 1.05 的情形，不算回归。rustup smaller 1.030 在 5 轮里范围重叠（old 106.4–113.0 s，new 110.9–112.0 s）。
- **超过 1.02 的内存比值只有 rustup smaller（1.026）**，但两个单帧 LZMA2 档（smaller、smallest）在两棵树上都**每一轮都稳定多出固定的一块**：cargo +16 MiB、rustup +43 MiB，正好约等于各自的归档大小（17.6 / 42.0 MiB）。原因（推断，未单独验证）：`compress_lzma2_sdk` 在编码器对象还活着的时候调 `shrink_to_fit`；对单帧档，帧就是整个归档，这次复制在编码器字典和整帧大小的缓冲都还占着时，又多分配了一份压缩结果，于是抬高峰值。多帧档里每帧小，这块看不出来。
  - **已修（2026-12-12，同日）**：`compress_lzma2_sdk` 和 zstd 的 `compress_solid` 在 `resize` / `shrink_to_fit` 之前先放掉编码器（`unique_ptr::reset`）。liblzma 的 `lzma_raw_buffer_encode` 返回前已释放编码器，不用改。
  - 本机 WSL 复核（非正式，GCC 15 Release；内核源码副本的 `arch` + `tools`，238 MiB；`/usr/bin/time` 的 max RSS；HEAD = `0739678` 的程序，fix = 加上这处修改；2 轮交替先后）：

    | 档 | HEAD KB | fix KB | 差 | 归档 |
    | --- | ---: | ---: | ---: | ---: |
    | smaller | 1 591 652 / 1 591 156 | 1 572 368 / 1 572 388 | −18.8 MiB | 20 217 273 B（19.3 MiB） |
    | smallest | 2 032 796 / 2 032 548 | 2 012 500 / 2 012 200 | −19.8 MiB | 20 215 723 B |
    | faster（多帧） | 777 564 / 779 712 | 779 100 / 780 904 | 不变 | 24 468 172 B |

    降幅约等于一个归档大小，与印度上的增幅吻合；两版归档 SHA256 相同。印度上的正式复测留到下次服务器批次。
  - 测试：MSVC Release 0 警告，codec.*、solid.archive、cli.*、golden.*、uzz.*、crc32c、esearch.lzma_sdk、esearch.core_identity 30/30；WSL GCC Release 0 警告，同组 31/31。字节不变由 esearch.core_identity、金样本复现和上表的 SHA256 共同说明。
- 第 4 项（`write_generation` 原地编码）在 many-100000 上也没测出单独的收益：fastest 的下降与其他树相同，来自第 1 项；medium 0.999。与本机结论一致。
