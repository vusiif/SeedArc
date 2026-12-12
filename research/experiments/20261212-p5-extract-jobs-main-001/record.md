# DES-003 P5：解压与校验的线程数（p5-extract-jobs）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户同意分派与上传（"三处都上传并启动"）。
- 计划：[parallel-extract.md](../../ideas/parallel-extract.md) §9.2 P5"在印度用真实程序复测"。
- 状态：**已完成**（印度任务 `20261211T170927Z-ce946faf`，与 [7-Zip 印度轮](../20261212-sevenzip-levels-india-main-001/record.md) 同一个任务，本实验先跑）。

## 问题

不给 `--jobs` 时 `extract` / `verify` 现在是 1 线程，`auto` 暂定 min(处理器线程数, 8)。要定默认值。已有数据只来自 Windows 7840H 和 WSL；印度（4 vCPU AMD EPYC，5.8 GiB）是正式计时的机器。

## 方法

- 被测：`main` `1de8de1` 的 CLI，印度固定工具链（任务 `20261123T123105Z-d5596074`）GCC 14 Release，0 警告，短 CTest。源码包与 us2 那份相同（SHA256 前缀 `9fe9394d60ca`）。
- 数据：印度 `~/seedarc-data/dev040/` 的 dev 树（SHA256 已固定在脚本里）：`cargo`（14 888 个文件）、`rustup`（283 个）；合成 `many-10000`（`random.Random(20261210)`，与 perceived-speed-r1 相同的生成规则）。
- 驱动 [p5_run.py](p5_run.py)，任务 [p5_task.py](p5_task.py)（由 perceived-speed-r1 的 `ps_task.py` 改来：构建、数据核对相同，只生成 many-10000，第 3 步换成本驱动）：
  - cargo、rustup 各打五档，many-10000 打 medium；另打 7-Zip `-mx=5` 作参照。打包只做一次，不是被测对象。
  - 5 轮；每轮对每个 SeedArc 包、`--jobs` 取 1、2、4、auto 各跑一次 `verify` 和 `extract`；jobs 的顺序每轮轮换一位，抵消漂移。7-Zip 包每轮 `7zz t`、`7zz x` 各一次（默认线程）。
  - 第 1 轮把每次解出的树与源逐文件核对 SHA256。
  - 记录墙钟、用户 / 系统 CPU、峰值 RSS（`wait4`）。
- 本机 WSL 冒烟（一棵 41 个文件的小树，2 轮，jobs 1 和 auto）：26 行，退出码全 0，5 次核对全部一致。

## 预先登记的取值规则（建议，跑之前写下，最终由用户定）

- 对每个"树 × 档"，取各 jobs 值 5 轮墙钟的中位数。
- 默认值取 {1, 2, 4, auto} 中**最小的那个**，要求它在**每个**"树 × 档"上的 `extract` 中位数都不超过最快值的 1.10 倍；`verify` 同样检查，结论分开报告。
- 都做不到时，报告各 jobs 值不满足的情形，由用户定。
- 内存：报告各 jobs 值的峰值 RSS；若某个值的峰值超过可用内存的一半（默认预算），单独标出。
- 限制：只是一台机器；Windows 的写出瓶颈（杀毒、逐文件刷盘）不在这里。

## 运行

- 输入（本机 `research/local/des003-p5-india/input`，不提交）：`source.zip`、`7zz`（26.06，SHA256 `f94066e9…`）、`p5_task.py`、`p5_run.py`、7-Zip 的 `sz_task.py`、`run.py`、[task_india.sh](task_india.sh)（作为 `task.sh`）。prepare 上传 4 954 176 B，8.8 s。
- 独占，软超时 8 h，硬上限 16 h，磁盘 12 GiB。本实验预计约 1.5–2 h。

## 结果（2026-12-12 取回）

- 任务 17:09:52 开始，本实验 1764 s（29 min）跑完，退出码 0。整个任务（含 7-Zip）取回 55 575 B，16.4 s。构建 0 警告，短 CTest 通过。
- 机器：AMD EPYC 7K62，4 个处理器线程，内存 5.8 GiB；**这里 `auto` = min(4, 8) = 4**，所以 jobs 4 和 auto 是同一个设置，两列的差只是测量噪声。
- 完整性：所有 verify / extract 退出码为 0；第 1 轮 47 次解压全部与源树逐文件一致。
- 分析脚本 [p5_analyze.py](p5_analyze.py)，输出 [results/analysis.json](results/analysis.json)。

### 按预先登记的规则

| 操作 | 规则选出的默认值 | jobs 1 超过 1.10 倍的情形 | jobs 2 超过的情形 |
| --- | --- | ---: | ---: |
| extract | **4** | 11 / 11 | 9 / 11 |
| verify | **4** | 7 / 11 | 6 / 11 |

（auto 在 verify 上有一处 1.12 倍：many-10000 medium 0.13 s 对 0.12 s，是 0.1 s 量级的噪声。）

### extract 中位数（5 轮）

| 树 | 档 | 帧 | jobs 1 | 2 | 4 | auto | 7-Zip -mx5 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| cargo | fastest | 9 | 3.30 s | 1.87 | 1.44 | 1.46 | 1.92 |
| cargo | medium | 9 | 4.01 | 2.04 | 1.69 | 1.82 | |
| cargo | smallest | 1 | 4.06 | 3.33 | 2.80 | 2.64 | |
| rustup | fastest | 9 | 1.58 | 0.71 | 0.61 | 0.62 | 2.31 |
| rustup | medium | 9 | 3.80 | 1.88 | 1.24 | 1.29 | |
| rustup | smallest | 1 | 3.56 | 3.17 | 3.11 | 3.06 | |
| many-10000 | medium | 1 | 2.02 | 1.78 | 1.57 | 1.57 | 1.22 |

- 多帧档（9 帧）：jobs 4 比 jobs 1 快 2.1–3.1 倍。
- 单帧档（smaller、smallest、many-10000 medium）：解码不能并行，只有写出和核对能并行，jobs 4 快 1.15–1.5 倍。
- 峰值 RSS：多帧档 jobs 1 约 47–78 MiB，jobs 4 约 220–290 MiB；单帧档各 jobs 都约 470–510 MiB（由帧大小决定）。都远低于可用内存的一半。

### 建议（由用户定）

按规则，印度上默认应取 4，也就是现在的 `auto`。建议：**不给 `--jobs` 时用 `auto`**（min(处理器线程数, 8)），`extract` 与 `verify` 相同。

**用户决定（2026-12-12）："默认用 auto"。** 已改 `cli/main.cpp`（帮助文本同步），`check_cli` 的 `help` 用例检查新文本。本机验证：MSVC Release `seedarc_cli` 0 警告，`cli.*` 16/16、`golden.*` 4/4；WSL GCC Release 0 警告，`cli.*` 与 `golden.*` 21/21。这与 Windows / WSL 上的观察一致（HANDOFF §7.1）。未覆盖：多于 4 核的 Linux 机器上 auto 取到 5–8 时是否还有收益（Windows 7840H 上 8 以上收益已很小）。
