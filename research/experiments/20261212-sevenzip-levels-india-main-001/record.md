# 7-Zip 五档对照，印度轮（sevenzip-levels-r1）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户同意分派与上传。
- 计划：[sevenzip-levels-r1](../../ideas/sevenzip-levels-r1.md)；us2 那一轮见 [20261208-sevenzip-levels-main-001](../20261208-sevenzip-levels-main-001/record.md)（被 9 h 上限截停，只有 A 组第 1 轮，测的是 `914bc33`）。
- 状态：**排队中**：在印度任务 `20261211T170927Z-ce946faf` 里，等 [P5 测量](../20261212-p5-extract-jobs-main-001/record.md) 跑完后开始。

## 与 us2 轮的不同

- 被测版本换成 `main` `1de8de1`（有 DES-002 方案 A 和 DES-003 多线程解压）。
- [run.py](run.py)、[sz_task.py](sz_task.py) 从 us2 轮复制，只改了一处：DES-003 之后 SeedArc 的 `verify` / `extract` 默认仍是 1 线程，而 7-Zip 默认多线程。新加 `--decode-jobs J`，A、C 组给 SeedArc 的 `verify` / `extract` 加 `--jobs auto`；B 组（单线程）加 `--jobs 1`。打包参数不变。改动共 10 行，可以与原文件 diff。
- 印度 5.8 GiB 内存：us2 上卡住的 7-Zip `-mx9` 压 hard 树、以及 smallest 被内存规则拒绝，这里预计都不会出现。
- 本机 WSL 冒烟（小树，A、B 组 1 轮）：20 次打包、测试退出码全 0，A 组解压核对全部一致。

## 运行

- 输入、上传见 P5 记录（同一次 prepare）。数据是印度 `~/seedarc-data/dev040/`，hard 树在任务里按原规则生成。
- 本实验预计约 5 h；`run.py` 自己的总上限 9 h。

## 结果

未取回。
