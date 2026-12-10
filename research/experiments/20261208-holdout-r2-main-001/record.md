# holdout-r2 正式评估（20261208-holdout-r2-main-001）

状态：**脚本、数据集和印度任务都已备好（2026-12-09），未上传，未运行**。

负责人：主 Agent（Claude）。关联：
- [计划 holdout-r2](../../ideas/holdout-r2.md)，§7 用户 2026-12-08 选"Yes, all four"；
- [数据集 holdout-r2](../../datasets/holdout-r2.md)：第 2 次建库（修订 2），7 个池共 55 890 个文件、16 979 020 783 B，`--check` 通过。第 1 次建库已封存，不再使用。
  - large-file 是一个 7.2 GiB 的文件，H6 的退出码 5 情形在印度上应该能测到。
  - 驱动脚本、判定脚本按池名逐个处理，不依赖池的个数，所以不用改。写任务脚本时要按 17 GB 重新估算磁盘和时间。

被评估的是 tier-fix-r1 提交 `322284c` 的 core CLI。

## 文件

- [holdout_analyze.py](holdout_analyze.py)：判定，在任何数据和结果出现之前写好。
  - H1–H5 照搬 r1 的判定脚本。只有一处是计划 §2 事先定下的改动：默认档以退出码 5 拒绝时，不算 H1 失败；H2、H3 里涉及它的那一对记为 `refused`，跳过。
  - H6：默认档的每一次运行，要么成功且打包峰值不超过 `memory_limit_bytes`，要么退出码 5 且错误信息里有 "memory"；其余情况都算失败，包括被信号杀掉、其他退出码、峰值超限、拿不到内存上限。
  - 约束情形被拒绝时，仍算 H5 失败，与 r1 相同。
- [holdout_run.py](holdout_run.py)：每个池的测量，由 r1 的同名脚本复制而来，r1 的原件不动。改了三处：
  - 去掉外部参照，用户决定不做；
  - 池那一行记下 `MemTotal`、cgroup v2 的 `memory.max`，以及两者中的小者 `memory_limit_bytes`，读法与 core 一致；
  - 每个池先记一行 `/bin/true`，作为峰值的下限。
- 选择脚本在 [research/scripts/holdout_r2.py](../../scripts/holdout_r2.py)，由 r1 的脚本复制而来，r1 的原件不动。改了三处：
  - 盐改为 `holdout-r2:`；
  - 跳过内存快照、转储和休眠或分页文件：`.vmem`、`.vmss`、`.vmsn`、`.dmp`、`.hdmp`、`.mdmp`，以及 `hiberfil.sys`、`pagefile.sys`、`swapfile.sys`；
  - large 池收 1–3 GiB 的文件，池上限 3 GiB。（这是修订 1。修订 2 把它拆成 large-file、large-unpacked、large-folder 三个池，见[数据集记录](../../datasets/holdout-r2.md)。）

### 冻结提交 `9a6ef4f` 之后加的文件（2026-12-09，都在任何运行之前）

- [cases.json](cases.json)：r1 的 8 个约束情形，参数不变。`rule` 是用 `322284c` 的 MSVC 构建实际算出的选择；服务器上运行前会再核对一遍，不一致就停。和 r1 相比有两处不同，都是规则修订 2 的预期变化：
  - m4g-smallest：整帧改为 256 MiB 帧；
  - m1g-smaller：64 MiB 帧改为 128 MiB 帧。
