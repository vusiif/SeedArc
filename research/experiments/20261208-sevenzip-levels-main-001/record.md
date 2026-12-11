# 7-Zip 五档对照（sevenzip-levels-r1）

状态：**脚本已写好并在本机冒烟通过，未在服务器上运行**（2026-12-08）。计划见 [sevenzip-levels-r1](../../ideas/sevenzip-levels-r1.md)，分析规则在其 §5，已写进 [analyze.py](analyze.py)。
负责人：主 Agent（Claude）。目的（用户 2026-12-08）："看看我们离一个正式的产品还有多远"，不是宣传。

## 文件

- [sz_task.py](sz_task.py)：服务器任务，由 [task_india.sh](task_india.sh) 或 [task_us2.sh](task_us2.sh) 调用。步骤：
  - 构建、短 CTest；
  - 解开 dev 数据，按清单核对；
  - 生成难压池；
  - 调 run.py。
- [run.py](run.py)：测量驱动，A、B、C 三组，见计划 §3–§4。
- [analyze.py](analyze.py)：汇总，配对比值、支配关系、单线程、过滤器、两机一致性。

## 冒烟（2026-12-08，本机 WSL，只验脚本，不是测量）

- 工具：`~/SeedArc-tune` 的 GCC Release `seedarc`（stash 提交 `b1d9a89`），以及 `7zz` 26.06 本机副本（SHA256 前缀 `f94066e9`，与计划相同）。
- 两棵小树，约 0.4 MB：
  - 第一棵 4 个文件，含空文件、空目录、中文文件名；
  - 第二棵 1 个文件。
- 设置：`--reps 2`，A、B、C 三组都跑。
- 结果：
  - 70 行原始结果，A 组第 1 次的 20 个包解出后都与原树逐文件相同；
  - 7-Zip 的方法记录正常（例如 `-mx=1` 是 `LZMA2:18`），SeedArc 记下配方和 trailer 级别，较快档是 zstd-15、trailer 级别 19；
  - analyze.py 生成了汇总和表格。
- 小数据上，峰值内存都在约 22 MB 的下限附近，时间也只有几十毫秒，所以这些数字没有意义。

## 运行前还缺的

- 被测提交：tier-fix-r1 在服务器上验证通过并提交以后的版本。
- 上传（逐次征得同意）：
  - 两台都要传 `7zz`（2 878 024 B）、脚本和源码 zip；
  - us2 还要 `dev-trees.tar.zst` 和清单（约 134 MB），先从印度下载，再上传到 us2，放到 `~/seedarc-data/dev040`。
- us2 的 zstd：2026-12-08 只读核实过，有系统自带的 `/usr/bin/zstd` 1.5.5（vcpkg 的 zstd 源码树没有）。sz_task.py 优先用系统程序，可以解开数据包。us2 的磁盘剩余 48 GB，够用。

## us2 上的 dev 数据（2026-12-11）

- 用户："应该趁现在把dev转到us2上"，并为此先停了印度上的 perceived-speed（见那个实验的记录）。
- **下载**：从印度取 `~/seedarc-data/dev040/` 的两个文件，共 133 844 715 B，用时 97.7 s，rclone 哈希核对通过。两者的 SHA256 与 `ps_task.py` 里固定的值一致：`145b30a6…`（数据）、`a9dbb0a5…`（清单）。
- **上传到 us2**：
  - 先用单流上传，太慢，传到 108 134 400 B（82%）时停下（用户："好慢，看来是用错了上传的方式吧"）；
  - 改为：在 us2 上保留已上传部分的前 96 MiB，本机把剩下的 30 397 036 B 切成 8 块，每块 4 MiB，用 `--transfers 8` 并行上传，用时 134.3 s，哈希核对通过；
  - 在 us2 上拼接，SHA256 与本机一致，删去碎块和 `.partial`，两个文件设为只读。
  - 用户要求以后大文件上传先用多路并行。
- 都已记入 `research/local/transfer-log.jsonl`。

## us2 运行（2026-12-11）

- 用户"上传并启动"。被测程序换成当前 main：源码 zip 由 `914bc33` 重新打包（含 FIX-001 和 DES-001），2 001 771 B，SHA256 前缀 `1953351cbfb5`。其余输入不变：`7zz` 26.06（前缀 `f94066e93f9a`）、`sz_task.py`、`run.py`、`task.sh`（即 `task_us2.sh`）。
- 上传 5 个文件，共 4 900 637 B，用时 64.6 s。
- 任务 `20261211T065049Z-e4ecaa44`，06:51 UTC 启动，独占，上限 10 h，磁盘 8 GiB。印度这一轮要等 perceived-speed 跑完才排。
