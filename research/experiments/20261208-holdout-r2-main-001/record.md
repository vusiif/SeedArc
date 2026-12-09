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