- [holdout_pack.py](holdout_pack.py)：把本地副本打成每个池一个 `.tar.zst`，生成 `manifest.tsv` 和 `index.json`，只给服务器用，不进 Git。由 r1 的同名脚本复制而来，只把池改成 r2 的 7 个。
- [holdout_india.py](holdout_india.py)、[task.sh](task.sh)：印度任务。由 r1 的任务脚本复制而来，改了这些：
  - 数据目录改为 `~/seedarc-data/holdout-r2/`；
  - 本次任务跑哪些池由输入里的 `pools.json` 决定，可以分几次跑，判定时合并 `raw.jsonl`；
  - 没有外部参照，所以不带 7zz；zstd 只用来解包；
  - **large-file 池从数据目录直接读**（用户 2026-12-09 选定）。印度任务目录的磁盘上限最多 20 GiB，这是 in-long-task 的硬限制，不放宽。测一个池时，任务目录里要同时放下解开的数据、归档和解压副本，large-file 池这三份合计约 21–22 GiB，放不下；其他池都在 12 GiB 以内。所以上传后，在任务之外手工把 `large-file.tar.zst` 解到 `~/seedarc-data/holdout-r2/unpacked/` 下。任务只读这个目录，按清单逐个核对大小和 SHA256，跑完不删。这样任务目录里只有归档和解压副本，约 14.4 GiB。测量脚本只删除自己工作目录下的归档和解压副本，不写池目录。手工解包时实际执行的命令到时记在"运行经过"里。
- 时间估计按 r1 的每 GB 秒数推算：四个小池合计约 3 小时，三个大池约 22 小时，一共大约 25–28 小时；large-file 在最小档被退出码 5 拒绝的话会短一些。计划用一个独占任务，`--hours 48`、`--disk-gib 20`。

## 判定脚本的自检（伪造数据，不是测量）

在 scratchpad 里用伪造的行跑了一次，确认三件事：
- 退出码 5 加内存信息时，记为拒绝，H6 归为情形 b，不算 H1 失败；
- 退出码 −9（模拟 OOM）时，H1 和 H6 都判失败；
- 缺约束情形时，H5 判为不通过。

## 运行经过

### 1. 本地打包（2026-12-09）

`python -I -B research/experiments/20261208-holdout-r2-main-001/holdout_pack.py`，退出码 0；每个池写完后读回，逐个对照清单核对，全部一致。上传包 9 个文件，共 12 103 038 552 B：

| 文件 | 字节 |
| --- | ---: |
| text.tar.zst | 67 800 347 |
| binary.tar.zst | 405 805 808 |
| media.tar.zst | 493 772 642 |
| redundant.tar.zst | 234 551 786 |
| large-file.tar.zst | 7 623 336 231 |
| large-unpacked.tar.zst | 855 472 994 |
| large-folder.tar.zst | 2 412 979 313 |
| manifest.tsv | 9 317 824 |
| index.json | 1 607 |

### 2. 上传到印度（2026-12-09，用户同意）

- 路线：用户用 PikPak 客户端把 9 个文件传到 PikPak；印度用 aria2c（16 个连接）通过 WebDAV 下载到 `~/seedarc-data/holdout-r2/`。
  - PikPak 的 WebDAV 上传被限在约 128 KB/s，所以本机不直接经 WebDAV 上传。
  - aria2 是为此用 apt 装到印度上的，用户同意。
- 每个文件先下载为 `.part`，大小和 SHA256 都与本地 `index.json` 一致后才改成正式名字。9 个文件全部一致，下完后设为只读。
- 下载共 1 624 s，平均 7.45 MB/s；单个文件的速度在 3.2–10.5 MB/s 之间。各文件的时间记在本机传输日志里。
- 下完后印度剩余磁盘 57 GB。

### 3. 解开 large-file（2026-12-09，用户"Yes, go ahead"）

在任务之外、印度上手工执行：
- 命令：`zstd -dc large-file.tar.zst | tar -x -C ~/seedarc-data/holdout-r2/unpacked --no-same-owner --no-same-permissions`；
- 用时 21 s；
- `unpacked/` 下只有 `large-file/`，里面 1 个普通文件，7 731 435 520 B，SHA256 与清单一致（`957f51be…`）；
- 解完后 `unpacked/` 和数据目录都设为只读；
- 印度剩余磁盘 49 GB。

### 4. 印度任务（2026-12-09 启动）

