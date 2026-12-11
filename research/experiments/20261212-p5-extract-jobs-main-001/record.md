# DES-003 P5：解压与校验的线程数（p5-extract-jobs）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户同意分派与上传（"三处都上传并启动"）。
- 计划：[parallel-extract.md](../../ideas/parallel-extract.md) §9.2 P5"在印度用真实程序复测"。
- 状态：**运行中**（印度任务 `20261211T170927Z-ce946faf`，与 [7-Zip 印度轮](../20261212-sevenzip-levels-india-main-001/record.md) 同一个任务，本实验先跑）。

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

## 结果

未取回。