- 任务 `20261209T153353Z-3b859500`：独占模式，`--hours 48`、`--disk-gib 20`。
- 输入（`research/local/holdout-r2-task/`，不入库）：
  - `source.zip`：`git -c core.autocrlf=false archive 4d66c7a` 中构建要用的部分，SHA256 `0eda685a…`。只含 `.gitattributes`、顶层 CMake / vcpkg 文件、`LICENSE`、`cli`、`core`、`tests`、`fuzz`、`third_party`、`research/tools`。核对过：LZMA SDK 和 UCD 的字节与 Git 中一致，`.cpp` 里没有 CRLF。
  - 另外 6 个文件：`holdout_india.py`、`holdout_run.py`、`cases.json`、`task.sh` 与 `4d66c7a` 一致；`index.json` 与数据目录里的一致；`pools.json` 依次为 text、binary、media、redundant、large-unpacked、large-folder、large-file。
- 第一次 `prepare` 用了含 `research/datasets` 等目录的 14 MB `source.zip`，90 s 超时，没有建出任务（服务器上查过，没有残留）。换成上面这个 1.5 MB 的包后，`prepare` 成功。
- 软超时按预计时间定为 28 h；硬超时是任务上限 48 h。

### 5. 跑完与取回（2026-12-10）

- 任务 2026-12-09 15:34 UTC 开始，2026-12-10 10:04 UTC 结束，用时约 18.5 h（测量部分 66 621 s），退出码 0。没有碰到 48 h 硬上限，也没有因为自动升级被重跑（用户事先停了 `apt-daily-upgrade.timer`）。
- 用户"同意取回"后取回结果包：1 460 346 B，20.1 s，SHA256 `6d74d7b3…`，与回执一致。解开的全部文件放在忽略目录，不提交。
- 用户"清任务，留数据"：远端任务已 clean（保留 results、logs、manifest / result / status、task.sh、runner.py）；数据目录 `~/seedarc-data/holdout-r2/` 保留，供 perceived-speed-r1 等后续测量使用，量完再问是否删除。
- 构建：固定工具链 gcc-14 Release，0 warning；短 CTest 37/37 通过（排除了 4 个长研究测试，同 r1）。
- 环境：AMD EPYC 7K62，4 核，物理内存 6 067 388 kB；被测 `seedarc` SHA256 `7d2dbd75…`，源码 zip `0eda685a…`，数据索引 `241b3c40…`。

## 结果（判定脚本 `holdout_analyze.py`，规则在运行前冻结，未改）

**H1–H6 全部通过。** 公开文件在 [results/](results/)：`raw.jsonl`、`picks.json`、`environment.json`、`analysis.json`。它们不含文件名和路径（只有池名、哈希、大小和指标），复制前查过服务器地址和本机路径。

| 判定 | 结果 |
| --- | --- |
| H1 正确性 | 91 次运行，全部 `verify` 通过，全量解压后逐文件 SHA256 相同；0 失败，0 次拒绝 |
| H2 体积有序 | 7 个池 × 4 对相邻档，全部按序。最接近的是 media 池较小→最小（402 619 359 → 402 619 051 B，几乎相等，没有逆序） |
| H3 时间有序 | 7 个池 × 3 对，全部按序，没有一对落在"计时漂移"里 |
| H4 不可压不膨胀 | media 池五档的包都比原文小（0.808–0.820） |
| H5 约束兑现 | 56 次约束运行全部满足；选出的配方都与规则修订 2 的选择一致（`picks.json`） |
| H6 内存行为 | 35 次默认运行全部退出码 0，没有一次被拒绝或被杀；最大打包峰值 4.59 GB（large-folder 最小档），可用内存 6.21 GB |

各池各档（压缩比 = 包 / 原文；时间是印度 `--jobs auto` 一次运行的墙钟秒数，只看量级；内存是打包峰值 RSS，GiB）：

| 池 | 档 | 压缩比 | 打包 s | 全量解压 s | 打包内存 |
| --- | --- | --- | --- | --- | --- |
| text | fastest | 0.1584 | 3.1 | 59.5 | 0.46 |
| text | faster | 0.1187 | 45.7 | 51.9 | 0.63 |
| text | medium | 0.1010 | 168.6 | 63.1 | 1.19 |
| text | smaller | 0.0969 | 221.4 | 62.1 | 3.19 |
| text | smallest | 0.0961 | 439.3 | 59.3 | 3.18 |
| binary | fastest | 0.7354 | 2.5 | 6.1 | 0.41 |
| binary | faster | 0.7190 | 24.1 | 6.2 | 0.64 |
| binary | medium | 0.7067 | 58.7 | 15.4 | 1.04 |
| binary | smaller | 0.6035 | 110.6 | 14.6 | 3.16 |
| binary | smallest | 0.5893 | 241.1 | 15.6 | 3.15 |
| media | fastest | 0.8202 | 2.7 | 4.0 | 0.32 |
| media | faster | 0.8190 | 12.2 | 3.8 | 0.61 |
| media | medium | 0.8174 | 31.8 | 5.8 | 1.06 |
| media | smaller | 0.8075 | 130.1 | 6.0 | 3.05 |
| media | smallest | 0.8075 | 213.7 | 6.1 | 3.04 |
| redundant | fastest | 0.4890 | 2.7 | 4.4 | 0.39 |
| redundant | faster | 0.4241 | 59.8 | 4.0 | 0.57 |
| redundant | medium | 0.3850 | 101.6 | 13.8 | 0.98 |
| redundant | smaller | 0.2811 | 225.6 | 11.3 | 3.21 |
| redundant | smallest | 0.2000 | 492.8 | 10.1 | 3.25 |
| large-unpacked | fastest | 0.2740 | 13.7 | 55.9 | 0.53 |
| large-unpacked | faster | 0.2098 | 136.6 | 45.2 | 0.72 |
| large-unpacked | medium | 0.1869 | 791.8 | 76.6 | 1.29 |
| large-unpacked | smaller | 0.1390 | 1,621.3 | 60.3 | 3.50 |
| large-unpacked | smallest | 0.1304 | 2,908.9 | 61.6 | 4.00 |
| large-folder | fastest | 0.6683 | 13.2 | 38.4 | 0.50 |
| large-folder | faster | 0.6306 | 169.2 | 36.2 | 0.88 |
| large-folder | medium | 0.6096 | 332.2 | 90.1 | 1.29 |
| large-folder | smaller | 0.5727 | 739.5 | 88.9 | 3.27 |
| large-folder | smallest | 0.5644 | 1,720.9 | 84.5 | 4.27 |
| large-file | fastest | 0.9839 | 33.4 | 71.2 | 0.38 |
| large-file | faster | 0.9780 | 172.4 | 70.1 | 0.63 |
| large-file | medium | 0.9735 | 524.7 | 136.1 | 1.14 |
| large-file | smaller | 0.9650 | 1,493.4 | 140.0 | 3.27 |
| large-file | smallest | 0.9598 | 3,881.2 | 140.9 | 4.26 |

**几点观察（不是判定项）**：

- text 池（41 408 个文件，491 MB）全量解压 52–63 s，比打包最快档还慢得多，各档几乎一样。时间主要花在逐个建文件上，不在解码。这正是 [perceived-speed-r1](../../ideas/perceived-speed-r1.md) 要量的。
- large-file（单个 7.7 GB 文件）各档只差 2.5%，打包时间却从 33 s 到 3 881 s。对这类数据，较快档已经够用。
- 最小档比较小档省得最多的是 redundant 池（−28.8%）；media 和 large-file 几乎不省。

## 结论

- 这是在没有参与调参的独立数据上的一次性评估，五档和约束在 7 个池上都按预先登记的规则通过。可以作为 v1 冻结的依据。
- 限制：每个运行只做一次，时间只看量级；只在一台机器（印度，4 核 6 GB）上跑；数据来自用户本机的几个目录，不代表所有用户。
